#include "ui/CommitWindow.hpp"

#include "git/Config.hpp"
#include "git/WorkTree.hpp"
#include "ui/Shell.hpp"
#include "util/Text.hpp"

#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/DiffWindow.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"
#include "ui/WorkTreeActions.hpp"

#if GITTOOLS_FORGE
#include "forge/PullRequests.hpp"
#include "forge/PushNotes.hpp"
#include "ui/IssuePicker.hpp"
#include "ui/PullRequestWindow.hpp"
#include "ui/PushNotesDialog.hpp"
#endif

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/statusbr.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr int kStatusWidths[] = {-2, -1};

std::wstring RowText(const StatusEntry& e) {
    const std::wstring name = e.oldPath.empty() ? e.path : e.oldPath + L" -> " + e.path;
    return name + L", " + DescribeState(e);
}

struct Loaded {
    GitResult<WorkTreeStatus> status;
    OperationState            operation;
};

bool OfferPullAfterPush(const std::wstring& cwd) {
#if GITTOOLS_FORGE
    return ShouldOfferPullRequest(cwd, nullptr);
#else
    (void)cwd;
    return false;
#endif
}

struct Pushed {
    GitResult<> result;
    bool        offerPull = false;
#if GITTOOLS_FORGE
    std::optional<PushNotes> notes{};
#endif
};

Pushed PushAndLook(const PushPlan& plan, const std::wstring& remote,
                   const std::wstring& cwd, ProcessCanceller& cancel) {
    Pushed out;
#if GITTOOLS_FORGE
    std::optional<PushNotes> notes = PlanPushNotes(plan.branch, plan.hasUpstream, remote,
                                                   cwd);
#endif
    out.result = Push(plan, remote, cwd);
    if (!out.result) return out;
    out.offerPull = OfferPullAfterPush(cwd);
#if GITTOOLS_FORGE
    if (notes) {
        LoadPushNoteDetails(*notes, &cancel);
        if (!notes->issues.empty()) out.notes = std::move(notes);
    }
#else
    (void)cancel;
#endif
    return out;
}

struct Committed {
    GitResult<>                        commit;
    std::optional<GitResult<PushPlan>> plan{};
    Pushed                             push{};
};

class CommitFrame : public ToolFrame {
public:
    explicit CommitFrame(CommitWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;
    std::wstring             StatusText() const override;
    void                     OnRepositoryChanged() override { Reload(); }

private:
    const StatusEntry* SelectedEntry() const;
    std::wstring       SelectedFullPath() const;
    MenuEntries        FileEntries();
    MenuEntries        CheckEntries();

    void Reload();
    void ShowLoaded(Loaded loaded);
    void CheckAll(bool checked);
    void UpdateSubjectLength();
    void OnAmendToggled();

    void Commit(bool push);
    void FinishCommit(Committed done);
    void PushTo(const PushPlan& plan, const std::wstring& remote);
    void AfterPush(Pushed pushed);
    void CloseOrOfferPull(bool offer);

    void ViewDiff();
    void Discard();
    void Ignore();
    void CopyPath();
    void RunFileAction(const wchar_t* failure, std::function<GitResult<>()> action);

    CommitWindowParams           params_;
    std::vector<StatusEntry>     entries_;
    std::map<std::wstring, bool> checks_;
    bool                         firstLoad_ = true;
    bool                         hasHead_   = true;
    OperationState               operation_;
    std::wstring                 prefilled_;
    bool                         busy_    = false;
    wxTextCtrl*                  message_ = nullptr;
    wxCheckBox*                  amend_   = nullptr;
    wxCheckBox*                  signoff_ = nullptr;
    CheckList*                   files_   = nullptr;
    BackgroundTask               loader_{this};
    BackgroundTask               task_{this};
    BackgroundTask               prefill_{this};
#if GITTOOLS_FORGE
    std::unique_ptr<IssuePicker> picker_;
#endif
};

CommitFrame::CommitFrame(CommitWindowParams params)
    : ToolFrame(L"gittools - commit - " + params.repo.root, wxSize(820, 680),
                kCommitWindowKey),
      params_(std::move(params)) {
    GetStatusBar()->SetFieldsCount(2, kStatusWidths);
    wxPanel* panel = Panel();

    AddLabel(L"&Message");
    message_ = new wxTextCtrl(panel, wxID_ANY, wxEmptyString, wxDefaultPosition,
                              wxDefaultSize, wxTE_MULTILINE);
    AddPane(message_, 30);
#if GITTOOLS_FORGE
    picker_ = std::make_unique<IssuePicker>(this, message_, params_.repo);
#endif

    auto* options = new wxPanel(panel);
    auto* row     = new wxBoxSizer(wxHORIZONTAL);
    amend_        = CreateCheckBox(options, L"&Amend last commit", false);
    signoff_ = CreateCheckBox(options, L"Sign &off", ConfigGetBool(kSignOffKey, false));
    row->Add(amend_, 0, wxRIGHT, FromDIP(12));
    row->Add(signoff_);
    options->SetSizer(row);
    AddPane(options, 0);

    AddLabel(L"&Files");
    files_ = new CheckList(panel, FromDIP(wxSize(780, 240)));
    AddPane(files_, 40);

    auto* buttons = new wxPanel(panel);
    auto* bar     = new wxBoxSizer(wxHORIZONTAL);
    auto* commit  = new wxButton(buttons, wxID_ANY, L"&Commit");
    auto* push    = new wxButton(buttons, wxID_ANY, L"Commit and &push");
    bar->Add(commit, 0, wxRIGHT, FromDIP(8));
    bar->Add(push);
    buttons->SetSizer(bar);
    AddPane(buttons, 0);
    FinishLayout(files_, 20);

    commit->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Commit(false); });
    push->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Commit(true); });
    message_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { UpdateSubjectLength(); });
    amend_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { OnAmendToggled(); });
    signoff_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        ConfigSetBool(kSignOffKey, signoff_->GetValue());
    });
    files_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(files_, at, AppendGroup(FileEntries(), CheckEntries()));
    });
    Track(loader_);
    Track(task_);
    UpdateSubjectLength();
    Reload();
    Finish(message_);
}

