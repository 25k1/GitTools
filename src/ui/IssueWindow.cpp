#include "ui/IssueWindow.hpp"

#include "forge/Dates.hpp"
#include "forge/ForgeTracker.hpp"
#include "forge/Issues.hpp"
#include "forge/Redmine.hpp"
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
#include "ui/RedmineLogin.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/choice.h>
#include <wx/datetime.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <algorithm>
#include <array>
#include <cwctype>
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
    TrackerPtr              tracker;
    std::optional<GitError> error;
    bool                    needsSignIn = false;
    std::vector<Issue>      issues;
    std::optional<Issue>    focused;
};

struct IssueDetail {
    std::wstring        text;
    std::vector<size_t> starts;
};

std::wstring Count(size_t n, const wchar_t* word) {
    return std::to_wstring(n) + L" " + word + L"issue" + (n == 1 ? L"" : L"s");
}

struct FieldControl {
    wxTextCtrl* text   = nullptr;
    wxChoice*   choice = nullptr;
    CheckList*  checks = nullptr;
};

std::vector<FieldControl> AddTrackerFields(FormDialog&                    dialog,
                                           const std::vector<IssueField>& fields) {
    std::vector<FieldControl> controls;
    for (const IssueField& field : fields) {
        FieldControl control;
        switch (field.kind) {
            case FieldKind::Text:
                control.text = AddFormField(dialog, field.label.c_str(), field.text);
                break;
            case FieldKind::Choice: {
                control.choice = dialog.AddLabeled(
                    field.label.c_str(),
                    [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
                if (field.optional) control.choice->Append(L"None");
                int pick = field.optional || field.choices.empty() ? 0 : -1;
                for (const FieldChoice& choice : field.choices) {
                    if (!field.selected.empty() && choice.id == field.selected.front()) {
                        pick = static_cast<int>(control.choice->GetCount());
                    }
                    control.choice->Append(choice.name);
                }
                control.choice->SetSelection(std::max(pick, 0));
                break;
            }
            case FieldKind::MultiChoice:
                if (field.choices.empty()) break;
                dialog.Add(dialog.NewLabel(field.label.c_str()));
                control.checks = new CheckList(&dialog, dialog.FromDIP(wxSize(420, 120)));
                for (const FieldChoice& choice : field.choices) {
                    control.checks->AppendRow(
                        choice.name, std::ranges::find(field.selected, choice.id) !=
                                         field.selected.end());
                }
                dialog.Add(control.checks, 1, true);
                break;
        }
        controls.push_back(control);
    }
    return controls;
}

wxWindow* FirstControl(const std::vector<FieldControl>& controls) {
    for (const FieldControl& control : controls) {
        if (control.text) return control.text;
        if (control.choice) return control.choice;
        if (control.checks) return control.checks;
    }
    return nullptr;
}

void ReadTrackerFields(const std::vector<FieldControl>& controls,
                       std::vector<IssueField>&         fields) {
    for (size_t i = 0; i < controls.size() && i < fields.size(); ++i) {
        IssueField&         field   = fields[i];
        const FieldControl& control = controls[i];
        if (control.text) field.text = FieldText(control.text);
        if (control.choice) {
            const int    pick  = control.choice->GetSelection();
            const size_t index = static_cast<size_t>(std::max(pick, 0));
            const size_t skip  = field.optional ? 1 : 0;
            field.selected.clear();
            if (pick >= 0 && index >= skip && index - skip < field.choices.size()) {
                field.selected.push_back(field.choices[index - skip].id);
            }
        }
        if (control.checks) {
            field.selected.clear();
            for (size_t row = 0;
                 row < control.checks->RowCount() && row < field.choices.size(); ++row) {
                if (control.checks->IsRowChecked(static_cast<long>(row))) {
                    field.selected.push_back(field.choices[row].id);
                }
            }
        }
    }
}

struct NewIssueInput {
    std::wstring            title;
    std::wstring            body;
    std::vector<IssueField> fields;
};

std::optional<NewIssueInput> AskNewIssue(wxWindow*               owner,
                                         std::vector<IssueField> fields) {
    const std::wstring              title = L"New issue";
    FormDialog                      dialog(owner, title);
    wxTextCtrl*                     name     = AddFormField(dialog, L"&Title:", {});
    wxTextCtrl*                     body     = AddFormText(dialog, L"&Description:", {});
    const std::vector<FieldControl> controls = AddTrackerFields(dialog, fields);
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        if (!FieldText(name).empty()) return true;
        ShowError(&dialog, title, L"Enter a title.");
        name->SetFocus();
        return false;
    });
    if (!dialog.Run(name)) return std::nullopt;
    ReadTrackerFields(controls, fields);
    return NewIssueInput{FieldText(name), FieldText(body), std::move(fields)};
}

