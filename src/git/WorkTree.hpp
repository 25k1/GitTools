#pragma once

#include "git/Git.hpp"
#include "git/Types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

struct StatusEntry {
    std::wstring path;
    std::wstring oldPath;
    wchar_t      staged     = L'.';
    wchar_t      unstaged   = L'.';
    bool         untracked  = false;
    bool         conflicted = false;
    LineCount    insertions;
    LineCount    deletions;

    [[nodiscard]] bool IsStaged() const {
        return !untracked && !conflicted && staged != L'.';
    }
    [[nodiscard]] bool HasUnstaged() const {
        return untracked || conflicted || unstaged != L'.';
    }
    [[nodiscard]] bool IsNew() const { return untracked || staged == L'A'; }

    bool operator==(const StatusEntry&) const = default;
};

struct WorkTreeStatus {
    std::wstring             branch;
    std::wstring             headSha;
    std::wstring             upstream;
    std::optional<int>       ahead;
    std::optional<int>       behind;
    std::vector<StatusEntry> entries;
};

[[nodiscard]] WorkTreeStatus ParseStatus(std::string_view output);
void ApplyNumstat(std::vector<StatusEntry>& entries, std::string_view output);
[[nodiscard]] std::wstring DescribeState(const StatusEntry& entry);
[[nodiscard]] FileChange   ToFileChange(const StatusEntry& entry);

[[nodiscard]] GitResult<WorkTreeStatus> LoadStatus(const std::wstring& cwd,
                                                   ProcessCanceller*   cancel = nullptr);

[[nodiscard]] bool RevisionsIncludeHead(std::wstring_view revParseOutput);
[[nodiscard]] bool LogShowsWorkTree(const std::vector<std::wstring>& logArgs,
                                    const std::wstring&              cwd,
                                    ProcessCanceller*                cancel = nullptr);

enum class Operation { None, Merge, Rebase, CherryPick, Revert };

struct OperationState {
    Operation    operation = Operation::None;
    int          step      = 0;
    int          total     = 0;
    std::wstring current;
    bool         interactive = false;

    bool operator==(const OperationState&) const = default;
};

[[nodiscard]] OperationState LoadOperation(const std::wstring& gitDir);
[[nodiscard]] std::wstring   DescribeOperation(const OperationState& state);
[[nodiscard]] std::wstring   OperationCommand(Operation operation);

[[nodiscard]] GitResult<> ContinueOperation(Operation operation, const std::wstring& cwd);
[[nodiscard]] GitResult<> SkipOperation(Operation operation, const std::wstring& cwd);
[[nodiscard]] GitResult<> AbortOperation(Operation operation, const std::wstring& cwd);

[[nodiscard]] std::vector<std::wstring> EntryPaths(const StatusEntry& entry);

[[nodiscard]] GitResult<> StagePaths(const std::vector<std::wstring>& paths,
                                     const std::wstring&              cwd);
[[nodiscard]] GitResult<> UnstagePaths(const std::vector<std::wstring>& paths,
                                       bool hasHead, const std::wstring& cwd);
[[nodiscard]] GitResult<> RestorePaths(const std::vector<std::wstring>& paths,
                                       const std::wstring&              cwd);
[[nodiscard]] GitResult<> UntrackPaths(const std::vector<std::wstring>& paths,
                                       const std::wstring&              cwd);

[[nodiscard]] std::wstring IgnorePattern(std::wstring_view path);
[[nodiscard]] GitResult<>  IgnorePaths(const std::vector<std::wstring>& paths,
                                       const std::wstring&              workTree);

[[nodiscard]] GitResult<std::wstring> LoadWorkTreeDiff(
    const std::vector<StatusEntry>& entries, bool hasHead, const std::wstring& cwd,
    ProcessCanceller* cancel = nullptr);

[[nodiscard]] GitResult<std::wstring> LoadConflictDiff(
    const std::vector<std::wstring>& paths, const std::wstring& cwd,
    ProcessCanceller* cancel = nullptr);

struct StashEntry {
    std::wstring sha;
    std::wstring name;
    std::wstring subject;
    std::wstring date;

    bool operator==(const StashEntry&) const = default;
};

[[nodiscard]] std::vector<StashEntry>            ParseStashList(std::string_view output);
[[nodiscard]] GitResult<std::vector<StashEntry>> LoadStashes(
    const std::wstring& cwd, ProcessCanceller* cancel = nullptr);

struct StashRequest {
    std::wstring              message;
    std::vector<std::wstring> paths;
    bool                      includeUntracked = false;
    bool                      keepIndex        = false;
};

[[nodiscard]] GitResult<> PushStash(const StashRequest& request, const std::wstring& cwd);
[[nodiscard]] GitResult<> ApplyStash(const std::wstring& name, bool pop,
                                     const std::wstring& cwd);
[[nodiscard]] GitResult<> DropStash(const std::wstring& name, const std::wstring& cwd);

struct CommitRequest {
    std::wstring              message;
    std::vector<std::wstring> paths;
    std::vector<std::wstring> untracked;
    bool                      amend   = false;
    bool                      signoff = false;
    bool                      merging = false;
};

[[nodiscard]] GitResult<>  CommitFiles(const CommitRequest& request,
                                       const std::wstring&  cwd);
[[nodiscard]] std::wstring LastCommitMessage(const std::wstring& cwd);

struct PushPlan {
    std::wstring              branch;
    bool                      hasUpstream = false;
    std::wstring              remote;
    std::vector<std::wstring> remotes;
};

[[nodiscard]] GitResult<PushPlan> LoadPushPlan(const std::wstring& cwd);
[[nodiscard]] GitResult<>         Push(const PushPlan& plan, const std::wstring& remote,
                                       const std::wstring& cwd);

}