std::vector<MenuSection> CommitFrame::Menus() {
    MenuEntries commit = {
        {L"&Commit\tCtrl+Enter",                [this] { Commit(false); }},
        {L"Commit and &push\tCtrl+Shift+Enter", [this] { Commit(true); } },
    };
    return {
        {L"&File", FileMenu(AppendGroup(commit, FileEntries()))},
        {L"&Edit",
         AppendGroup(
             AppendGroup(ScopedTo(files_, {{L"Copy &path\tCtrl+C", [this] { CopyPath(); },
                                            SelectedEntry() != nullptr}}),
         CheckEntries()),
#if GITTOOLS_FORGE
         picker_->Entries()
#else
             MenuEntries{}
#endif
                 )},
        {L"&View", {{L"&Refresh\tF5", [this] { Reload(); }}}},
    };
}

std::wstring CommitFrame::StatusText() const {
    if (busy_) return L"Working...";
    return ToolFrame::StatusText();
}

const StatusEntry* CommitFrame::SelectedEntry() const {
    return RowAt(entries_, files_->SelectedRow());
}

std::wstring CommitFrame::SelectedFullPath() const {
    const StatusEntry* e = SelectedEntry();
    return e ? RepoFilePath(params_.repo.workTree, e->path) : std::wstring();
}

MenuEntries CommitFrame::FileEntries() {
    const StatusEntry* e        = SelectedEntry();
    const std::wstring path     = SelectedFullPath();
    const bool         selected = e != nullptr;
    return ScopedTo(
        files_,
        {
            {L"&View diff\tEnter",        [this] { ViewDiff(); },                           selected                },
            {L"&Discard changes...\tDel", [this] { Discard(); },                            selected                },
            {L"&Ignore",                  [this] { Ignore(); },                             selected && e->untracked},
            {L"&Open file location",      [this] { RevealFile(this, SelectedFullPath()); },
             PathExists(ParentDirectory(path))                                                                      },
            {L"&Edit file\tCtrl+E",       [this] { EditFile(this, SelectedFullPath()); },
             selected && PathExists(path)                                                                           },
    });
}

MenuEntries CommitFrame::CheckEntries() {
    const bool any = !entries_.empty();
    return {
        {L"Check &all files",   [this] { CheckAll(true); },  any},
        {L"&Uncheck all files", [this] { CheckAll(false); }, any},
    };
}

void CommitFrame::Reload() {
    for (size_t i = 0; i < entries_.size(); ++i) {
        checks_[entries_[i].path] = files_->IsRowChecked(static_cast<long>(i));
    }
    loader_.Run(
        [cwd    = params_.repo.workTree,
         gitDir = params_.repo.gitDir](ProcessCanceller& cancel) {
        return Loaded{LoadStatus(cwd, &cancel), LoadOperation(gitDir)};
    },
        [this](Loaded loaded) { ShowLoaded(std::move(loaded)); });
}

