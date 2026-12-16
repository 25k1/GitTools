#include "ui/LogTopRows.hpp"

#include "util/Text.hpp"

#include "ui/Columns.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace git_tools {

namespace {

std::wstring Counted(size_t count, const wchar_t* one, const wchar_t* many) {
    return std::to_wstring(count) + L" " + (count == 1 ? one : many);
}

std::wstring ChangedFiles(const std::vector<StatusEntry>& entries) {
    if (entries.empty()) return L"no changes";
    std::wstring text      = Counted(entries.size(), L"changed file", L"changed files");
    const auto   conflicts = static_cast<size_t>(
        std::ranges::count_if(entries, &StatusEntry::conflicted));
    if (conflicts > 0) text += L", " + std::to_wstring(conflicts) + L" conflicted";
    return text;
}

std::wstring LineSum(const std::vector<StatusEntry>& entries,
                     LineCount StatusEntry::*field) {
    long long total = 0;
    for (const StatusEntry& e : entries) total += (e.*field).value;
    return std::to_wstring(std::min<long long>(total, std::numeric_limits<int>::max()));
}

}

TopState LoadTopState(const RepoContext& repo, const std::vector<std::wstring>& logArgs,
                      ProcessCanceller& cancel) {
    TopState top;
    if (repo.workTree.empty() || !LogShowsWorkTree(logArgs, repo.cwd, &cancel))
        return top;
    top.shows     = true;
    top.status    = LoadStatus(repo.workTree, &cancel);
    top.operation = LoadOperation(repo.gitDir);
    if (GitResult<std::vector<StashEntry>> stashes = LoadStashes(repo.workTree,
                                                                 &cancel)) {
        top.stashes = std::move(*stashes);
    }
    return top;
}

bool TopRows::NeedsResolving() const {
    return showWork_ && (operation_.operation != Operation::None ||
                         std::ranges::any_of(work_.entries, &StatusEntry::conflicted));
}

const StashEntry* TopRows::StashAt(size_t row) const {
    if (IsWork(row)) return nullptr;
    const size_t index = row - (showWork_ ? 1 : 0);
    return index < stashes_.size() ? &stashes_[index] : nullptr;
}

std::optional<size_t> TopRows::RowOfStash(const std::wstring& sha) const {
    const auto found = std::ranges::find(stashes_, sha, &StashEntry::sha);
    if (found == stashes_.end()) return std::nullopt;
    return static_cast<size_t>(found - stashes_.begin()) + (showWork_ ? 1 : 0);
}

std::wstring TopRows::Cell(size_t row, long column) const {
    const StashEntry* stash = StashAt(row);
    if (!IsWork(row) && !stash) return {};
    switch (static_cast<CommitColumn>(column)) {
        case kCommitSubject:
            if (stash) return stash->name + L": " + stash->subject;
            if (operation_.operation == Operation::None) {
                return L"Working tree: " + ChangedFiles(work_.entries);
            }
            return L"Working tree: " + ChangedFiles(work_.entries) + L". " +
                   DescribeOperation(operation_);
        case kCommitAuthor: return {};
        case kCommitDate:   return stash ? stash->date : std::wstring();
        case kCommitInsertions:
            return stash ? std::wstring()
                         : LineSum(work_.entries, &StatusEntry::insertions);
        case kCommitDeletions:
            return stash ? std::wstring()
                         : LineSum(work_.entries, &StatusEntry::deletions);
        case kCommitChecks:
        case kCommitColumnCount: break;
    }
    return {};
}

std::wstring TopRows::Summary() const {
    std::vector<std::wstring> lines{L"Working tree"};
    if (work_.branch.empty()) {
        lines.push_back(L"HEAD is detached");
    } else {
        std::wstring branch = L"Branch " + work_.branch;
        if (!work_.upstream.empty()) branch += L", tracking " + work_.upstream;
        if (work_.ahead.value_or(0) > 0) {
            branch += L", " + std::to_wstring(*work_.ahead) + L" ahead";
        }
        if (work_.behind.value_or(0) > 0) {
            branch += L", " + std::to_wstring(*work_.behind) + L" behind";
        }
        lines.push_back(std::move(branch));
    }
    if (work_.entries.empty()) {
        lines.push_back(L"No changes");
    } else {
        const auto count = [&](auto pred) {
            return std::to_wstring(std::ranges::count_if(work_.entries, pred));
        };
        lines.push_back(ChangedFiles(work_.entries) + L": " +
                        count(&StatusEntry::IsStaged) + L" staged, " +
                        count(&StatusEntry::HasUnstaged) + L" not staged, " +
                        count(&StatusEntry::untracked) + L" untracked");
    }
    if (operation_.operation != Operation::None) {
        lines.push_back(DescribeOperation(operation_));
    }
    return Join(lines, L"\n");
}

bool TopRows::Apply(TopState top) {
    const size_t oldCount = Count();
    const bool   oldWork  = showWork_;
    showWork_             = top.shows && top.status &&
                (!top.status->entries.empty() ||
                 top.operation.operation != Operation::None);
    work_      = top.status ? std::move(*top.status) : WorkTreeStatus{};
    operation_ = top.operation;
    stashes_   = std::move(top.stashes);
    return Count() != oldCount || showWork_ != oldWork;
}

}
