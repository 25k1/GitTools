#include "ui/LogFrame.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/CommitWindow.hpp"
#include "ui/ConflictWindow.hpp"
#include "ui/FormDialog.hpp"
#include "ui/WorkTreeActions.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

void LogFrame::Rewrite(RewriteKind kind) {
    const std::optional<Commit> c = SelectedCommit();
    if (!c || params_.repo.workTree.empty() || workTask_.Running()) return;
    if (kind == RewriteKind::Drop &&
        !AskYesNo(this, L"Drop commit",
                  L"Remove " + c->shortSha + L" " + c->subject +
                      L" from the branch?\n\nUndo last rewrite (Ctrl+Z) brings it back.",
                  true)) {
        return;
    }
    workTask_.Run(
        [kind, sha = c->fullSha, cwd = params_.repo.workTree](ProcessCanceller&) {
        return PlanRewrite(kind, sha, CaptureTodoEditor, cwd);
    }, [this](GitResult<RewritePlan> plan) {
        RefreshStatus();
        if (!plan) {
            ReportError(this, L"Rewrite failed", plan.error());
            return;
        }
        std::wstring message;
        if (plan->kind == RewriteKind::Reword || plan->kind == RewriteKind::Squash) {
            const std::optional<std::wstring> edited = AskMessage(
                this,
                plan->kind == RewriteKind::Reword ? L"Reword commit"
                                                  : L"Squash into previous commit",
                L"&Message:", plan->message);
            if (!edited) return;
            if (plan->kind == RewriteKind::Reword &&
                TrimRight(*edited) == plan->message) {
                return;
            }
            message = *edited;
        }
        ApplyPlannedRewrite(std::move(*plan), std::move(message));
    });
    RefreshStatus();
}

void LogFrame::ApplyPlannedRewrite(RewritePlan plan, std::wstring message) {
    struct Applied {
        GitResult<>    result;
        OperationState operation;
    };
    workTask_.Run(
        [plan = std::move(plan), message = std::move(message),
         cwd    = params_.repo.workTree,
         gitDir = params_.repo.gitDir](ProcessCanceller&) mutable {
        if (const GitResult<UndoRecord> undo = RecordHead(RewriteName(plan.kind), cwd)) {
            SaveUndo(gitDir, *undo);
        }
        GitResult<> result = ApplyRewrite(std::move(plan), message, WriteTodoEditor, cwd);
        return Applied{std::move(result), LoadOperation(gitDir)};
    },
        [this](Applied applied) {
        RefreshStatus();
        if (applied.operation.operation != Operation::None)
            ShowConflictWindow(params_.repo);
        else if (!applied.result)
            ReportError(this, L"Rewrite failed", applied.result.error());
        NotifyRepositoryChanged();
    });
    RefreshStatus();
}

void LogFrame::UndoLastRewrite() {
    if (params_.repo.workTree.empty() || workTask_.Running()) return;
    const std::optional<UndoRecord> undo = LoadUndo(params_.repo.gitDir);
    if (!undo) {
        ShowError(this, L"Undo last rewrite", L"There is no rewrite to undo.");
        return;
    }
    if (LoadOperation(params_.repo.gitDir).operation != Operation::None) {
        ShowError(this, L"Undo last rewrite",
                  L"Finish or abort the operation in progress first.");
        return;
    }
    const std::wstring branch = undo->branch.empty() ? std::wstring(L"HEAD")
                                                     : undo->branch;
    if (!AskYesNo(this, L"Undo last rewrite",
                  L"Undo the last " + undo->action + L"? " + branch + L" returns to " +
                      undo->before.substr(0, 10) +
                      L".\n\nUncommitted changes are kept unless they conflict.",
                  true)) {
        return;
    }
    RunWorkAction(
        L"Undo failed",
        [record = *undo, cwd = params_.repo.workTree, gitDir = params_.repo.gitDir] {
        GitResult<> result = UndoRewrite(record, cwd);
        if (result) ClearUndo(gitDir);
        return result;
    }, L"Undone");
}

MenuEntries LogFrame::RebaseEntries() {
    const bool selected = SelectedIndex() >= 0;
    const bool rewrite  = selected && !params_.repo.workTree.empty() &&
                         !workTask_.Running();
    MenuEntries entries{
        {L"Rebase &interactively from here...\tCtrl+R", [this] { RebaseFromHere(); },
         selected                                                                                        },
        kMenuSeparator,
        {L"Re&word...\tCtrl+Shift+R",                   [this] { Rewrite(RewriteKind::Reword); }, rewrite},
        {L"&Squash into previous...\tCtrl+Shift+S",
         [this] { Rewrite(RewriteKind::Squash); },                                                rewrite},
        {L"&Fix up with staged changes\tCtrl+Shift+F",
         [this] { Rewrite(RewriteKind::Fixup); },                                                 rewrite},
        {L"&Drop...\tCtrl+Shift+Del",                   [this] { Rewrite(RewriteKind::Drop); },   rewrite},
    };
    return entries;
}

