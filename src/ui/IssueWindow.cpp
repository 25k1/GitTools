#include "ui/IssueWindow.hpp"

#include "forge/Dates.hpp"
#include "forge/Issues.hpp"
#include "git/Config.hpp"
#include "util/Text.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/Columns.hpp"
#include "ui/ForgeForms.hpp"
#include "ui/ForgeLogin.hpp"
#include "ui/ForgeRefs.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/choice.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr wchar_t kIssueFilterKey[] = L"issuefilter";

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
     {PullFilter::Closed, L"closed", L"Closed", L"Show &closed\tCtrl+2", L"closed "},
     {PullFilter::All, L"all", L"All", L"Show &all\tCtrl+3", L""},
     }
};

const FilterInfo& InfoOf(PullFilter filter) {
    return kFilters[static_cast<size_t>(filter)];
}

PullFilter LoadIssueFilter() {
    const std::wstring key = ConfigGet(kIssueFilterKey);
    for (const FilterInfo& info : kFilters) {
        if (key == info.key) return info.filter;
    }
    return PullFilter::Open;
}

struct Loaded {
    std::optional<ForgeClient> client;
    std::optional<GitError>    error;
    bool                       needsSignIn = false;
    std::vector<Issue>         issues;
    std::optional<Issue>       focused;
};

struct IssueDetail {
    std::wstring        text;
    std::vector<size_t> starts;
};

std::wstring Count(size_t n, const wchar_t* word) {
    return std::to_wstring(n) + L" " + word + L"issue" + (n == 1 ? L"" : L"s");
}

struct FieldControls {
    CheckList*                labels    = nullptr;
    CheckList*                assignees = nullptr;
    wxChoice*                 milestone = nullptr;
    std::vector<std::wstring> labelNames;
    std::vector<std::wstring> assigneeNames;
};

CheckList* AddChecks(FormDialog& dialog, const wchar_t* label,
                     const std::vector<std::wstring>& names,
                     const std::vector<std::wstring>& checked) {
    if (names.empty()) return nullptr;
    dialog.Add(dialog.NewLabel(label));
    auto* list = new CheckList(&dialog, dialog.FromDIP(wxSize(420, 120)));
    for (const std::wstring& name : names) {
        list->AppendRow(name, std::ranges::find(checked, name) != checked.end());
    }
    dialog.Add(list, 1, true);
    return list;
}

FieldControls AddIssueFields(FormDialog& dialog, const IssueFields& fields,
                             const IssueEdit& current) {
    FieldControls controls;
    for (const IssueLabel& label : fields.labels)
        controls.labelNames.push_back(label.name);
    controls.assigneeNames = fields.assignees;
    controls.labels = AddChecks(dialog, L"&Labels:", controls.labelNames, current.labels);
    controls.assignees = AddChecks(dialog, L"A&ssignees:", controls.assigneeNames,
                                   current.assignees);
    if (!fields.milestones.empty() || current.milestone > 0) {
        controls.milestone = dialog.AddLabeled(L"&Milestone:", [](wxWindow* parent) {
            return new wxChoice(parent, wxID_ANY);
        });
        controls.milestone->Append(L"None");
        int pick = 0;
        for (size_t i = 0; i < fields.milestones.size(); ++i) {
            controls.milestone->Append(fields.milestones[i].title);
            if (fields.milestones[i].id == current.milestone)
                pick = static_cast<int>(i) + 1;
        }
        controls.milestone->SetSelection(pick);
    }
    return controls;
}

std::vector<std::wstring> CheckedNames(const CheckList*                 list,
                                       const std::vector<std::wstring>& names) {
    std::vector<std::wstring> checked;
    for (size_t row = 0; list && row < list->RowCount() && row < names.size(); ++row) {
        if (list->IsRowChecked(static_cast<long>(row))) checked.push_back(names[row]);
    }
    return checked;
}

IssueEdit ReadIssueFields(const FieldControls& controls, const IssueFields& fields,
                          const IssueEdit& current) {
    IssueEdit edit = current;
    if (controls.labels) edit.labels = CheckedNames(controls.labels, controls.labelNames);
    if (controls.assignees) {
        edit.assignees = CheckedNames(controls.assignees, controls.assigneeNames);
    }
    if (controls.milestone) {
        const int pick = controls.milestone->GetSelection();
        edit.milestone = pick > 0 && static_cast<size_t>(pick) <= fields.milestones.size()
                             ? fields.milestones[static_cast<size_t>(pick) - 1].id
                             : 0;
    }
    return edit;
}

IssueEdit EditOf(const Issue& issue) {
    return {issue.labels, issue.assignees, issue.milestoneId};
}

