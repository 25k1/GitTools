#include "ui/PullRequestWindow.hpp"

#include "forge/Dates.hpp"
#include "forge/PullRequests.hpp"
#include "git/Config.hpp"
#include "git/Diff.hpp"
#include "util/Text.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/ChangeList.hpp"
#include "ui/CheckCache.hpp"
#include "ui/ChecksWindow.hpp"
#include "ui/Columns.hpp"
#include "ui/DiffWindow.hpp"
#include "ui/ForgeLogin.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/statusbr.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr wchar_t kPullFilterKey[]   = L"pullfilter";
constexpr wchar_t kMergeMethodKey[]  = L"mergemethod";
constexpr wchar_t kDeleteRemoteKey[] = L"mergedeleteremote";
constexpr wchar_t kDeleteLocalKey[]  = L"mergedeletelocal";

struct FilterInfo {
    PullFilter     filter;
    const wchar_t* key;
    const wchar_t* label;
    const wchar_t* menu;
    const wchar_t* word;
};

constexpr std::array<FilterInfo, 3> kFilters = {
    {
     {PullFilter::Open, L"open", L"Open", L"Show &open\tCtrl+1", L"open "},
     {PullFilter::Closed, L"closed", L"Closed and merged", L"Show &closed\tCtrl+2",
         L"closed "},
     {PullFilter::All, L"all", L"All", L"Show &all\tCtrl+3", L""},
     }
};

const FilterInfo& InfoOf(PullFilter filter) {
    return kFilters[static_cast<size_t>(filter)];
}

PullFilter LoadPullFilter() {
    const std::wstring key = ConfigGet(kPullFilterKey);
    for (const FilterInfo& info : kFilters) {
        if (key == info.key) return info.filter;
    }
    return PullFilter::Open;
}

struct MethodInfo {
    MergeMethod    method;
    const wchar_t* label;
};

constexpr std::array<MethodInfo, 3> kMethods = {
    {
     {MergeMethod::Merge, L"Create a merge commit"},
     {MergeMethod::Squash, L"Squash and merge"},
     {MergeMethod::Rebase, L"Rebase and merge"},
     }
};

struct PullDetail {
    std::wstring            text;
    std::vector<size_t>     starts;
    std::vector<FileChange> files;
};

struct Loaded {
    std::optional<ForgeClient> client;
    std::optional<GitError>    error;
    bool                       needsSignIn = false;
    std::vector<PullRequest>   pulls;
    std::vector<MergeMethod>   methods;
};

struct PullDraft {
    std::wstring head;
    std::wstring base;
    std::wstring title;
    std::wstring body;
};

struct MergeChoice {
    MergeMethod method       = MergeMethod::Merge;
    bool        deleteRemote = false;
    bool        deleteLocal  = false;
};

std::wstring Count(size_t n, const wchar_t* word) {
    return std::to_wstring(n) + L" " + word + L"pull request" + (n == 1 ? L"" : L"s");
}

std::wstring FilterDiff(std::wstring_view diff, const std::vector<std::wstring>& paths) {
    std::wstring out;
    for (const FileDiff& file : SplitFileDiffs(diff)) {
        const bool wanted = std::ranges::find(paths, file.change.path) != paths.end() ||
                            (!file.change.oldPath.empty() &&
                             std::ranges::find(paths, file.change.oldPath) !=
                                 paths.end());
        if (wanted) out.append(diff.substr(file.offset, file.length));
    }
    return out.empty() ? std::wstring(diff) : out;
}

std::wstring Humanize(std::wstring_view branch) {
    std::wstring title(branch.substr(branch.rfind(L'/') + 1));
    std::ranges::replace_if(title, [](wchar_t c) { return c == L'-' || c == L'_'; },
                            L' ');
    if (!title.empty()) title[0] = static_cast<wchar_t>(std::towupper(title[0]));
    return title;
}

bool LocalBranchExists(const std::wstring& name, const std::wstring& cwd) {
    return RunGit({L"show-ref", L"--verify", L"--quiet", L"refs/heads/" + name}, cwd)
        .ok();
}

std::wstring CurrentBranch(const std::wstring& cwd) {
    return GitOutput({L"symbolic-ref", L"--quiet", L"--short", L"HEAD"}, cwd);
}

