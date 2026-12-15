#pragma once

#include "git/Git.hpp"
#include "git/WorkTree.hpp"

#include <optional>
#include <string>
#include <vector>

namespace git_tools {

struct TopState {
    bool                      shows  = false;
    GitResult<WorkTreeStatus> status = WorkTreeStatus{};
    OperationState            operation;
    std::vector<StashEntry>   stashes;
};

[[nodiscard]] TopState LoadTopState(const RepoContext&               repo,
                                    const std::vector<std::wstring>& logArgs,
                                    ProcessCanceller&                cancel);

class TopRows {
public:
    [[nodiscard]] size_t Count() const { return (showWork_ ? 1 : 0) + stashes_.size(); }
    [[nodiscard]] bool   ShowsWork() const { return showWork_; }
    [[nodiscard]] bool   IsWork(size_t row) const { return showWork_ && row == 0; }
    [[nodiscard]] bool   HasHead() const { return !work_.headSha.empty(); }
    [[nodiscard]] bool HasChanges() const { return showWork_ && !work_.entries.empty(); }
    [[nodiscard]] bool NeedsResolving() const;

    [[nodiscard]] const WorkTreeStatus& Work() const { return work_; }
    [[nodiscard]] const StashEntry*     StashAt(size_t row) const;
    [[nodiscard]] std::optional<size_t> RowOfStash(const std::wstring& sha) const;
    [[nodiscard]] std::wstring          Cell(size_t row, long column) const;
    [[nodiscard]] std::wstring          Summary() const;

    bool Apply(TopState top);

private:
    bool                    showWork_ = false;
    WorkTreeStatus          work_;
    OperationState          operation_;
    std::vector<StashEntry> stashes_;
};

}
