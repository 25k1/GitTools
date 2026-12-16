#include "ui/ConflictWindow.hpp"

#include "git/Config.hpp"
#include "git/WorkTree.hpp"

#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/ChangeList.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"
#include "ui/WorkTreeActions.hpp"

#include <wx/panel.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

struct Loaded {
    GitResult<WorkTreeStatus> status;
    OperationState            operation;
};

std::wstring Guidance(const OperationState& op, size_t conflicts) {
    std::wstring text = op.operation == Operation::None
                            ? std::wstring(L"Applying a stash left conflicts")
                            : DescribeOperation(op);
    if (op.operation == Operation::None) {
        text += conflicts > 0
                    ? L"\n\nResolve the conflicted files and mark them resolved "
                      L"with Space. The stash was kept."
                    : L"\n\nNo conflicts are left.";
    } else if (conflicts > 0) {
        text += L"\n\n" + std::to_wstring(conflicts) +
                (conflicts == 1 ? L" file has" : L" files have") +
                L" conflicts. Resolve them, mark them resolved with Space, then continue "
                L"with Ctrl+Enter.";
    } else {
        text += L"\n\nNo conflicts are left. Continue with Ctrl+Enter.";
    }
    return text;
}

class ConflictFrame : public ToolFrame {
public:
    explicit ConflictFrame(RepoContext repo);

protected:
    std::vector<MenuSection> Menus() override;
    std::wstring             StatusText() const override;
    void                     OnRepositoryChanged() override { Reload(); }

private:
    std::vector<StatusEntry> SelectedEntries() const;
    MenuEntries              OperationEntries();
    MenuEntries              ResolveEntries();

    void Reload();
    void ShowLoaded(Loaded loaded);
    void MarkResolved();
    void Run(const wchar_t* failure,
             GitResult<> (*action)(Operation, const std::wstring&));
    void Abort();

    std::optional<ChangesDiff> DiffOf(const std::vector<size_t>& rows) const;

    RepoContext              repo_;
    std::vector<StatusEntry> entries_;
    OperationState           operation_;
    bool                     conflicted_ = false;
    bool                     busy_       = false;
    wxTextCtrl*              state_      = nullptr;
    ChangeList*              files_      = nullptr;
    BackgroundTask           loader_{this};
    BackgroundTask           task_{this};
};

ConflictFrame::ConflictFrame(RepoContext repo)
    : ToolFrame(L"gittools - " + repo.root, wxSize(820, 600), kConflictWindowKey),
      repo_(std::move(repo)) {
    AddLabel(L"&State");
    state_ = CreateReadOnlyText(Panel());
    AddPane(state_, 18);
    AddLabel(L"&Files");
    files_ = new ChangeList(
        Panel(), repo_.workTree,
        [this](const std::vector<size_t>& rows) { return DiffOf(rows); });
    files_->WithContextEntries([this] { return ResolveEntries(); });
    AddPane(files_, 50);
    FinishLayout(files_, 32);
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
        event.Skip();
        if (event.GetActive() && !busy_) Reload();
    });
    Track(loader_);
    Track(task_);
    Reload();
    Finish(files_);
}

std::vector<MenuSection> ConflictFrame::Menus() {
    return {
        {L"&File", FileMenu(files_->FileEntries())},
        {L"&Edit", files_->EditEntries()},
        {L"&Operation", AppendGroup(OperationEntries(), ResolveEntries())},
        {L"&View", {{L"&Refresh\tF5", [this] { Reload(); }}}},
    };
}

std::wstring ConflictFrame::StatusText() const {
    return busy_ ? std::wstring(L"Working...") : ToolFrame::StatusText();
}

MenuEntries ConflictFrame::OperationEntries() {
    const bool active = operation_.operation != Operation::None && !busy_;
    return {
        {L"&Continue\tCtrl+Enter", [this] { Run(L"Continue failed", ContinueOperation); },
         active                                                                                  },
        {L"&Skip this commit",     [this] { Run(L"Skip failed", SkipOperation); },
         active && operation_.operation != Operation::Merge                                      },
        {L"&Abort...",             [this] { Abort(); },                                    active},
    };
}