std::optional<NewIssue> AskNewIssue(wxWindow* owner, const IssueFields& fields) {
    const std::wstring  title = L"New issue";
    FormDialog          dialog(owner, title);
    wxTextCtrl*         name     = AddFormField(dialog, L"&Title:", {});
    wxTextCtrl*         body     = AddFormText(dialog, L"&Description:", {});
    const FieldControls controls = AddIssueFields(dialog, fields, {});
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        if (!FieldText(name).empty()) return true;
        ShowError(&dialog, title, L"Enter a title.");
        name->SetFocus();
        return false;
    });
    if (!dialog.Run(name)) return std::nullopt;
    return NewIssue{FieldText(name), FieldText(body),
                    ReadIssueFields(controls, fields, {})};
}

std::optional<IssueEdit> AskIssueFields(wxWindow* owner, const Issue& issue,
                                        const IssueFields& fields) {
    FormDialog          dialog(owner, L"Edit #" + std::to_wstring(issue.number));
    const FieldControls controls = AddIssueFields(dialog, fields, EditOf(issue));
    wxWindow*           focus    = controls.milestone;
    if (controls.assignees) focus = controls.assignees;
    if (controls.labels) focus = controls.labels;
    if (!focus) {
        ShowError(
            owner, L"Edit issue",
            L"The repository has no labels, assignees or milestones to choose from.");
        return std::nullopt;
    }
    if (!dialog.Run(focus)) return std::nullopt;
    return ReadIssueFields(controls, fields, EditOf(issue));
}

class IssueFrame : public ToolFrame {
public:
    explicit IssueFrame(IssueWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;

private:
    const Issue* Selected() const;
    std::int64_t SelectedNumber() const;
    std::wstring Cell(long row, long column) const;

    MenuEntries IssueEntries();
    MenuEntries CopyEntries();
    MenuEntries FilterEntries();
    MenuEntries ConversationEntries();

    void Reload(std::int64_t keep);
    void OnLoaded(Loaded loaded, std::int64_t keep);
    void ShowIssues(std::int64_t keep);
    void SetFilter(PullFilter filter);
    void OnSelectionChanged();
    void LoadDetail();
    void ShowDetail(std::int64_t number, const IssueDetail& detail);
    void ClearDetail(const std::wstring& text);
    void Report(const std::wstring& text);

    template <typename Then>
    void WithFields(Then then);

    void CreateNew();
    void Comment();
    void EditFields();
    void ToggleOpen();
    void CreateBranch();
    void OpenInBrowser();
    void CopyIssue(bool link);
    void SignIn();
    void SwitchAccount();

    IssueWindowParams                   params_;
    PullFilter                          filter_ = LoadIssueFilter();
    std::optional<ForgeClient>          client_;
    std::optional<IssueFields>          fields_;
    std::vector<Issue>                  issues_;
    std::map<std::int64_t, IssueDetail> details_;
    std::int64_t                        shown_ = 0;
    std::wstring                        text_;
    std::vector<size_t>                 starts_;
    bool                                askedSignIn_ = false;
    bool                                createAfterLoad_;
    std::int64_t                        focus_;
    wxChoice*                           show_         = nullptr;
    VirtualList*                        list_         = nullptr;
    wxTextCtrl*                         conversation_ = nullptr;
    wxTimer                             detailTimer_;
    BackgroundTask                      loader_{this};
    BackgroundTask                      detailTask_{this};
    BackgroundTask                      action_{this};
    RefOpener                           refs_;
};

IssueFrame::IssueFrame(IssueWindowParams params)
    : ToolFrame(L"gittools - issues - " + params.repo.root, wxSize(1000, 720),
                kIssueWindowKey),
      params_(std::move(params)),
      createAfterLoad_(params_.create),
      focus_(params_.focus),
      refs_(this, params_.repo) {
    AddLabel(L"&Show");
    show_ = new wxChoice(Panel(), wxID_ANY);
    for (const FilterInfo& info : kFilters) show_->Append(info.label);
    show_->SetSelection(static_cast<int>(filter_));
    AddPane(show_, 0);
    AddLabel(L"&Issues");
    list_ = new VirtualList(Panel(), false, kIssueColumns,
                            [this](long row, long column) { return Cell(row, column); });
    AddPane(list_, 40);
    AddLabel(L"Co&nversation");
    conversation_ = CreateReadOnlyText(Panel(), wxTE_RICH2);
    AddPane(conversation_, 42);
    FinishLayout(conversation_, 18);
    PrepareAnnouncements(this);

    show_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        if (const int index = show_->GetSelection(); index >= 0) {
            SetFilter(kFilters[static_cast<size_t>(index)].filter);
        }
    });
    list_->WhenSelected([this] { OnSelectionChanged(); });
    list_->WhenActivated([this] { conversation_->SetFocus(); });
    list_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(list_, at, AppendGroup(IssueEntries(), CopyEntries()));
    });
    detailTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { LoadDetail(); });
    Track(loader_);
    Track(detailTask_);
    Track(action_);
    Finish(list_);
    Reload(focus_);
}