void LogFrame::ReloadTop() {
    if (params_.repo.workTree.empty()) return;
    topRequested_ = std::chrono::steady_clock::now();
    topLoader_.Run(
        [repo = params_.repo, args = params_.logArgs](ProcessCanceller& cancel) {
        return LoadTopState(repo, args, cancel);
    }, [this](TopState top) { ApplyTop(std::move(top)); });
}

void LogFrame::ApplyTop(TopState top) {
    if (!top.status) return;
    const bool         first    = !topLoaded_;
    const bool         wasWork  = WorkSelected();
    const StashEntry*  stash    = SelectedStash();
    const std::wstring stashSha = stash ? stash->sha : std::wstring();
    const long         index    = SelectedIndex();
    const bool         selected = commits_->SelectedRow() >= 0;
    topLoaded_                  = true;

    if (!top_.Apply(std::move(top))) {
        for (size_t row = 0; row < TopCount(); ++row) {
            commits_->RefreshRow(static_cast<long>(row));
        }
    } else {
        commits_->ResetRows(RowCount());
        if (selected) {
            commits_->SelectOnly(RowAfterTopChange(first, wasWork, stashSha, index));
        }
    }
    if (std::wstring key = SelectionKey(); key != selectionKey_) {
        selectionKey_ = std::move(key);
        OnSelectionChanged();
    } else if (WorkSelected()) {
        ShowWorkTree();
    }
    ShowCommitMessage();
    UpdatePosition();
}

long LogFrame::RowAfterTopChange(bool first, bool wasWork, const std::wstring& stashSha,
                                 long index) const {
    if (wasWork || (first && index == 0 && top_.ShowsWork())) return 0;
    if (!stashSha.empty()) {
        const std::optional<size_t> row = top_.RowOfStash(stashSha);
        return row ? static_cast<long>(*row) : 0;
    }
    return index >= 0 ? CommitRow(static_cast<size_t>(index)) : 0;
}

std::vector<StatusEntry> LogFrame::SelectedEntries() const {
    std::vector<StatusEntry> entries;
    if (!WorkSelected() || !workShown_) return entries;
    for (size_t row : changes_->SelectedChangeRows()) {
        if (row < shownEntries_.size()) entries.push_back(shownEntries_[row]);
    }
    return entries;
}

void LogFrame::RunWorkAction(const wchar_t* failure, std::function<GitResult<>()> action,
                             std::wstring done, bool conflicts) {
    struct Outcome {
        GitResult<> result;
        bool        conflicted = false;
    };
    workTask_.Run(
        [action = std::move(action), conflicts,
         cwd    = params_.repo.workTree](ProcessCanceller& cancel) {
        Outcome outcome{action()};
        if (!outcome.result && conflicts) {
            const GitResult<WorkTreeStatus> status = LoadStatus(cwd, &cancel);
            outcome.conflicted = status && std::ranges::any_of(status->entries,
                                                               &StatusEntry::conflicted);
        }
        return outcome;
    },
        [this, failure, done = std::move(done)](Outcome outcome) {
        RefreshStatus();
        if (outcome.conflicted)
            ShowConflictWindow(params_.repo);
        else if (!outcome.result)
            ReportError(this, failure, outcome.result.error());
        else if (!done.empty())
            Announce(changes_, done);
        NotifyRepositoryChanged();
    });
    RefreshStatus();
}

void LogFrame::CommitChanges() {
    CommitWindowParams params{params_.repo, {}};
    if (FocusWithin(changes_)) {
        for (const StatusEntry& e : SelectedEntries()) params.checked.push_back(e.path);
    }
    ShowCommitWindow(params);
}

void LogFrame::StageSelected(bool stage) {
    std::vector<std::wstring> paths;
    for (const StatusEntry& e : SelectedEntries()) {
        if (stage ? e.HasUnstaged() : e.IsStaged()) {
            std::ranges::copy(EntryPaths(e), std::back_inserter(paths));
        }
    }
    if (paths.empty()) return;
    RunWorkAction(stage ? L"Stage failed" : L"Unstage failed",
                  [paths, stage, hasHead = top_.HasHead(), cwd = params_.repo.workTree] {
        return stage ? StagePaths(paths, cwd) : UnstagePaths(paths, hasHead, cwd);
    }, stage ? L"staged" : L"unstaged");
}

void LogFrame::ToggleStaged() {
    const std::vector<StatusEntry> entries = SelectedEntries();
    if (!entries.empty())
        StageSelected(std::ranges::any_of(entries, &StatusEntry::HasUnstaged));
}