GitResult<PullDraft> PrepareDraft(const ForgeTarget& target, const std::wstring& cwd,
                                  ProcessCanceller& cancel) {
    const std::wstring branch = CurrentBranch(cwd);
    if (branch.empty()) return std::unexpected(GitError{L"Switch to a branch first."});
    const std::wstring upstream = GitOutput(
        {L"rev-parse", L"--abbrev-ref", branch + L"@{upstream}"}, cwd);
    const size_t slash = upstream.find(L'/');
    if (slash == std::wstring::npos) {
        return std::unexpected(
            GitError{branch + L" has not been pushed. Push it first."});
    }
    PullDraft          draft;
    const std::wstring remote = upstream.substr(0, slash);
    draft.head                = upstream.substr(slash + 1);
    if (remote != target.remote) {
        GitResult<RemoteRepo> fork = RemoteRepoOf(remote, cwd);
        if (fork && fork->owner != target.repo.owner)
            draft.head = fork->owner + L":" + draft.head;
    }
    GitResult<std::wstring> base = DefaultBranch(target, cwd, &cancel);
    if (!base) return std::unexpected(base.error());
    draft.base = *base;

    const ProcessResult log = RunGit({L"log", L"--reverse", L"--format=%s%x1f%b%x1e",
                                      target.remote + L"/" + draft.base + L"..HEAD"},
                                     cwd);
    std::vector<std::pair<std::wstring, std::wstring>> commits;
    if (log.ok()) {
        const std::wstring text = Utf8ToWide(log.stdoutText);
        for (size_t pos = 0; pos < text.size();) {
            const size_t       end    = std::min(text.find(L'\x1e', pos), text.size());
            const std::wstring record = Trim(
                std::wstring_view(text).substr(pos, end - pos));
            pos = end + 1;
            if (record.empty()) continue;
            const size_t split = record.find(L'\x1f');
            commits.emplace_back(record.substr(0, split),
                                 split == std::wstring::npos
                                     ? std::wstring()
                                     : Trim(std::wstring_view(record).substr(split + 1)));
        }
    }
    if (commits.size() == 1) {
        draft.title = commits.front().first;
        draft.body  = commits.front().second;
    } else {
        draft.title = Humanize(branch);
        for (const auto& commit : commits) draft.body += L"- " + commit.first + L"\n";
        draft.body = TrimRight(std::wstring_view(draft.body));
    }
    return draft;
}

wxTextCtrl* AddField(FormDialog& dialog, const wchar_t* label,
                     const std::wstring& value) {
    auto* field = dialog.AddLabeled(label, [&value](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, value);
    });
    field->SetMinSize(wxSize(dialog.FromDIP(420), -1));
    return field;
}

wxTextCtrl* AddMultiline(FormDialog& dialog, const wchar_t* label,
                         const std::wstring& value) {
    dialog.Add(dialog.NewLabel(label));
    auto* edit = new wxTextCtrl(&dialog, wxID_ANY, value, wxDefaultPosition,
                                dialog.FromDIP(wxSize(560, 220)), wxTE_MULTILINE);
    dialog.Add(edit, 1, true);
    return edit;
}

std::wstring Value(const wxTextCtrl* field) {
    return Trim(field->GetValue().ToStdWstring());
}

std::optional<std::wstring> AskComment(wxWindow* owner, const std::wstring& title) {
    FormDialog  dialog(owner, title);
    wxTextCtrl* edit = AddMultiline(dialog, L"&Comment:", {});
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        if (!Value(edit).empty()) return true;
        ShowError(&dialog, title, L"Write a comment.");
        edit->SetFocus();
        return false;
    });
    if (!dialog.Run(edit)) return std::nullopt;
    return Value(edit);
}

std::optional<NewPullRequest> AskNewPull(wxWindow* owner, const PullDraft& draft) {
    const std::wstring title = L"New pull request from " + draft.head;
    FormDialog         dialog(owner, title);
    wxTextCtrl*        base      = AddField(dialog, L"&Base branch:", draft.base);
    wxTextCtrl*        name      = AddField(dialog, L"&Title:", draft.title);
    wxTextCtrl*        body      = AddMultiline(dialog, L"&Description:", draft.body);
    wxCheckBox*        isDraft   = dialog.AddCheck(L"&Draft", false);
    wxTextCtrl*        reviewers = AddField(dialog, L"&Reviewers (comma-separated):", {});
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        wxTextCtrl* empty = Value(base).empty()   ? base
                            : Value(name).empty() ? name
                                                  : nullptr;
        if (!empty) return true;
        ShowError(&dialog, title, L"Enter a base branch and a title.");
        empty->SetFocus();
        return false;
    });
    if (!dialog.Run(name)) return std::nullopt;

    NewPullRequest pr;
    pr.title             = Value(name);
    pr.body              = Value(body);
    pr.head              = draft.head;
    pr.base              = Value(base);
    pr.draft             = isDraft->GetValue();
    const std::wstring r = Value(reviewers);
    for (size_t pos = 0; pos <= r.size();) {
        const size_t       comma = std::min(r.find(L',', pos), r.size());
        const std::wstring who   = Trim(std::wstring_view(r).substr(pos, comma - pos));
        if (!who.empty())
            pr.reviewers.push_back(who.starts_with(L'@') ? who.substr(1) : who);
        pos = comma + 1;
    }
    return pr;
}