std::vector<MenuSection> IssueFrame::Menus() {
    const bool ready = client_.has_value();
    return {
        {L"&File", FileMenu({
                       {L"&Sign in...", [this] { SignIn(); }, ready},
                       {L"S&witch account...", [this] { SwitchAccount(); }, ready},
                   })},
        {L"&Edit", CopyEntries()},
        {L"&Issue", IssueEntries()},
        {L"&View",
         AppendGroup(AppendGroup(FilterEntries(), ConversationEntries()),
         {{L"&Refresh\tF5", [this] { Reload(SelectedNumber()); }}})},
    };
}

const Issue* IssueFrame::Selected() const {
    return RowAt(issues_, list_->SelectedRow());
}

std::int64_t IssueFrame::SelectedNumber() const {
    const Issue* issue = Selected();
    return issue ? issue->number : 0;
}

std::wstring IssueFrame::Cell(long row, long column) const {
    const Issue* issue = RowAt(issues_, row);
    if (!issue) return {};
    switch (static_cast<IssueColumn>(column)) {
        case kIssueState:     return issue->open ? L"open" : L"closed";
        case kIssueNumber:    return L"#" + std::to_wstring(issue->number);
        case kIssueTitle:     return issue->title;
        case kIssueAuthor:    return issue->author;
        case kIssueLabels:    return Join(issue->labels, L", ");
        case kIssueAssignees: return Join(issue->assignees, L", ");
        case kIssueMilestone: return issue->milestone;
        case kIssueUpdated:   return FormatForgeTime(issue->updated);
        case kIssueComments:
            return issue->comments >= 0 ? std::to_wstring(issue->comments) : L"";
        case kIssueColumnCount: break;
    }
    return {};
}

MenuEntries IssueFrame::IssueEntries() {
    const Issue* issue = Selected();
    const bool   ready = client_.has_value();
    const bool   has   = issue && ready;
    return {
        {L"&New issue...\tCtrl+N",                            [this] { CreateNew(); },     ready},
        {L"&Comment...\tCtrl+M",                              [this] { Comment(); },       has  },
        {L"&Edit labels, assignees and milestone...\tCtrl+E", [this] { EditFields(); },
         has                                                                                    },
        {has && !issue->open ? L"Re&open" : L"C&lose",        [this] { ToggleOpen(); },    has  },
        kMenuSeparator,
        {L"Create &branch...\tCtrl+B",                        [this] { CreateBranch(); },  has  },
        {L"Open in &browser\tCtrl+Shift+B",                   [this] { OpenInBrowser(); },
         issue && !issue->url.empty()                                                           },
    };
}

MenuEntries IssueFrame::CopyEntries() {
    const bool selected = Selected() != nullptr;
    return ScopedTo(
        list_,
        {
            {L"&Copy number and title\tCtrl+C", [this] { CopyIssue(false); }, selected},
            {L"Copy &link\tCtrl+Shift+C",       [this] { CopyIssue(true); },  selected},
    });
}

MenuEntries IssueFrame::FilterEntries() {
    MenuEntries entries;
    for (const FilterInfo& info : kFilters) {
        entries.push_back({info.menu, [this, filter = info.filter] { SetFilter(filter); },
                           true, true, filter_ == info.filter});
    }
    return entries;
}

MenuEntries IssueFrame::ConversationEntries() {
    const bool  any     = !starts_.empty();
    MenuEntries entries = ScopedTo(
        conversation_,
        {
            {L"Next &entry\tH",
             [this] { JumpToOffset(conversation_, text_, starts_, true); },  any},
            {L"Previous en&try\tShift+H",
             [this] { JumpToOffset(conversation_, text_, starts_, false); }, any},
    });
    return AppendGroup(entries, refs_.Entries(conversation_));
}

void IssueFrame::Report(const std::wstring& text) {
    SetStatusText(text);
    Announce(list_, text);
}