void LogFrame::DiscardSelected() {
    std::vector<StatusEntry> entries = SelectedEntries();
    if (!AskDiscard(this, entries)) return;
    RunWorkAction(L"Discard failed",
                  [entries = std::move(entries), cwd = params_.repo.workTree] {
        return DiscardEntries(entries, cwd);
    });
}

void LogFrame::IgnoreSelected() {
    std::vector<std::wstring> paths;
    for (const StatusEntry& e : SelectedEntries()) {
        if (e.untracked) paths.push_back(e.path);
    }
    if (paths.empty()) return;
    RunWorkAction(L"Ignore failed", [paths, cwd = params_.repo.workTree] {
        return IgnorePaths(paths, cwd);
    });
}

void LogFrame::StashChanges(bool selected) {
    std::vector<std::wstring> paths;
    if (selected) {
        for (const StatusEntry& e : SelectedEntries()) {
            std::ranges::copy(EntryPaths(e), std::back_inserter(paths));
        }
        if (paths.empty()) return;
    }
    std::optional<StashRequest> request = AskStash(this, std::move(paths));
    if (!request) return;
    RunWorkAction(L"Stash failed",
                  [request = std::move(*request), cwd = params_.repo.workTree] {
        return PushStash(request, cwd);
    });
}

void LogFrame::ApplySelectedStash(bool pop) {
    const StashEntry* s = SelectedStash();
    if (!s) return;
    RunWorkAction(pop ? L"Pop stash failed" : L"Apply stash failed",
                  [name = s->name, pop, cwd = params_.repo.workTree] {
        return ApplyStash(name, pop, cwd);
    }, {}, true);
}

void LogFrame::DropSelectedStash() {
    const StashEntry* s = SelectedStash();
    if (!s ||
        !AskYesNo(this, L"Drop stash",
                  L"Drop " + s->name + L": " + s->subject + L"?\n\nIts changes are lost.",
                  true)) {
        return;
    }
    RunWorkAction(L"Drop stash failed", [name = s->name, cwd = params_.repo.workTree] {
        return DropStash(name, cwd);
    });
}

MenuEntries LogFrame::FileEntries() {
    const std::vector<StatusEntry> entries = SelectedEntries();
    const bool                     idle    = !workTask_.Running();
    const bool                     any     = idle && !entries.empty();
    const bool unstaged = idle && std::ranges::any_of(entries, &StatusEntry::HasUnstaged);
    const bool staged   = idle && std::ranges::any_of(entries, &StatusEntry::IsStaged);
    const bool untracked = idle && std::ranges::any_of(entries, &StatusEntry::untracked);
    return ScopedTo(
        changes_, {
                      {L"&Stage\tCtrl+S",           [this] { StageSelected(true); },  unstaged },
                      {L"&Unstage\tCtrl+U",         [this] { StageSelected(false); }, staged   },
                      {L"&Toggle staged\tSpace",    [this] { ToggleStaged(); },       any      },
                      {L"&Discard changes...\tDel", [this] { DiscardSelected(); },    any      },
                      {L"&Ignore",                  [this] { IgnoreSelected(); },     untracked},
                      {L"Stash selected &files...", [this] { StashChanges(true); },   any      },
    });
}

MenuEntries LogFrame::TopEntries() {
    const bool  idle    = !workTask_.Running();
    const bool  changes = idle && top_.HasChanges();
    const bool  stash   = idle && SelectedStash() != nullptr;
    const bool  pending = top_.NeedsResolving();
    MenuEntries entries{
        {L"Stash a&ll changes...", [this] { StashChanges(false); },              changes},
        {L"Appl&y stash",          [this] { ApplySelectedStash(false); },        stash  },
        {L"&Pop stash",            [this] { ApplySelectedStash(true); },         stash  },
        {L"Dr&op stash...\tDel",   [this] { DropSelectedStash(); },              stash  },
        {L"&Resolve conflicts...", [this] { ShowConflictWindow(params_.repo); }, pending},
    };
    entries[3].scope = commits_;
    return entries;
}

void LogFrame::ShowWorkTree() {
    ShowCommitMessage();
    if (workShown_ && shownEntries_ == top_.Work().entries) return;
    std::vector<std::wstring> keep;
    if (workShown_) {
        for (size_t row : changes_->SelectedChangeRows()) {
            if (row < shownEntries_.size()) keep.push_back(shownEntries_[row].path);
        }
    }
    shownEntries_ = top_.Work().entries;
    workShown_    = true;
    std::vector<FileChange> changes;
    for (const StatusEntry& e : shownEntries_) changes.push_back(ToFileChange(e));
    changes_->SetChanges(std::move(changes));
    std::ranges::sort(keep);
    std::vector<long> rows;
    for (size_t row = 0; row < shownEntries_.size(); ++row) {
        if (std::ranges::binary_search(keep, shownEntries_[row].path)) {
            rows.push_back(static_cast<long>(row));
        }
    }
    changes_->SelectRows(rows);
}

}