std::optional<MergeChoice> AskMerge(wxWindow* owner, const PullRequest& pr,
                                    const std::vector<MergeMethod>& allowed) {
    const std::wstring      title = L"Merge #" + std::to_wstring(pr.number);
    std::vector<MethodInfo> methods;
    for (const MethodInfo& info : kMethods) {
        if (std::ranges::find(allowed, info.method) != allowed.end())
            methods.push_back(info);
    }
    if (methods.empty()) methods.assign(kMethods.begin(), kMethods.end());

    FormDialog dialog(owner, title);
    auto*      choice = dialog.AddLabeled(
        L"&Method:", [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
    const std::wstring last = ConfigGet(kMergeMethodKey);
    int                pick = 0;
    for (size_t i = 0; i < methods.size(); ++i) {
        choice->Append(methods[i].label);
        if (last == MergeMethodName(methods[i].method)) pick = static_cast<int>(i);
    }
    choice->SetSelection(pick);
    const std::wstring remoteText = L"Delete the remote &branch " + pr.headRef;
    const std::wstring localText  = L"Delete the &local branch and switch to " +
                                   pr.baseRef;
    wxCheckBox* remote = dialog.AddCheck(
        remoteText.c_str(), !pr.fromFork && ConfigGetBool(kDeleteRemoteKey, true));
    remote->Enable(!pr.fromFork);
    wxCheckBox* local = dialog.AddCheck(localText.c_str(),
                                        ConfigGetBool(kDeleteLocalKey, true));
    if (!dialog.Run(choice) || choice->GetSelection() < 0) return std::nullopt;

    MergeChoice result;
    result.method       = methods[static_cast<size_t>(choice->GetSelection())].method;
    result.deleteRemote = remote->GetValue();
    result.deleteLocal  = local->GetValue();
    (void)ConfigSet(kMergeMethodKey, MergeMethodName(result.method));
    if (!pr.fromFork) (void)ConfigSetBool(kDeleteRemoteKey, result.deleteRemote);
    (void)ConfigSetBool(kDeleteLocalKey, result.deleteLocal);
    return result;
}

GitResult<std::wstring> MergeAndClean(const ForgeClient& client, const PullRequest& pr,
                                      const MergeChoice& choice, const std::wstring& cwd,
                                      ProcessCanceller& cancel) {
    if (GitResult<> merged = MergePullRequest(client, pr.number, choice.method, &cancel);
        !merged) {
        return std::unexpected(merged.error());
    }
    std::wstring notes = L"Merged #" + std::to_wstring(pr.number) + L".";
    if (choice.deleteRemote && !pr.fromFork && !pr.headRef.empty()) {
        const ProcessResult r = RunGit(
            {L"push", L"--delete", L"--", client.Target().remote, pr.headRef}, cwd);
        notes += r.ok() ? L" Deleted the remote branch."
                        : L" Deleting the remote branch failed: " +
                              GitFailure(L"git push", r);
    }
    if (choice.deleteLocal && !pr.headRef.empty() && LocalBranchExists(pr.headRef, cwd)) {
        if (CurrentBranch(cwd) == pr.headRef) {
            if (GitResult<> r = Checked(L"git switch",
                                        RunGit({L"switch", L"--", pr.baseRef}, cwd));
                !r) {
                return notes + L" Switching to " + pr.baseRef + L" failed: " +
                       r.error().message;
            }
            (void)RunGit({L"pull", L"--ff-only"}, cwd);
        }
        const ProcessResult r = RunGit({L"branch", L"-D", L"--", pr.headRef}, cwd);
        notes += r.ok() ? L" Deleted the local branch."
                        : L" Deleting the local branch failed: " +
                              GitFailure(L"git branch", r);
    }
    return notes;
}

class PullFrame : public ToolFrame {
public:
    PullFrame(PullWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;

private:
    const PullRequest* Selected() const;
    std::int64_t       SelectedNumber() const;
    std::wstring       Cell(long row, long column) const;

    MenuEntries PullEntries();
    MenuEntries CopyEntries();
    MenuEntries FilterEntries();
    MenuEntries ConversationEntries();

    void Reload(std::int64_t keep);
    void OnLoaded(Loaded loaded, std::int64_t keep);
    void ShowPulls(std::int64_t keep);
    void SetFilter(PullFilter filter);
    void OnSelectionChanged();
    void LoadDetail();
    void ShowDetail(std::int64_t number, const PullDetail& detail);
    void ClearDetail(const std::wstring& text);
    void JumpEntry(bool forward);
    void Report(const std::wstring& text);

    std::optional<ChangesDiff> DiffOfChanges(const std::vector<size_t>& rows) const;

    void ViewDiff();
    void Checkout();
    void NewPull();
    void Comment();
    void Merge();
    void ToggleOpen();
    void ShowChecks();
    void OpenInBrowser();
    void CopyPull(bool link);
    void SignIn();
    void SwitchAccount();

    PullWindowParams                   params_;
    PullFilter                         filter_ = LoadPullFilter();
    std::optional<ForgeClient>         client_;
    std::vector<MergeMethod>           methods_;
    std::vector<PullRequest>           pulls_;
    std::map<std::int64_t, PullDetail> details_;
    std::int64_t                       shown_ = 0;
    std::wstring                       text_;
    std::vector<size_t>                starts_;
    bool                               askedSignIn_ = false;
    bool                               createAfterLoad_;
    wxChoice*                          show_         = nullptr;
    VirtualList*                       list_         = nullptr;
    wxTextCtrl*                        conversation_ = nullptr;
    ChangeList*                        changes_      = nullptr;
    wxTimer                            detailTimer_;
    BackgroundTask                     loader_{this};
    BackgroundTask                     detailTask_{this};
    BackgroundTask                     action_{this};
    std::unique_ptr<CheckCache>        checks_;
};

PullFrame::PullFrame(PullWindowParams params)
    : ToolFrame(L"gittools - pull requests - " + params.repo.root, wxSize(1060, 760),
                kPullWindowKey),
      params_(std::move(params)),
      createAfterLoad_(params_.create) {
    AddLabel(L"&Show");
    show_ = new wxChoice(Panel(), wxID_ANY);
    for (const FilterInfo& info : kFilters) show_->Append(info.label);
    show_->SetSelection(static_cast<int>(filter_));
    AddPane(show_, 0);

    AddLabel(L"&Pull requests");
    list_ = new VirtualList(Panel(), false, kPullColumns,
                            [this](long row, long column) { return Cell(row, column); });
    AddPane(list_, 34);
    checks_ = std::make_unique<CheckCache>(this, params_.repo.cwd,
                                           [this] { list_->Refresh(); });
    AddLabel(L"Co&nversation");
    conversation_ = CreateReadOnlyText(Panel(), wxTE_RICH2);
    AddPane(conversation_, 30);
    AddLabel(L"Changed f&iles");
    changes_ = new ChangeList(
        Panel(), params_.repo.workTree,
        [this](const std::vector<size_t>& rows) { return DiffOfChanges(rows); });
    AddPane(changes_, 18);
    FinishLayout(conversation_, 18);
    PrepareAnnouncements(this);

    show_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        if (const int index = show_->GetSelection(); index >= 0) {
            SetFilter(kFilters[static_cast<size_t>(index)].filter);
        }
    });
    list_->WhenSelected([this] { OnSelectionChanged(); });
    list_->WhenActivated([this] { ViewDiff(); });
    list_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(list_, at, AppendGroup(PullEntries(), CopyEntries()));
    });
    detailTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { LoadDetail(); });
    Track(loader_);
    Track(detailTask_);
    Track(action_);
    Finish(list_);
    Reload(0);
}