void IssueFrame::Reload(std::int64_t keep) {
    SetStatusText(L"Loading issues...");
    loader_.Run(
        [client = client_, cwd = params_.repo.cwd, filter = filter_, focus = focus_,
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
        GitResult<std::vector<Issue>> issues = ListIssues(*out.client, filter, &cancel);
        if (!issues) {
            out.error = issues.error();
            return out;
        }
        out.issues = std::move(*issues);
        if (focus > 0 &&
            std::ranges::find(out.issues, focus, &Issue::number) == out.issues.end()) {
            if (GitResult<Issue> one = LoadIssue(*out.client, focus, &cancel);
                one && !one->isPull) {
                out.focused = std::move(*one);
            }
        }
        return out;
    },
        [this, keep](Loaded loaded) { OnLoaded(std::move(loaded), keep); });
}

void IssueFrame::OnLoaded(Loaded loaded, std::int64_t keep) {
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
            ReportError(this, L"Issues", *loaded.error);
            Close();
            return;
        }
        SetStatusText(L"Loading failed. Press F5 to try again.");
        ClearDetail(loaded.error->message);
        Announce(list_, loaded.error->message);
        return;
    }
    if (firstConnect) SetTitle(GetTitle() + L" - " + client_->Target().repo.WebUrl());
    issues_ = std::move(loaded.issues);
    if (loaded.focused) issues_.insert(issues_.begin(), std::move(*loaded.focused));
    focus_ = 0;
    details_.clear();
    ShowIssues(keep);
    if (std::exchange(createAfterLoad_, false)) CreateNew();
}

void IssueFrame::ShowIssues(std::int64_t keep) {
    list_->ResetRows(issues_.size());
    const std::wstring summary = Count(issues_.size(), InfoOf(filter_).word);
    SetStatusText(summary);
    Announce(list_, summary);
    if (issues_.empty()) {
        shown_ = 0;
        ClearDetail(L"No " + std::wstring(InfoOf(filter_).word) + L"issues.");
        return;
    }
    const auto it  = std::ranges::find(issues_, keep, &Issue::number);
    const long row = it == issues_.end() ? 0 : static_cast<long>(it - issues_.begin());
    list_->SelectOnly(row);
    shown_ = -1;
    OnSelectionChanged();
}

void IssueFrame::SetFilter(PullFilter filter) {
    show_->SetSelection(static_cast<int>(filter));
    if (filter == filter_) return;
    filter_ = filter;
    (void)ConfigSet(kIssueFilterKey, InfoOf(filter).key);
    Reload(SelectedNumber());
}

