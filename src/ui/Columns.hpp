#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace git_tools {

struct ColumnDef {
    size_t         id;
    const wchar_t* key;
    const wchar_t* name;
    int            width;
    bool           right  = false;
    bool           hidden = false;
    bool           forge  = false;
};

struct ColumnSet {
    const wchar_t*             title;
    const wchar_t*             configKey;
    std::span<const ColumnDef> columns;
};

struct ColumnState {
    size_t id    = 0;
    bool   shown = true;

    bool operator==(const ColumnState&) const = default;
};

using ColumnLayout = std::vector<ColumnState>;

enum CommitColumn {
    kCommitSubject,
    kCommitAuthor,
    kCommitDate,
    kCommitInsertions,
    kCommitDeletions,
    kCommitChecks,
    kCommitColumnCount,
};

enum ChangeColumn {
    kChangeName,
    kChangeState,
    kChangeInsertions,
    kChangeDeletions,
    kChangeColumnCount,
};

enum BranchColumn {
    kBranchName,
    kBranchState,
    kBranchType,
    kBranchUpstream,
    kBranchTracking,
    kBranchChecks,
    kBranchSubject,
    kBranchColumnCount,
};

enum TodoColumn {
    kTodoAction,
    kTodoSubject,
    kTodoHash,
    kTodoColumnCount,
};

enum PullColumn {
    kPullState,
    kPullChecks,
    kPullNumber,
    kPullTitle,
    kPullAuthor,
    kPullBranch,
    kPullUpdated,
    kPullComments,
    kPullColumnCount,
};

enum IssueColumn {
    kIssueState,
    kIssueNumber,
    kIssueTitle,
    kIssueAuthor,
    kIssueLabels,
    kIssueAssignees,
    kIssueMilestone,
    kIssueUpdated,
    kIssueComments,
    kIssueColumnCount,
};

enum CheckColumn {
    kCheckState,
    kCheckName,
    kCheckSummary,
    kCheckDuration,
    kCheckStarted,
    kCheckColumnCount,
};

extern const ColumnSet kCommitColumns;
extern const ColumnSet kChangeColumns;
extern const ColumnSet kBranchColumns;
extern const ColumnSet kTodoColumns;
extern const ColumnSet kPullColumns;
extern const ColumnSet kCheckColumns;
extern const ColumnSet kIssueColumns;

std::span<const ColumnSet* const> ColumnSets();

ColumnLayout LoadColumnLayout(const ColumnSet& set);

std::vector<size_t> VisibleColumns(const ColumnSet& set);

void SaveColumnLayout(const ColumnSet& set, const ColumnLayout& layout);

bool AnyColumnShown(const ColumnLayout& layout);

std::vector<ColumnLayout> LoadColumnLayouts();

bool SaveColumnLayouts(const std::vector<ColumnLayout>& layouts);

}