std::optional<std::vector<IssueField>> AskIssueFields(wxWindow*               owner,
                                                      std::int64_t            number,
                                                      std::vector<IssueField> fields) {
    FormDialog                      dialog(owner, L"Edit #" + std::to_wstring(number));
    const std::vector<FieldControl> controls = AddTrackerFields(dialog, fields);
    wxWindow*                       focus    = FirstControl(controls);
    if (!focus) {
        ShowError(owner, L"Edit issue", L"There are no fields to choose from.");
        return std::nullopt;
    }
    if (!dialog.Run(focus)) return std::nullopt;
    ReadTrackerFields(controls, fields);
    return fields;
}

bool IsDate(const std::wstring& text) {
    if (text.size() != 10 || text[4] != L'-' || text[7] != L'-') return false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (i != 4 && i != 7 && !std::iswdigit(text[i])) return false;
    }
    return true;
}

std::optional<TimeEntry> AskTimeEntry(wxWindow* owner, std::int64_t number,
                                      const std::vector<FieldChoice>& activities) {
    const std::wstring title = L"Log time on #" + std::to_wstring(number);
    FormDialog         dialog(owner, title);
    wxTextCtrl*        hours    = AddFormField(dialog, L"&Hours:", {});
    wxChoice*          activity = nullptr;
    if (!activities.empty()) {
        activity = dialog.AddLabeled(L"&Activity:", [](wxWindow* parent) {
            return new wxChoice(parent, wxID_ANY);
        });
        for (const FieldChoice& choice : activities) activity->Append(choice.name);
        activity->SetSelection(0);
    }
    wxTextCtrl* date    = AddFormField(dialog, L"&Date:",
                                       wxDateTime::Today().FormatISODate().ToStdWstring());
    wxTextCtrl* comment = AddFormField(dialog, L"&Comment:", {});
    dialog.CheckBeforeOk([&] {
        if (!ParseHours(FieldText(hours))) {
            ShowError(&dialog, title, L"Enter the hours, like 1.5, 1:30 or 90m.");
            hours->SetFocus();
            return false;
        }
        if (!IsDate(FieldText(date))) {
            ShowError(&dialog, title, L"Enter the date as YYYY-MM-DD.");
            date->SetFocus();
            return false;
        }
        return true;
    });
    if (!dialog.Run(hours)) return std::nullopt;
    TimeEntry entry;
    entry.hours = *ParseHours(FieldText(hours));
    if (activity && activity->GetSelection() >= 0) {
        entry.activity = activities[static_cast<size_t>(activity->GetSelection())].id;
    }
    entry.date    = FieldText(date);
    entry.comment = FieldText(comment);
    return entry;
}

std::wstring HoursText(double hours) {
    std::wstring text = std::to_wstring(hours);
    while (text.ends_with(L'0')) text.pop_back();
    if (text.ends_with(L'.')) text.pop_back();
    return text + (hours == 1 ? L" hour" : L" hours");
}