std::vector<MenuSection> PullFrame::Menus() {
    const bool ready = client_.has_value();
    return {
        {L"&File", FileMenu({
                       {L"&Sign in...", [this] { SignIn(); }, ready},
                       {L"S&witch account...", [this] { SwitchAccount(); }, ready},
                   })},
        {L"&Edit", AppendGroup(CopyEntries(), changes_->EditEntries())},
        {L"Pull &request", PullEntries()},
        {L"&View",
         AppendGroup(AppendGroup(FilterEntries(), ConversationEntries()),
         {{L"&Refresh\tF5", [this] { Reload(SelectedNumber()); }}})},
    };
}

const PullRequest* PullFrame::Selected() const {
    return RowAt(pulls_, list_->SelectedRow());
}

std::int64_t PullFrame::SelectedNumber() const {
    const PullRequest* pr = Selected();
    return pr ? pr->number : 0;
}

std::wstring PullFrame::Cell(long row, long column) const {
    const PullRequest* pr = RowAt(pulls_, row);
    if (!pr) return {};
    switch (static_cast<PullColumn>(column)) {
        case kPullState:  return PullStateText(*pr);
        case kPullChecks: return checks_->Text(pr->headSha);
        case kPullNumber: return L"#" + std::to_wstring(pr->number);
        case kPullTitle:  return pr->title;
        case kPullAuthor: return pr->author;
        case kPullBranch:
            return (pr->fromFork && !pr->headOwner.empty() ? pr->headOwner + L":" : L"") +
                   pr->headRef + L" -> " + pr->baseRef;
        case kPullUpdated: return FormatForgeTime(pr->updated);
        case kPullComments:
            return pr->comments >= 0 ? std::to_wstring(pr->comments) : L"";
        case kPullColumnCount: break;
    }
    return {};
}