void IssueFrame::OnSelectionChanged() {
    const Issue* issue = Selected();
    if (!issue || issue->number == shown_) return;
    if (const auto it = details_.find(issue->number); it != details_.end()) {
        ShowDetail(issue->number, it->second);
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

void IssueFrame::LoadDetail() {
    const Issue* issue = Selected();
    if (!issue || !client_ || details_.contains(issue->number)) return;
    struct Fetched {
        std::int64_t                      number = 0;
        GitResult<std::vector<PullEvent>> events;
    };
    detailTask_.Run([client = *client_, issue = *issue](ProcessCanceller& cancel) {
        return Fetched{issue.number, LoadIssueConversation(client, issue, &cancel)};
    }, [this](Fetched fetched) {
        if (!fetched.events) {
            ClearDetail(fetched.events.error().message);
            return;
        }
        IssueDetail detail;
        detail.text      = FormatConversation(*fetched.events, &detail.starts);
        const auto& kept = details_[fetched.number] = std::move(detail);
        if (SelectedNumber() == fetched.number) ShowDetail(fetched.number, kept);
    });
}

void IssueFrame::ShowDetail(std::int64_t number, const IssueDetail& detail) {
    shown_  = number;
    text_   = detail.text;
    starts_ = detail.starts;
    SetReadOnlyText(conversation_, text_);
}

void IssueFrame::ClearDetail(const std::wstring& text) {
    shown_ = 0;
    text_.clear();
    starts_.clear();
    SetReadOnlyText(conversation_, text);
}

template <typename Then>
void IssueFrame::WithFields(Then then) {
    if (!client_) return;
    if (fields_) {
        then();
        return;
    }
    SetStatusText(L"Loading labels and milestones...");
    action_.Run([client = *client_](ProcessCanceller& cancel) {
        return LoadIssueFields(client, &cancel);
    }, [this, then = std::move(then)](GitResult<IssueFields> fields) mutable {
        SetStatusText({});
        if (!fields) {
            ReportError(this, L"Issues", fields.error());
            return;
        }
        fields_ = std::move(*fields);
        then();
    });
}

void IssueFrame::CreateNew() {
    WithFields([this] {
        std::optional<NewIssue> issue = AskNewIssue(this, *fields_);
        if (!issue || !client_) return;
        SetStatusText(L"Creating the issue...");
        action_.Run(
            [client = *client_, issue = std::move(*issue),
             fields = *fields_](ProcessCanceller& cancel) {
            return CreateIssue(client, issue, fields, &cancel);
        },
            [this](GitResult<Issue> created) {
            if (!created) {
                SetStatusText(L"Creating the issue failed.");
                ReportError(this, L"New issue", created.error());
                return;
            }
            Report(L"Created issue #" + std::to_wstring(created->number) + L".");
            if (filter_ == PullFilter::Closed) {
                SetFilter(PullFilter::Open);
            } else {
                Reload(created->number);
            }
        });
    });
}

void IssueFrame::Comment() {
    const Issue* issue = Selected();
    if (!issue || !client_) return;
    const std::int64_t                number = issue->number;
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

void IssueFrame::EditFields() {
    if (!Selected()) return;
    WithFields([this, number = SelectedNumber()] {
        const auto it = std::ranges::find(issues_, number, &Issue::number);
        if (it == issues_.end() || !client_) return;
        const Issue                    issue = *it;
        const std::optional<IssueEdit> edit  = AskIssueFields(this, issue, *fields_);
        if (!edit || !client_) return;
        action_.Run(
            [client = *client_, number, edit = *edit,
             fields = *fields_](ProcessCanceller& cancel) {
            return UpdateIssue(client, number, edit, fields, &cancel);
        },
            [this, number](GitResult<> updated) {
            if (!updated) {
                ReportError(this, L"Edit failed", updated.error());
                return;
            }
            Report(L"Updated #" + std::to_wstring(number) + L".");
            Reload(number);
        });
    });
}

void IssueFrame::ToggleOpen() {
    const Issue* issue = Selected();
    if (!issue || !client_) return;
    const bool reopen = !issue->open;
    action_.Run(
        [client = *client_, number = issue->number, reopen](ProcessCanceller& cancel) {
        return SetIssueOpen(client, number, reopen, &cancel);
    }, [this, number = issue->number, reopen](GitResult<> changed) {
        if (!changed) {
            ReportError(this, reopen ? L"Reopen failed" : L"Close failed",
                        changed.error());
            return;
        }
        Report((reopen ? L"Reopened #" : L"Closed #") + std::to_wstring(number) + L".");
        Reload(number);
    });
}

void IssueFrame::CreateBranch() {
    const Issue* issue = Selected();
    if (!issue || !client_ || params_.repo.workTree.empty()) {
        if (issue && params_.repo.workTree.empty()) wxBell();
        return;
    }
    const std::optional<std::wstring> name = AskText(
        this, L"Create branch", L"&Branch name:", IssueBranchName(*issue),
        [](const std::wstring& text) {
        return Trim(text).empty() ? std::wstring(L"Enter a branch name.")
                                  : std::wstring();
    });
    if (!name) return;
    SetStatusText(L"Creating the branch...");
    action_.Run(
        [target = client_->Target(), name = Trim(*name),
         cwd = params_.repo.cwd](ProcessCanceller& cancel) {
        return CreateIssueBranch(target, name, cwd, &cancel);
    },
        [this](GitResult<std::wstring> branch) {
        if (!branch) {
            SetStatusText(L"Creating the branch failed.");
            ReportError(this, L"Create branch", branch.error());
            return;
        }
        Report(L"Switched to " + *branch + L".");
        NotifyRepositoryChanged();
    });
}

void IssueFrame::OpenInBrowser() {
    const Issue* issue = Selected();
    if (issue && !issue->url.empty() && !wxLaunchDefaultBrowser(issue->url)) wxBell();
}

void IssueFrame::CopyIssue(bool link) {
    const Issue* issue = Selected();
    if (!issue) return;
    SetClipboardText(link ? issue->url
                          : L"#" + std::to_wstring(issue->number) + L" " + issue->title);
}

void IssueFrame::SignIn() {
    if (!client_) return;
    if (std::optional<ForgeCredential> credential = SignInToForge(this, client_->Target(),
                                                                  params_.repo.cwd)) {
        client_ = client_->WithCredential(std::move(*credential));
        fields_.reset();
        Reload(SelectedNumber());
    }
}

void IssueFrame::SwitchAccount() {
    if (!client_) return;
    if (SwitchForgeAccount(this, client_->Target(), params_.repo.cwd)) {
        client_.reset();
        fields_.reset();
        askedSignIn_ = true;
        Reload(SelectedNumber());
    }
}

}

int ShowIssueWindow(const IssueWindowParams& params) {
    (new IssueFrame(params))->Present();
    return 0;
}

}