void CommitFrame::ShowLoaded(Loaded loaded) {
    if (!loaded.status) {
        ReportError(this, L"Refresh failed", loaded.status.error());
        return;
    }
    const long         selected = files_->SelectedRow();
    const std::wstring keep     = RowWithin(selected, entries_.size()) >= 0
                                      ? entries_[static_cast<size_t>(selected)].path
                                      : std::wstring();
    entries_                    = std::move(loaded.status->entries);
    hasHead_                    = !loaded.status->headSha.empty();
    operation_                  = loaded.operation;

    const bool anyStaged = std::ranges::any_of(entries_, &StatusEntry::IsStaged);
    files_->ClearRows();
    long focus = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const StatusEntry& e       = entries_[i];
        bool               checked = false;
        if (const auto it = checks_.find(e.path); !firstLoad_ && it != checks_.end()) {
            checked = it->second;
        } else if (firstLoad_ && !params_.checked.empty()) {
            checked = std::ranges::find(params_.checked, e.path) != params_.checked.end();
        } else {
            checked = !e.conflicted && (anyStaged ? e.IsStaged() : true);
        }
        files_->AppendRow(RowText(e), checked);
        if (e.path == keep) focus = static_cast<long>(i);
    }
    if (!entries_.empty()) files_->SelectOnly(focus);
    firstLoad_ = false;

    std::wstring title = L"gittools - commit";
    if (!loaded.status->branch.empty()) title += L" on " + loaded.status->branch;
    if (operation_.operation != Operation::None)
        title += L" - " + DescribeOperation(operation_);
    SetTitle(title + L" - " + params_.repo.root);
}

void CommitFrame::CheckAll(bool checked) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        files_->SetRow(static_cast<long>(i), RowText(entries_[i]), checked);
    }
}

void CommitFrame::UpdateSubjectLength() {
    const std::wstring text    = message_->GetValue().ToStdWstring();
    const std::wstring subject = text.substr(0, text.find(L'\n'));
    SetStatusText(
        L"Subject: " + std::to_wstring(TrimRight(subject).size()) + L" characters", 1);
}

void CommitFrame::OnAmendToggled() {
    if (!amend_->GetValue()) {
        if (!prefilled_.empty() && message_->GetValue().ToStdWstring() == prefilled_) {
            message_->Clear();
        }
        prefilled_.clear();
        return;
    }
    if (!Trim(message_->GetValue().ToStdWstring()).empty()) return;
    prefill_.Run([cwd = params_.repo.workTree](ProcessCanceller&) {
        return LastCommitMessage(cwd);
    }, [this](std::wstring message) {
        if (!amend_->GetValue() || !Trim(message_->GetValue().ToStdWstring()).empty())
            return;
        prefilled_ = std::move(message);
        message_->ChangeValue(prefilled_);
        UpdateSubjectLength();
    });
}

void CommitFrame::Commit(bool push) {
    CommitRequest request;
    request.message = Trim(message_->GetValue().ToStdWstring());
    request.amend   = amend_->GetValue();
    request.signoff = signoff_->GetValue();
    request.merging = operation_.operation == Operation::Merge;
    if (request.message.empty()) {
        ShowError(this, L"Commit", L"Enter a commit message.");
        message_->SetFocus();
        return;
    }
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!files_->IsRowChecked(static_cast<long>(i))) continue;
        const StatusEntry&              e     = entries_[i];
        const std::vector<std::wstring> paths = EntryPaths(e);
        request.paths.insert(request.paths.end(), paths.begin(), paths.end());
        if (e.untracked) request.untracked.push_back(e.path);
    }
    if (request.paths.empty() && !request.amend) {
        ShowError(this, L"Commit", L"Check the files to commit.");
        files_->SetFocus();
        return;
    }
    busy_ = true;
    RefreshStatus();
    task_.Run([request, push, cwd = params_.repo.workTree](ProcessCanceller& cancel) {
        Committed done{CommitFiles(request, cwd)};
        if (!done.commit || !push) return done;
        done.plan = LoadPushPlan(cwd);
        if (*done.plan && ((*done.plan)->hasUpstream || !(*done.plan)->remote.empty())) {
            done.push = PushAndLook(**done.plan, (*done.plan)->remote, cwd, cancel);
        }
        return done;
    }, [this](Committed done) { FinishCommit(std::move(done)); });
}