MenuEntries PullFrame::PullEntries() {
    const PullRequest* pr      = Selected();
    const bool         ready   = client_.has_value();
    const bool         has     = pr && ready;
    const bool         open    = has && pr->state == PullState::Open;
    const bool         merged  = has && pr->state == PullState::Merged;
    MenuEntries        entries = ScopedTo(
        list_, {
                   {L"&View diff\tEnter", [this] { ViewDiff(); }, has},
    });
    entries.insert(
        entries.end(),
        {
            {L"Check &out\tCtrl+O",             [this] { Checkout(); },      has           },
            {L"&New pull request...\tCtrl+N",   [this] { NewPull(); },       ready         },
            kMenuSeparator,
            {L"&Comment...\tCtrl+M",            [this] { Comment(); },       has           },
            {L"&Merge...\tCtrl+Shift+M",        [this] { Merge(); },         open          },
            {open ? L"C&lose" : L"Re&open",     [this] { ToggleOpen(); },    has && !merged},
            kMenuSeparator,
            {L"Show chec&ks\tCtrl+Shift+K",     [this] { ShowChecks(); },    has           },
            {L"Open in &browser\tCtrl+Shift+B", [this] { OpenInBrowser(); },
             pr && !pr->url.empty()                                                        },
    });
    return entries;
}

MenuEntries PullFrame::CopyEntries() {
    const bool selected = Selected() != nullptr;
    return ScopedTo(
        list_,
        {
            {L"&Copy number and title\tCtrl+C", [this] { CopyPull(false); }, selected},
            {L"Copy &link\tCtrl+Shift+C",       [this] { CopyPull(true); },  selected},
    });
}

MenuEntries PullFrame::FilterEntries() {
    MenuEntries entries;
    for (const FilterInfo& info : kFilters) {
        entries.push_back({info.menu, [this, filter = info.filter] { SetFilter(filter); },
                           true, true, filter_ == info.filter});
    }
    return entries;
}

MenuEntries PullFrame::ConversationEntries() {
    const bool any = !starts_.empty();
    return ScopedTo(conversation_,
                    {
                        {L"Next &entry\tH",           [this] { JumpEntry(true); },  any},
                        {L"Previous en&try\tShift+H", [this] { JumpEntry(false); }, any},
    });
}

void PullFrame::Report(const std::wstring& text) {
    SetStatusText(text);
    Announce(list_, text);
}

