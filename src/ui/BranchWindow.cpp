#include "ui/BranchWindow.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"

#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/Columns.hpp"
#include "ui/ForgeBrowse.hpp"
#if GITTOOLS_FORGE
#include "ui/CheckCache.hpp"
#include "ui/ChecksWindow.hpp"
#include "ui/PullRequestWindow.hpp"
#endif
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/LogWindow.hpp"
#include "ui/RebaseWindow.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

enum class RefFilter { All, Branches, Tags };

struct FilterInfo {
    RefFilter      filter;
    const wchar_t* key;
    const wchar_t* choice;
    const wchar_t* menu;
    const wchar_t* label;
};

constexpr std::array<FilterInfo, 3> kFilters = {
    {
     {RefFilter::All, L"all", L"All", L"Show &all\tCtrl+1", L"&Branches and tags"},
     {RefFilter::Branches, L"branches", L"Branches", L"Show &branches\tCtrl+2",
         L"&Branches"},
     {RefFilter::Tags, L"tags", L"Tags", L"Show &tags\tCtrl+3", L"&Tags"},
     }
};

const FilterInfo& InfoOf(RefFilter filter) {
    return kFilters[static_cast<size_t>(filter)];
}

RefFilter LoadRefFilter() {
    const std::wstring key = ConfigGet(kBranchFilterKey);
    for (const FilterInfo& info : kFilters) {
        if (key == info.key) return info.filter;
    }
    return RefFilter::Branches;
}

bool Passes(const RefInfo& ref, RefFilter filter) {
    switch (filter) {
        case RefFilter::All:      return true;
        case RefFilter::Branches: return ref.kind != RefKind::Tag;
        case RefFilter::Tags:     return ref.kind == RefKind::Tag;
    }
    return true;
}

const wchar_t* KindText(RefKind kind) {
    switch (kind) {
        case RefKind::Local:  return L"Branch";
        case RefKind::Remote: return L"Remote branch";
        case RefKind::Tag:    return L"Tag";
    }
    return L"";
}

std::wstring NameProblem(const std::wstring& name) {
    if (name.empty()) return L"Enter a name.";
    if (name.starts_with(L'-')) return L"A name cannot start with -.";
    return {};
}

wxTextCtrl* AddTextField(FormDialog& dialog, const wchar_t* label) {
    auto* field = dialog.AddLabeled(
        label, [](wxWindow* parent) { return new wxTextCtrl(parent, wxID_ANY); });
    field->SetMinSize(wxSize(dialog.FromDIP(320), -1));
    return field;
}

void CheckName(FormDialog& dialog, wxTextCtrl* name, const wchar_t* title) {
    dialog.CheckBeforeOk([&dialog, name, title] {
        const std::wstring problem = NameProblem(Trim(name->GetValue().ToStdWstring()));
        if (problem.empty()) return true;
        ShowError(&dialog, title, problem);
        name->SetFocus();
        return false;
    });
}

constexpr wchar_t kCheckoutFailed[] = L"Checkout failed";
constexpr wchar_t kDeleteFailed[]   = L"Delete failed";

using RefOperation = std::function<GitResult<>(const std::wstring& cwd)>;
using OnFailure    = std::function<void(const GitError& error)>;