void CommitFrame::FinishCommit(Committed done) {
    busy_ = false;
    RefreshStatus();
    if (!done.commit) {
        ReportError(this, L"Commit failed", done.commit.error());
        Reload();
        return;
    }
    NotifyRepositoryChanged();
    if (done.plan && !*done.plan) {
        ReportError(this, L"Push failed", done.plan->error());
    } else if (done.plan && !(*done.plan)->hasUpstream && (*done.plan)->remote.empty()) {
        const PushPlan&             plan   = **done.plan;
        const std::optional<size_t> choice = AskChoice(
            this, L"Push", L"Push the new branch to &remote:", plan.remotes);
        if (choice) {
            PushTo(plan, plan.remotes[*choice]);
            return;
        }
    } else if (!done.push.result) {
        ReportError(this, L"Push failed", done.push.result.error());
    }
    AfterPush(std::move(done.push));
}

void CommitFrame::AfterPush(Pushed pushed) {
#if GITTOOLS_FORGE
    if (pushed.notes) {
        if (std::optional<PushNoteUpdate> update = AskPushNotes(this, *pushed.notes)) {
            busy_ = true;
            RefreshStatus();
            task_.Run(
                [notes  = std::move(*pushed.notes),
                 update = std::move(*update)](ProcessCanceller& cancel) {
                return SendPushNotes(notes, update, &cancel);
            },
                [this, offer = pushed.offerPull](GitResult<> sent) {
                busy_ = false;
                RefreshStatus();
                if (!sent) ReportError(this, L"Updating the issues failed", sent.error());
                CloseOrOfferPull(offer);
            });
            return;
        }
    }
#endif
    CloseOrOfferPull(pushed.offerPull);
}

void CommitFrame::CloseOrOfferPull(bool offer) {
#if GITTOOLS_FORGE
    if (offer && AskYesNo(this, L"Pull request",
                          L"No pull request is open for this branch. Create one?")) {
        ShowPullRequestWindow({params_.repo, true});
    }
#else
    (void)offer;
#endif
    Close();
}

void CommitFrame::PushTo(const PushPlan& plan, const std::wstring& remote) {
    busy_ = true;
    RefreshStatus();
    task_.Run([plan, remote, cwd = params_.repo.workTree](ProcessCanceller& cancel) {
        return PushAndLook(plan, remote, cwd, cancel);
    }, [this](Pushed pushed) {
        busy_ = false;
        RefreshStatus();
        if (!pushed.result) ReportError(this, L"Push failed", pushed.result.error());
        NotifyRepositoryChanged();
        AfterPush(std::move(pushed));
    });
}

void CommitFrame::ViewDiff() {
    const StatusEntry* e = SelectedEntry();
    if (!e) return;
    DiffWindowParams p;
    p.title    = L"Diff: " + e->path + L" - working tree";
    p.workTree = params_.repo.workTree;
    p.load     = [entry = *e, hasHead = hasHead_,
              cwd = params_.repo.workTree](ProcessCanceller& cancel) {
        return LoadWorkTreeDiff({entry}, hasHead, cwd, &cancel);
    };
    ShowDiffWindow(this, p);
}

void CommitFrame::Discard() {
    const StatusEntry* e = SelectedEntry();
    if (!e || !AskDiscard(this, {*e})) return;
    RunFileAction(L"Discard failed", [entry = *e, cwd = params_.repo.workTree] {
        return DiscardEntries({entry}, cwd);
    });
}

void CommitFrame::Ignore() {
    const StatusEntry* e = SelectedEntry();
    if (!e || !e->untracked) return;
    RunFileAction(L"Ignore failed", [path = e->path, cwd = params_.repo.workTree] {
        return IgnorePaths({path}, cwd);
    });
}

void CommitFrame::CopyPath() {
    if (const StatusEntry* e = SelectedEntry()) SetClipboardText(e->path);
}

void CommitFrame::RunFileAction(const wchar_t*               failure,
                                std::function<GitResult<>()> action) {
    task_.Run([action = std::move(action)](ProcessCanceller&) { return action(); },
              [this, failure](GitResult<> result) {
        if (!result) ReportError(this, failure, result.error());
        NotifyRepositoryChanged();
    });
}

}

void ShowCommitWindow(const CommitWindowParams& params) {
    (new CommitFrame(params))->Present();
}

}