void PullFrame::Reload(std::int64_t keep) {
    SetStatusText(L"Loading pull requests...");
    loader_.Run(
        [client = client_, cwd = params_.repo.cwd, filter = filter_,
         askSignIn = !askedSignIn_](ProcessCanceller& cancel) {
        Loaded out;
        if (client) {
            out.client = *client;
        } else if (GitResult<ForgeClient> connected = ForgeClient::Connect(cwd,
                                                                           &cancel)) {
            out.client = std::move(*connected);
        } else {
            out.error = connected.error();
            return out;
        }
        if (!out.client->HasCredential() && askSignIn) {
            out.needsSignIn = true;
            return out;
        }
        GitResult<std::vector<PullRequest>> pulls = ListPullRequests(*out.client, filter,
                                                                     &cancel);
        if (!pulls) {
            out.error = pulls.error();
            return out;
        }
        out.pulls = std::move(*pulls);
        if (GitResult<std::vector<MergeMethod>> methods = LoadMergeMethods(*out.client,
                                                                           &cancel)) {
            out.methods = std::move(*methods);
        }
        return out;
    },
        [this, keep](Loaded loaded) { OnLoaded(std::move(loaded), keep); });
}

void PullFrame::OnLoaded(Loaded loaded, std::int64_t keep) {
    const bool firstConnect = !client_ && loaded.client;
    if (loaded.client) client_ = std::move(loaded.client);
    if (loaded.needsSignIn) {
        askedSignIn_ = true;
        if (std::optional<ForgeCredential> credential = SignInToForge(
                this, client_->Target(), params_.repo.cwd)) {
            client_ = client_->WithCredential(std::move(*credential));
        }
        Reload(keep);
        return;
    }
    if (loaded.error) {
        if (!client_) {
            ReportError(this, L"Pull requests", *loaded.error);
            Close();
            return;
        }
        SetStatusText(L"Loading failed. Press F5 to try again.");
        ClearDetail(loaded.error->message);
        Announce(list_, loaded.error->message);
        return;
    }
    if (firstConnect) SetTitle(GetTitle() + L" - " + client_->Target().repo.WebUrl());
    pulls_   = std::move(loaded.pulls);
    methods_ = std::move(loaded.methods);
    checks_->Clear();
    checks_->UseClient(*client_);
    details_.clear();
    ShowPulls(keep);
    if (std::exchange(createAfterLoad_, false)) NewPull();
}

void PullFrame::ShowPulls(std::int64_t keep) {
    list_->ResetRows(pulls_.size());
    const std::wstring summary = Count(pulls_.size(), InfoOf(filter_).word);
    SetStatusText(summary);
    Announce(list_, summary);
    if (pulls_.empty()) {
        shown_ = 0;
        ClearDetail(L"No " + std::wstring(InfoOf(filter_).word) + L"pull requests.");
        return;
    }
    const auto it  = std::ranges::find(pulls_, keep, &PullRequest::number);
    const long row = it == pulls_.end() ? 0 : static_cast<long>(it - pulls_.begin());
    list_->SelectOnly(row);
    shown_ = -1;
    OnSelectionChanged();
}

void PullFrame::SetFilter(PullFilter filter) {
    show_->SetSelection(static_cast<int>(filter));
    if (filter == filter_) return;
    filter_ = filter;
    (void)ConfigSet(kPullFilterKey, InfoOf(filter).key);
    Reload(SelectedNumber());
}

void PullFrame::OnSelectionChanged() {
    const PullRequest* pr = Selected();
    if (!pr || pr->number == shown_) return;
    if (const auto it = details_.find(pr->number); it != details_.end()) {
        ShowDetail(pr->number, it->second);
        return;
    }
    ClearDetail(L"Loading...");
    const int wait = DebounceMs();
    if (wait <= 0) {
        LoadDetail();
    } else {
        detailTimer_.StartOnce(wait);
    }
}

void PullFrame::LoadDetail() {
    const PullRequest* pr = Selected();
    if (!pr || !client_ || details_.contains(pr->number)) return;
    struct Fetched {
        std::int64_t                       number = 0;
        GitResult<std::vector<PullEvent>>  events;
        GitResult<std::vector<FileChange>> files;
    };
    detailTask_.Run([client = *client_, pr = *pr](ProcessCanceller& cancel) {
        return Fetched{pr.number, LoadConversation(client, pr, &cancel),
                       LoadPullFiles(client, pr.number, &cancel)};
    }, [this](Fetched fetched) {
        if (!fetched.events || !fetched.files) {
            ClearDetail((!fetched.events ? fetched.events.error() : fetched.files.error())
                            .message);
            return;
        }
        PullDetail detail;
        detail.text      = FormatConversation(*fetched.events, &detail.starts);
        detail.files     = std::move(*fetched.files);
        const auto& kept = details_[fetched.number] = std::move(detail);
        if (SelectedNumber() == fetched.number) ShowDetail(fetched.number, kept);
    });
}