class BranchFrame : public ToolFrame {
public:
    explicit BranchFrame(BranchWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;
    void                     OnRepositoryChanged() override { Reload(); }

private:
    const RefInfo* SelectedRef() const;
    const RefInfo* LocalBranch(const std::wstring& name) const;
    std::wstring   NeighbourRef() const;
    std::wstring   RefCell(long row, long column) const;

    MenuEntries ActionEntries();
    MenuEntries CopyEntries();
    MenuEntries FilterEntries();

    void CopyName();
    void SetFilter(RefFilter filter);
    void ShowRefs(const std::wstring& keep);
    void Reload();
    void ShowLoaded(GitResult<RefList> refs, const std::wstring& keep);
    void Perform(const wchar_t* failure, const std::wstring& keep, RefOperation operation,
                 OnFailure onFailure = {});

    void Checkout();
    void OpenLog();
    void RebaseOnto();
    void NewBranch();
    void NewTag();
    void DeleteSelected();
    void BrowseBranch(bool pullRequest);
    void ShowChecks();

    BranchWindowParams  params_;
    RefFilter           filter_ = LoadRefFilter();
    std::vector<size_t> rows_;
    wxStaticText*       listLabel_ = nullptr;
    wxChoice*           show_      = nullptr;
    VirtualList*        list_      = nullptr;
    BackgroundTask      task_{this};
    BackgroundTask      logOpener_{this};
    BackgroundTask      browser_{this};
#if GITTOOLS_FORGE
    std::unique_ptr<CheckCache> checks_;
#endif
};

BranchFrame::BranchFrame(BranchWindowParams params)
    : ToolFrame(params.title, wxSize(960, 620), kBranchWindowKey),
      params_(std::move(params)) {
    AddLabel(L"&Show");
    show_ = new wxChoice(Panel(), wxID_ANY);
    for (const FilterInfo& info : kFilters) show_->Append(info.choice);
    show_->SetSelection(static_cast<int>(filter_));
    AddPane(show_, 0);

    listLabel_ = AddLabel(InfoOf(filter_).label);
    list_      = new VirtualList(
        Panel(), false, kBranchColumns,
        [this](long row, long column) { return RefCell(row, column); });
    AddPane(list_, 70);
    FinishLayout(list_, 30);
#if GITTOOLS_FORGE
    checks_ = std::make_unique<CheckCache>(this, params_.repo.cwd,
                                           [this] { list_->Refresh(); });
#endif
    ShowRefs({});

    show_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        if (const int index = show_->GetSelection(); index >= 0) {
            SetFilter(kFilters[static_cast<size_t>(index)].filter);
        }
    });
    list_->WhenActivated([this] { Checkout(); });
    list_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(list_, at, AppendGroup(ActionEntries(), CopyEntries()));
    });
    Track(task_);
    Track(logOpener_);
    Track(browser_);
    Finish(list_);
}

std::vector<MenuSection> BranchFrame::Menus() {
    return {
        {L"&File", FileMenu(ActionEntries())},
        {L"&Edit", CopyEntries()},
        {L"&View",
         AppendGroup(FilterEntries(),
         {
                         {L"&Refresh\tF5", [this] { Reload(); }},
#if GITTOOLS_FORGE
                         kMenuSeparator,
                         {L"&Pull requests",
                          [this] { ShowPullRequestWindow({params_.repo, false}); }},
#endif
                     })},
    };
}

const RefInfo* BranchFrame::SelectedRef() const {
    const long row = RowWithin(list_->SelectedRow(), rows_.size());
    return row < 0 ? nullptr : &params_.refs.refs[rows_[static_cast<size_t>(row)]];
}

const RefInfo* BranchFrame::LocalBranch(const std::wstring& name) const {
    for (const RefInfo& r : params_.refs.refs) {
        if (r.kind == RefKind::Local && r.name == name) return &r;
    }
    return nullptr;
}

std::wstring BranchFrame::NeighbourRef() const {
    const long row = RowWithin(list_->SelectedRow(), rows_.size());
    if (row < 0) return {};
    const size_t at = static_cast<size_t>(row);
    if (at + 1 < rows_.size()) return params_.refs.refs[rows_[at + 1]].ref;
    return at > 0 ? params_.refs.refs[rows_[at - 1]].ref : std::wstring();
}

MenuEntries BranchFrame::ActionEntries() {
    const RefInfo* r       = SelectedRef();
    const bool     other   = r && !r->isCurrent;
    MenuEntries    entries = ScopedTo(
        list_, {
                   {L"&Checkout\tEnter", [this] { Checkout(); }, other}
    });
    entries.insert(entries.end(),
                   {
                       {L"Show &log\tCtrl+L",                           [this] { OpenLog(); },   r != nullptr},
                       {L"&Rebase current branch onto this...\tCtrl+R",
                        [this] { RebaseOnto(); },                                                other       },
                       kMenuSeparator,
                       {L"&New branch...\tCtrl+N",                      [this] { NewBranch(); }, r != nullptr},
                       {L"New &tag...\tCtrl+T",                         [this] { NewTag(); },    r != nullptr},
    });
#if GITTOOLS_FORGE
    entries.insert(
        entries.end(),
        {
            kMenuSeparator,
            {L"Compare in &browser\tCtrl+Shift+B",             [this] { BrowseBranch(false); },
              r != nullptr                                                                                                   },
            {L"Create &pull request in browser\tCtrl+Shift+P",
              [this] { BrowseBranch(true); },                                                    r && r->kind != RefKind::Tag},
            {L"Show chec&ks\tCtrl+Shift+K",                    [this] { ShowChecks(); },        r != nullptr                },
            kMenuSeparator,
    });
#endif
    const MenuEntries remove = ScopedTo(
        list_, {
                   {L"Delet&e\tDel", [this] { DeleteSelected(); }, other}
    });
    entries.insert(entries.end(), remove.begin(), remove.end());
    return entries;
}