MenuEntries ConflictFrame::ResolveEntries() {
    const std::vector<StatusEntry> selected = SelectedEntries();
    const bool conflicted = std::ranges::any_of(selected, &StatusEntry::conflicted);
    return ScopedTo(
        files_, {
                    {L"Mark &resolved\tSpace", [this] { MarkResolved(); }, conflicted}
    });
}

std::vector<StatusEntry> ConflictFrame::SelectedEntries() const {
    std::vector<StatusEntry> selected;
    for (size_t row : files_->SelectedChangeRows()) {
        if (row < entries_.size()) selected.push_back(entries_[row]);
    }
    return selected;
}

void ConflictFrame::Reload() {
    loader_.Run([cwd = repo_.workTree, gitDir = repo_.gitDir](ProcessCanceller& cancel) {
        return Loaded{LoadStatus(cwd, &cancel), LoadOperation(gitDir)};
    }, [this](Loaded loaded) { ShowLoaded(std::move(loaded)); });
}

void ConflictFrame::ShowLoaded(Loaded loaded) {
    if (!loaded.status) {
        ReportError(this, L"Refresh failed", loaded.status.error());
        return;
    }
    const bool wasActive = operation_.operation != Operation::None || conflicted_;
    operation_           = loaded.operation;
    conflicted_ = std::ranges::any_of(loaded.status->entries, &StatusEntry::conflicted);
    if (operation_.operation == Operation::None && !conflicted_) {
        if (wasActive) NotifyRepositoryChanged();
        Close();
        return;
    }
    entries_ = std::move(loaded.status->entries);
    std::ranges::stable_partition(entries_, &StatusEntry::conflicted);
    std::vector<FileChange> changes;
    for (const StatusEntry& e : entries_) changes.push_back(ToFileChange(e));
    const std::vector<size_t> selected = files_->SelectedChangeRows();
    files_->SetChanges(std::move(changes));
    if (!entries_.empty()) {
        const size_t row = selected.empty()
                               ? 0
                               : std::min(selected.front(), entries_.size() - 1);
        files_->SelectOnly(static_cast<long>(row));
    }
    const size_t conflicts = static_cast<size_t>(
        std::ranges::count_if(entries_, &StatusEntry::conflicted));
    SetReadOnlyText(state_, NativeLineEnds(Guidance(operation_, conflicts)));
    SetTitle(L"gittools - " +
             (operation_.operation == Operation::None
                  ? std::wstring(L"conflicts")
                  : OperationCommand(operation_.operation) + L" in progress") +
             L" - " + repo_.root);
}

void ConflictFrame::MarkResolved() {
    std::vector<std::wstring> paths;
    for (const StatusEntry& e : SelectedEntries()) {
        if (e.conflicted) paths.push_back(e.path);
    }
    if (paths.empty()) return;
    busy_ = true;
    task_.Run([paths, cwd = repo_.workTree](ProcessCanceller&) {
        return StagePaths(paths, cwd);
    }, [this](GitResult<> result) {
        busy_ = false;
        if (!result) ReportError(this, L"Mark resolved failed", result.error());
        Reload();
    });
}

void ConflictFrame::Run(const wchar_t* failure,
                        GitResult<> (*action)(Operation, const std::wstring&)) {
    busy_ = true;
    RefreshStatus();
    task_.Run([action, operation = operation_.operation, cwd = repo_.workTree](
                  ProcessCanceller&) { return action(operation, cwd); },
              [this, failure](GitResult<> result) {
        busy_ = false;
        RefreshStatus();
        if (!result) ReportError(this, failure, result.error());
        Reload();
    });
}

void ConflictFrame::Abort() {
    const std::wstring verb = OperationCommand(operation_.operation);
    if (!AskYesNo(this, L"Abort " + verb,
                  L"Abort the " + verb +
                      L" and return to the state before it started?\n\nChanges made "
                      L"while resolving it are lost.",
                  true)) {
        return;
    }
    Run(L"Abort failed", AbortOperation);
}

std::optional<ChangesDiff> ConflictFrame::DiffOf(const std::vector<size_t>& rows) const {
    std::vector<StatusEntry> selected;
    for (size_t row : rows) {
        if (row < entries_.size()) selected.push_back(entries_[row]);
    }
    return ChangesDiff{
        L"working tree", {}, WorkTreeDiff(selected, true, repo_.workTree), {}};
}

}

void ShowConflictWindow(const RepoContext& repo) {
    (new ConflictFrame(repo))->Present();
}

}