TrackerPtr SignedIn(wxWindow* owner, const TrackerPtr& tracker, const std::wstring& cwd) {
    if (tracker->Kind() == TrackerKind::Forge) {
        const auto& forge = static_cast<const ForgeTracker&>(*tracker);
        if (std::optional<ForgeCredential> credential = SignInToForge(
                owner, forge.Client().Target(), cwd)) {
            return std::make_shared<const ForgeTracker>(
                forge.Client().WithCredential(std::move(*credential)));
        }
        return nullptr;
    }
    const auto& redmine = static_cast<const RedmineTracker&>(*tracker);
    if (std::optional<ForgeCredential> credential = SignInToRedmine(
            owner, redmine.Client().Url(), cwd)) {
        return std::make_shared<const RedmineTracker>(
            redmine.Client().WithCredential(std::move(*credential)), redmine.Project());
    }
    return nullptr;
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
    void WithFields(const Issue* issue, Then then);

    void CreateNew();
    void Comment();
    void EditFields();
    void ToggleOpen();
    void LogTime();
    void CreateBranch();
    void OpenInBrowser();
    void CopyIssue(bool link);
    void SignIn();
    void SwitchAccount();
    void LinkRedmine();
    void UseSource(const wchar_t* source);
    void Restart();

    IssueWindowParams                   params_;
    std::wstring                        title_;
    PullFilter                          filter_ = LoadIssueFilter();
    TrackerPtr                          tracker_;
    std::vector<Issue>                  issues_;
    std::map<std::int64_t, IssueDetail> details_;
    std::int64_t                        shown_ = 0;
    std::wstring                        text_;
    std::vector<size_t>                 starts_;
    bool                                askedSignIn_ = false;
    bool                                linked_      = false;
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
      title_(GetTitle().ToStdWstring()),
      linked_(LoadRedmineLink(params_.repo.cwd).has_value()),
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
    const bool ready   = tracker_ != nullptr;
    const bool forge   = ready && tracker_->Kind() == TrackerKind::Forge;
    const bool redmine = ready && tracker_->Kind() == TrackerKind::Redmine;
    const bool linked  = redmine || linked_;
    return {
        {L"&File", FileMenu({
                       {L"&Sign in...", [this] { SignIn(); }, ready},
                       {L"S&witch account...", [this] { SwitchAccount(); }, forge},
                       kMenuSeparator,
                       {L"&Link Redmine project...", [this] { LinkRedmine(); }},
                       {L"Issues from &GitHub or Gitea", [this] { UseSource(L"forge"); },
                        true, true, forge},
                       {L"Issues from &Redmine", [this] { UseSource(L"redmine"); },
                        linked, true, redmine},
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
        case kIssueState:
            if (!issue->status.empty()) return issue->status;
            return issue->open ? L"open" : L"closed";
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
    const Issue* issue   = Selected();
    const bool   ready   = tracker_ != nullptr;
    const bool   has     = issue && ready;
    const bool   redmine = ready && tracker_->Kind() == TrackerKind::Redmine;
    MenuEntries  entries = {
        {L"&New issue...\tCtrl+N",                                                [this] { CreateNew(); },     ready},
        {L"&Comment...\tCtrl+M",                                                  [this] { Comment(); },       has  },
        {redmine ? L"&Edit status and fields...\tCtrl+E"
                  : L"&Edit labels, assignees and milestone...\tCtrl+E",
         [this] { EditFields(); },                                                                             has  },
        {has && !issue->open ? L"Re&open" : L"C&lose",                            [this] { ToggleOpen(); },    has  },
        kMenuSeparator,
        {L"Create &branch...\tCtrl+B",                                            [this] { CreateBranch(); },  has  },
        {L"Open in &browser\tCtrl+Shift+B",                                       [this] { OpenInBrowser(); },
         issue && !issue->url.empty()                                                                               },
    };
    if (ready && tracker_->LogsTime()) {
        entries.insert(entries.begin() + 5,
                       {L"Log &time...\tCtrl+T", [this] { LogTime(); }, has});
    }
    return entries;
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
        [tracker = tracker_, cwd = params_.repo.cwd, filter = filter_, focus = focus_,
         askSignIn = !askedSignIn_](ProcessCanceller& cancel) {
        Loaded out;
        if (tracker) {
            out.tracker = tracker;
        } else if (GitResult<TrackerPtr> opened = OpenTracker(cwd, &cancel)) {
            out.tracker = std::move(*opened);
        } else {
            out.error = opened.error();
            return out;
        }
        if (!out.tracker->HasCredential() && askSignIn) {
            out.needsSignIn = true;
            return out;
        }
        GitResult<std::vector<Issue>> issues = out.tracker->ListIssues(filter, &cancel);
        if (!issues) {
            out.error = issues.error();
            return out;
        }
        out.issues = std::move(*issues);
        if (focus > 0 &&
            std::ranges::find(out.issues, focus, &Issue::number) == out.issues.end()) {
            if (GitResult<Issue> one = out.tracker->LoadIssue(focus, &cancel);
                one && !one->isPull) {
                out.focused = std::move(*one);
            }
        }
        return out;
    },
        [this, keep](Loaded loaded) { OnLoaded(std::move(loaded), keep); });
}

void IssueFrame::OnLoaded(Loaded loaded, std::int64_t keep) {
    const bool firstConnect = !tracker_ && loaded.tracker;
    if (loaded.tracker) tracker_ = std::move(loaded.tracker);
    if (firstConnect) SetTitle(title_ + L" - " + tracker_->Title());
    if (loaded.needsSignIn) {
        askedSignIn_ = true;
        if (TrackerPtr signedIn = SignedIn(this, tracker_, params_.repo.cwd)) {
            tracker_ = std::move(signedIn);
        }
        Reload(keep);
        return;
    }
    if (loaded.error) {
        if (!tracker_) {
            if (AskYesNo(this, L"Issues",
                         loaded.error->message +
                             L"\n\nLink a Redmine project to this repository instead?",
                         true) &&
                LinkRedmineProject(this, params_.repo.cwd)) {
                Restart();
                return;
            }
            Close();
            return;
        }
        SetStatusText(L"Loading failed. Press F5 to try again.");
        ClearDetail(loaded.error->message);
        Announce(list_, loaded.error->message);
        return;
    }
    issues_ = std::move(loaded.issues);
    if (loaded.focused) issues_.insert(issues_.begin(), std::move(*loaded.focused));
    focus_ = 0;
    details_.clear();
    ShowIssues(keep);
    if (std::exchange(createAfterLoad_, false)) CreateNew();
}

void IssueFrame::Restart() {
    linked_ = LoadRedmineLink(params_.repo.cwd).has_value();
    tracker_.reset();
    askedSignIn_ = false;
    issues_.clear();
    details_.clear();
    list_->ResetRows(0);
    ClearDetail({});
    SetTitle(title_);
    Reload(0);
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
    if (!issue || !tracker_ || details_.contains(issue->number)) return;
    struct Fetched {
        std::int64_t                      number = 0;
        GitResult<std::vector<PullEvent>> events;
    };
    detailTask_.Run([tracker = tracker_, issue = *issue](ProcessCanceller& cancel) {
        return Fetched{issue.number, tracker->LoadConversation(issue, &cancel)};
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
void IssueFrame::WithFields(const Issue* issue, Then then) {
    if (!tracker_) return;
    std::optional<Issue> copy;
    if (issue) copy = *issue;
    SetStatusText(L"Loading the fields...");
    action_.Run([tracker = tracker_, copy](ProcessCanceller& cancel) {
        return tracker->LoadFields(copy ? &*copy : nullptr, &cancel);
    }, [this, then = std::move(then)](GitResult<std::vector<IssueField>> fields) mutable {
        SetStatusText({});
        if (!fields) {
            ReportError(this, L"Issues", fields.error());
            return;
        }
        then(std::move(*fields));
    });
}

void IssueFrame::CreateNew() {
    WithFields(nullptr, [this](std::vector<IssueField> fields) {
        std::optional<NewIssueInput> input = AskNewIssue(this, std::move(fields));
        if (!input || !tracker_) return;
        SetStatusText(L"Creating the issue...");
        action_.Run(
            [tracker = tracker_, input = std::move(*input)](ProcessCanceller& cancel) {
            return tracker->CreateIssue(input.title, input.body, input.fields, &cancel);
        }, [this](GitResult<Issue> created) {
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
    if (!issue || !tracker_) return;
    const std::int64_t                number = issue->number;
    const std::optional<std::wstring> text   = AskComment(
        this, L"Comment on #" + std::to_wstring(number));
    if (!text) return;
    action_.Run([tracker = tracker_, number, text = *text](ProcessCanceller& cancel) {
        return tracker->Comment(number, text, &cancel);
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
    const Issue* issue = Selected();
    if (!issue) return;
    WithFields(issue, [this, number = issue->number](std::vector<IssueField> fields) {
        std::optional<std::vector<IssueField>> edited = AskIssueFields(this, number,
                                                                       std::move(fields));
        if (!edited || !tracker_) return;
        action_.Run(
            [tracker = tracker_, number,
             edited  = std::move(*edited)](ProcessCanceller& cancel) {
            return tracker->UpdateIssue(number, edited, &cancel);
        },
            [this, number](GitResult<> updated) {
            if (!updated) {
                ReportError(this, L"Edit failed", updated.error());
                return;
            }
            details_.erase(number);
            Report(L"Updated #" + std::to_wstring(number) + L".");
            Reload(number);
        });
    });
}

void IssueFrame::ToggleOpen() {
    const Issue* issue = Selected();
    if (!issue || !tracker_) return;
    const bool reopen = !issue->open;
    action_.Run(
        [tracker = tracker_, number = issue->number, reopen](ProcessCanceller& cancel) {
        return tracker->SetOpen(number, reopen, &cancel);
    }, [this, number = issue->number, reopen](GitResult<> changed) {
        if (!changed) {
            ReportError(this, reopen ? L"Reopen failed" : L"Close failed",
                        changed.error());
            return;
        }
        details_.erase(number);
        Report((reopen ? L"Reopened #" : L"Closed #") + std::to_wstring(number) + L".");
        Reload(number);
    });
}

void IssueFrame::LogTime() {
    const Issue* issue = Selected();
    if (!issue || !tracker_ || !tracker_->LogsTime()) return;
    SetStatusText(L"Loading the activities...");
    action_.Run([tracker = tracker_](ProcessCanceller& cancel) {
        return tracker->TimeActivities(&cancel);
    }, [this, number = issue->number](GitResult<std::vector<FieldChoice>> activities) {
        SetStatusText({});
        if (!activities) {
            ReportError(this, L"Log time", activities.error());
            return;
        }
        const std::optional<TimeEntry> entry = AskTimeEntry(this, number, *activities);
        if (!entry || !tracker_) return;
        action_.Run(
            [tracker = tracker_, number, entry = *entry](ProcessCanceller& cancel) {
            return tracker->LogTime(number, entry, &cancel);
        }, [this, number, hours = entry->hours](GitResult<> logged) {
            if (!logged) {
                ReportError(this, L"Log time", logged.error());
                return;
            }
            Report(L"Logged " + HoursText(hours) + L" on #" + std::to_wstring(number) +
                   L".");
        });
    });
}

void IssueFrame::CreateBranch() {
    const Issue* issue = Selected();
    if (!issue || !tracker_ || params_.repo.workTree.empty()) {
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
    std::optional<ForgeTarget> target;
    if (tracker_->Kind() == TrackerKind::Forge) {
        target = static_cast<const ForgeTracker&>(*tracker_).Client().Target();
    }
    SetStatusText(L"Creating the branch...");
    action_.Run(
        [target = std::move(target), name = Trim(*name),
         cwd = params_.repo.cwd](ProcessCanceller& cancel) {
        return CreateIssueBranch(target ? &*target : nullptr, name, cwd, &cancel);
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
    if (!tracker_) return;
    if (TrackerPtr signedIn = SignedIn(this, tracker_, params_.repo.cwd)) {
        tracker_ = std::move(signedIn);
        Reload(SelectedNumber());
    }
}

void IssueFrame::SwitchAccount() {
    if (!tracker_ || tracker_->Kind() != TrackerKind::Forge) return;
    const auto& forge = static_cast<const ForgeTracker&>(*tracker_);
    if (SwitchForgeAccount(this, forge.Client().Target(), params_.repo.cwd)) {
        tracker_.reset();
        askedSignIn_ = true;
        Reload(SelectedNumber());
    }
}

void IssueFrame::LinkRedmine() {
    if (LinkRedmineProject(this, params_.repo.cwd)) Restart();
}

void IssueFrame::UseSource(const wchar_t* source) {
    if (GitResult<> set = SetIssueSource(source, params_.repo.cwd); !set) {
        ReportError(this, L"Issues", set.error());
        return;
    }
    Restart();
}

}

int ShowIssueWindow(const IssueWindowParams& params) {
    (new IssueFrame(params))->Present();
    return 0;
}

}