void BranchFrame::BrowseBranch(bool pullRequest) {
#if GITTOOLS_FORGE
    const RefInfo* r = SelectedRef();
    if (!r) return;
    std::wstring remote;
    std::wstring head = r->name;
    if (r->kind == RefKind::Remote) {
        remote = RemoteOf(*r);
        head   = RemoteBranchOf(*r);
    } else if (r->kind == RefKind::Local) {
        const size_t slash = r->upstream.find(L'/');
        if (slash == std::wstring::npos) {
            ShowError(this, L"Open in browser",
                      r->name + L" has no upstream branch. Push it first.");
            return;
        }
        remote = r->upstream.substr(0, slash);
        head   = r->upstream.substr(slash + 1);
    }
    OpenForgePage(this, browser_, params_.repo.cwd, remote,
                  [cwd = params_.repo.cwd, head, pullRequest](const ForgeTarget& target,
                                                              ProcessCanceller&  cancel) {
        return BranchCompareUrl(target, cwd, head, pullRequest, cancel);
    });
#else
    (void)pullRequest;
#endif
}

void BranchFrame::ShowChecks() {
#if GITTOOLS_FORGE
    if (const RefInfo* r = SelectedRef()) ShowChecksWindow({params_.repo, r->ref, {}});
#endif
}

MenuEntries BranchFrame::CopyEntries() {
    const bool selected = SelectedRef() != nullptr;
    return ScopedTo(list_,
                    {
                        {L"Copy &name\tCtrl+C", [this] { CopyName(); }, selected}
    });
}

MenuEntries BranchFrame::FilterEntries() {
    MenuEntries entries;
    for (const FilterInfo& info : kFilters) {
        entries.push_back({info.menu, [this, filter = info.filter] { SetFilter(filter); },
                           true, true, filter_ == info.filter});
    }
    return entries;
}

void BranchFrame::CopyName() {
    if (const RefInfo* r = SelectedRef()) SetClipboardText(r->name);
}

std::wstring BranchFrame::RefCell(long row, long column) const {
    if (RowWithin(row, rows_.size()) < 0) return {};
    const RefInfo& r = params_.refs.refs[rows_[static_cast<size_t>(row)]];
    switch (static_cast<BranchColumn>(column)) {
        case kBranchName:     return r.name;
        case kBranchState:    return r.isCurrent ? L"*" : L"";
        case kBranchType:     return KindText(r.kind);
        case kBranchUpstream: return r.upstream;
        case kBranchTracking: return r.tracking;
        case kBranchChecks:
#if GITTOOLS_FORGE
            if (r.kind == RefKind::Local) return checks_->Text(r.sha);
            if (r.kind == RefKind::Remote) return checks_->Text(r.sha, RemoteOf(r));
#endif
            return {};
        case kBranchSubject:     return r.subject;
        case kBranchColumnCount: break;
    }
    return {};
}

void BranchFrame::SetFilter(RefFilter filter) {
    if (filter == filter_) return;
    const RefInfo*     r    = SelectedRef();
    const std::wstring keep = r ? r->ref : std::wstring();
    filter_                 = filter;
    ConfigSet(kBranchFilterKey, InfoOf(filter).key);
    show_->SetSelection(static_cast<int>(filter));
    listLabel_->SetLabel(InfoOf(filter).label);
    ShowRefs(keep);
}