void PullFrame::ShowDetail(std::int64_t number, const PullDetail& detail) {
    shown_  = number;
    text_   = detail.text;
    starts_ = detail.starts;
    SetReadOnlyText(conversation_, text_);
    changes_->SetChanges(detail.files);
}

void PullFrame::ClearDetail(const std::wstring& text) {
    shown_ = 0;
    text_.clear();
    starts_.clear();
    SetReadOnlyText(conversation_, text);
    changes_->SetChanges({});
}

void PullFrame::JumpEntry(bool forward) {
    if (starts_.empty()) return;
    const size_t at = static_cast<size_t>(
        std::max(conversation_->GetInsertionPoint(), 0L));
    std::optional<size_t> target;
    if (forward) {
        const auto it = std::ranges::upper_bound(starts_, at);
        if (it != starts_.end()) target = *it;
    } else {
        auto it = std::ranges::upper_bound(starts_, at);
        if (it != starts_.begin() && *std::prev(it) == at) --it;
        if (it != starts_.begin()) target = *std::prev(it);
    }
    if (!target && ConfigGetBool(kWrapAroundKey, false)) {
        target = forward ? starts_.front() : starts_.back();
    }
    if (!target) {
        wxBell();
        return;
    }
    MoveCaret(conversation_, static_cast<long>(*target));
    Announce(conversation_, text_.substr(*target, text_.find(L'\n', *target) - *target));
}

std::optional<ChangesDiff> PullFrame::DiffOfChanges(
    const std::vector<size_t>& rows) const {
    const PullRequest* pr = Selected();
    if (!pr || !client_ || pr->number != shown_) return std::nullopt;
    std::vector<std::wstring> paths;
    for (size_t row : rows) {
        if (row >= changes_->Changes().size()) continue;
        const FileChange& fc = changes_->Changes()[row];
        paths.push_back(fc.path);
        if (!fc.oldPath.empty()) paths.push_back(fc.oldPath);
    }
    return ChangesDiff{L"#" + std::to_wstring(pr->number),
                       {},
                       [client = *client_, number = pr->number, paths = std::move(paths)](
                           ProcessCanceller& cancel) -> GitResult<std::wstring> {
        GitResult<std::wstring> diff = LoadPullDiff(client, number, &cancel);
        if (!diff) return diff;
        return FilterDiff(*diff, paths);
    },
                       pr->headSha};
}

void PullFrame::ViewDiff() {
    const PullRequest* pr = Selected();
    if (!pr || !client_) return;
    DiffWindowParams p;
    p.title    = L"Diff: #" + std::to_wstring(pr->number) + L" " + pr->title;
    p.workTree = params_.repo.workTree;
    p.revision = pr->headSha;
    p.load     = [client = *client_, number = pr->number](ProcessCanceller& cancel) {
        return LoadPullDiff(client, number, &cancel);
    };
    ShowDiffWindow(this, p);
}

void PullFrame::Checkout() {
    const PullRequest* pr = Selected();
    if (!pr || !client_) return;
    SetStatusText(L"Checking out #" + std::to_wstring(pr->number) + L"...");
    action_.Run([target = client_->Target(), pr = *pr, cwd = params_.repo.cwd](
                    ProcessCanceller&) { return CheckoutPullRequest(target, pr, cwd); },
                [this](GitResult<std::wstring> branch) {
        if (!branch) {
            SetStatusText(L"Check out failed.");
            ReportError(this, L"Check out failed", branch.error());
            return;
        }
        Report(L"Switched to " + *branch + L".");
        NotifyRepositoryChanged();
    });
}

void PullFrame::NewPull() {
    if (!client_) return;
    SetStatusText(L"Preparing a new pull request...");
    action_.Run(
        [target = client_->Target(), cwd = params_.repo.cwd](ProcessCanceller& cancel) {
        return PrepareDraft(target, cwd, cancel);
    }, [this](GitResult<PullDraft> draft) {
        SetStatusText({});
        if (!draft) {
            ReportError(this, L"New pull request", draft.error());
            return;
        }
        std::optional<NewPullRequest> pr = AskNewPull(this, *draft);
        if (!pr || !client_) return;
        SetStatusText(L"Creating the pull request...");
        action_.Run([client = *client_, pr = std::move(*pr)](ProcessCanceller& cancel) {
            return CreatePullRequest(client, pr, &cancel);
        }, [this](GitResult<PullRequest> created) {
            if (!created) {
                SetStatusText(L"Creating the pull request failed.");
                ReportError(this, L"New pull request", created.error());
                return;
            }
            Report(L"Created pull request #" + std::to_wstring(created->number) + L".");
            if (filter_ == PullFilter::Closed) {
                SetFilter(PullFilter::Open);
            } else {
                Reload(created->number);
            }
        });
    });
}