void BranchFrame::ShowRefs(const std::wstring& keep) {
    const std::vector<RefInfo>& refs = params_.refs.refs;
    rows_.clear();
    for (size_t i = 0; i < refs.size(); ++i) {
        if (Passes(refs[i], filter_)) rows_.push_back(i);
    }
    list_->ResetRows(rows_.size());
    if (rows_.empty()) return;

    const auto find = [&](auto pred) {
        const auto it = std::ranges::find_if(rows_,
                                             [&](size_t i) { return pred(refs[i]); });
        return it == rows_.end() ? -1L : static_cast<long>(it - rows_.begin());
    };
    long focus = keep.empty() ? -1
                              : find([&](const RefInfo& r) { return r.ref == keep; });
    if (focus < 0) focus = find([](const RefInfo& r) { return r.isCurrent; });
    list_->SelectOnly(std::max(focus, 0L));
}

void BranchFrame::Reload() {
#if GITTOOLS_FORGE
    checks_->Clear();
#endif
    const RefInfo* r = SelectedRef();
    task_.Run([cwd = params_.repo.cwd](ProcessCanceller&) { return LoadRefList(cwd); },
              [this, keep = r ? r->ref : std::wstring()](GitResult<RefList> refs) {
        ShowLoaded(std::move(refs), keep);
    });
}

void BranchFrame::ShowLoaded(GitResult<RefList> refs, const std::wstring& keep) {
    if (!refs) {
        ReportError(this, L"Refresh failed", refs.error());
        return;
    }
    params_.refs = std::move(*refs);
    ShowRefs(keep);
}

void BranchFrame::Perform(const wchar_t* failure, const std::wstring& keep,
                          RefOperation operation, OnFailure onFailure) {
    struct Outcome {
        GitResult<>        result;
        GitResult<RefList> refs;
    };
    task_.Run(
        [operation = std::move(operation), cwd = params_.repo.cwd](ProcessCanceller&) {
        GitResult<> result = operation(cwd);
        return Outcome{std::move(result), LoadRefList(cwd)};
    }, [this, failure, keep, onFailure = std::move(onFailure)](Outcome done) {
        ShowLoaded(std::move(done.refs), keep);
        if (done.result) return;
        if (onFailure)
            onFailure(done.result.error());
        else
            ReportError(this, failure, done.result.error());
    });
}

void BranchFrame::Checkout() {
    const RefInfo* r = SelectedRef();
    if (!r || r->isCurrent) return;
    const auto checkout = [this](const RefInfo& local) {
        Perform(kCheckoutFailed, local.ref, [name = local.name](const std::wstring& cwd) {
            return CheckoutBranch(name, cwd);
        });
    };

    switch (r->kind) {
        case RefKind::Local: checkout(*r); return;
        case RefKind::Remote:
            if (const RefInfo* local = LocalBranch(RemoteBranchOf(*r))) {
                checkout(*local);
                return;
            }
            Perform(kCheckoutFailed, L"refs/heads/" + RemoteBranchOf(*r),
                    [remote = *r](const std::wstring& cwd) {
                return TrackRemoteBranch(remote, cwd);
            });
            return;
        case RefKind::Tag:
            if (!AskYesNo(
                    this, L"Checkout",
                    L"Check out tag " + r->name +
                        L"?\n\nHEAD will be detached: new commits will not belong to "
                        L"any branch.")) {
                return;
            }
            Perform(kCheckoutFailed, r->ref,
                    [tag = *r](const std::wstring& cwd) { return DetachAt(tag, cwd); });
            return;
    }
}

void BranchFrame::OpenLog() {
    const RefInfo* r = SelectedRef();
    if (!r) return;
    std::vector<std::wstring> args = {r->ref};
    logOpener_.Run([args, cwd = params_.repo.cwd](ProcessCanceller& cancel) {
        return StartCommitLog(args, cwd, kCommitPage, &cancel);
    }, [this, args, query = L"log " + r->name](GitResult<CommitList> log) {
        if (!log) {
            ReportError(this, L"Show log failed", log.error());
            return;
        }
        ShowLogWindow(params_.repo, query, args, std::move(*log));
    });
}