void PullFrame::Comment() {
    const PullRequest* pr = Selected();
    if (!pr || !client_) return;
    const std::int64_t                number = pr->number;
    const std::optional<std::wstring> text   = AskComment(
        this, L"Comment on #" + std::to_wstring(number));
    if (!text) return;
    action_.Run([client = *client_, number, text = *text](ProcessCanceller& cancel) {
        return AddPullComment(client, number, text, &cancel);
    }, [this, number](GitResult<> added) {
        if (!added) {
            ReportError(this, L"Comment failed", added.error());
            return;
        }
        details_.erase(number);
        if (SelectedNumber() == number) {
            shown_ = -1;
            OnSelectionChanged();
        }
        Report(L"Comment added.");
    });
}

void PullFrame::Merge() {
    const PullRequest* selected = Selected();
    if (!selected || !client_ || selected->state != PullState::Open) return;
    const PullRequest                pull   = *selected;
    const PullRequest* const         pr     = &pull;
    const std::optional<MergeChoice> choice = AskMerge(this, pull, methods_);
    if (!choice || !client_) return;
    SetStatusText(L"Merging #" + std::to_wstring(pr->number) + L"...");
    action_.Run(
        [client = *client_, pr = *pr, choice = *choice,
         cwd = params_.repo.cwd](ProcessCanceller& cancel) {
        return MergeAndClean(client, pr, choice, cwd, cancel);
    },
        [this, number = pr->number](GitResult<std::wstring> merged) {
        if (!merged) {
            SetStatusText(L"Merge failed.");
            ReportError(this, L"Merge failed", merged.error());
            return;
        }
        Report(*merged);
        NotifyRepositoryChanged();
        Reload(number);
    });
}

void PullFrame::ToggleOpen() {
    const PullRequest* pr = Selected();
    if (!pr || !client_ || pr->state == PullState::Merged) return;
    const bool reopen = pr->state == PullState::Closed;
    action_.Run(
        [client = *client_, number = pr->number, reopen](ProcessCanceller& cancel) {
        return SetPullRequestOpen(client, number, reopen, &cancel);
    }, [this, number = pr->number, reopen](GitResult<> changed) {
        if (!changed) {
            ReportError(this, reopen ? L"Reopen failed" : L"Close failed",
                        changed.error());
            return;
        }
        Report((reopen ? L"Reopened #" : L"Closed #") + std::to_wstring(number) + L".");
        Reload(number);
    });
}

void PullFrame::ShowChecks() {
    const PullRequest* pr = Selected();
    if (!pr || pr->headSha.empty()) return;
    ChecksWindowParams p;
    p.repo  = params_.repo;
    p.rev   = pr->headSha;
    p.label = L"#" + std::to_wstring(pr->number);
    ShowChecksWindow(p);
}

void PullFrame::OpenInBrowser() {
    const PullRequest* pr = Selected();
    if (pr && !pr->url.empty() && !wxLaunchDefaultBrowser(pr->url)) wxBell();
}

void PullFrame::CopyPull(bool link) {
    const PullRequest* pr = Selected();
    if (!pr) return;
    SetClipboardText(link ? pr->url
                          : L"#" + std::to_wstring(pr->number) + L" " + pr->title);
}

void PullFrame::SignIn() {
    if (!client_) return;
    if (std::optional<ForgeCredential> credential = SignInToForge(this, client_->Target(),
                                                                  params_.repo.cwd)) {
        client_ = client_->WithCredential(std::move(*credential));
        Reload(SelectedNumber());
    }
}

void PullFrame::SwitchAccount() {
    if (!client_) return;
    if (SwitchForgeAccount(this, client_->Target(), params_.repo.cwd)) {
        client_.reset();
        askedSignIn_ = true;
        Reload(SelectedNumber());
    }
}

}

int ShowPullRequestWindow(const PullWindowParams& params) {
    (new PullFrame(params))->Present();
    return 0;
}

}