void BranchFrame::RebaseOnto() {
    const RefInfo* r = SelectedRef();
    if (!r || r->isCurrent) return;
    RebaseWindowParams params;
    params.repo             = params_.repo;
    params.options.upstream = r->ref;
    params.description      = L"onto " + r->name;
    ShowRebaseWindow(params);
}

void BranchFrame::NewBranch() {
    const RefInfo* r = SelectedRef();
    if (!r) return;
    FormDialog  dialog(this, L"New branch from " + r->name);
    wxTextCtrl* name     = AddTextField(dialog, L"&Name:");
    const bool  remember = ConfigGetBool(kSwitchNewBranchKey, true);
    wxCheckBox* switchTo = dialog.AddCheck(L"&Switch to the new branch", remember);
    CheckName(dialog, name, L"New branch");
    if (!dialog.Run(name)) return;

    const bool switching = switchTo->GetValue();
    if (switching != remember) ConfigSetBool(kSwitchNewBranchKey, switching);
    const std::wstring branch = Trim(name->GetValue().ToStdWstring());
    Perform(L"New branch failed", L"refs/heads/" + branch,
            [branch, start = r->ref, switching](const std::wstring& cwd) {
        return CreateBranch(branch, start, switching, cwd);
    });
}

void BranchFrame::NewTag() {
    const RefInfo* r = SelectedRef();
    if (!r) return;
    const std::wstring remote = DefaultPushRemote(params_.refs);
    FormDialog         dialog(this, L"New tag on " + r->name);
    wxTextCtrl*        name    = AddTextField(dialog, L"&Name:");
    wxTextCtrl*        message = AddTextField(dialog,
                                              L"&Message (empty for a lightweight tag):");
    wxCheckBox*        push    = nullptr;
    if (!remote.empty()) push = dialog.AddCheck((L"&Push to " + remote).c_str(), false);
    CheckName(dialog, name, L"New tag");
    if (!dialog.Run(name)) return;

    const std::wstring tag     = Trim(name->GetValue().ToStdWstring());
    const bool         pushing = push && push->GetValue();
    Perform(L"New tag failed", L"refs/tags/" + tag,
            [tag, target = r->ref, text = Trim(message->GetValue().ToStdWstring()),
             pushing, remote](const std::wstring& cwd) -> GitResult<> {
        if (GitResult<> created = CreateTag(tag, target, text, cwd); !created) {
            return created;
        }
        return pushing ? PushTag(remote, tag, cwd) : GitResult<>{};
    });
}

void BranchFrame::DeleteSelected() {
    const RefInfo* r = SelectedRef();
    if (!r || r->isCurrent) return;
    const std::wstring keep = NeighbourRef();
    const std::wstring name = r->name;

    switch (r->kind) {
        case RefKind::Local:
            if (!AskYesNo(this, L"Delete branch", L"Delete branch " + name + L"?"))
                return;
            Perform(kDeleteFailed, keep, [name](const std::wstring& cwd) {
                return DeleteBranch(name, false, cwd);
            }, [this, name, keep](const GitError& error) {
                if (!AskYesNo(this, L"Delete branch",
                              error.message + L"\n\nDelete branch " + name +
                                  L" anyway? Commits only on this branch may be lost.",
                              true)) {
                    return;
                }
                Perform(kDeleteFailed, keep, [name](const std::wstring& cwd) {
                    return DeleteBranch(name, true, cwd);
                });
            });
            return;
        case RefKind::Remote:
            if (!AskYesNo(this, L"Delete remote branch",
                          L"Delete branch " + RemoteBranchOf(*r) + L" from remote " +
                              RemoteOf(*r) +
                              L"?\n\nThis removes it from the server for everyone.",
                          true)) {
                return;
            }
            Perform(kDeleteFailed, keep, [remote = *r](const std::wstring& cwd) {
                return DeleteRemoteBranch(remote, cwd);
            });
            return;
        case RefKind::Tag:
            if (!AskYesNo(this, L"Delete tag", L"Delete local tag " + name + L"?"))
                return;
            Perform(kDeleteFailed, keep,
                    [name](const std::wstring& cwd) { return DeleteTag(name, cwd); });
            return;
    }
}

}

int ShowBranchWindow(const BranchWindowParams& params) {
    (new BranchFrame(params))->Present();
    return 0;
}

}
