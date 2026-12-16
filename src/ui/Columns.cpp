#include "ui/Columns.hpp"

#include "git/Config.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <string>

namespace git_tools {

namespace {

constexpr wchar_t kHiddenPrefix = L'-';

#if GITTOOLS_FORGE
constexpr bool kForgeColumns = true;
#else
constexpr bool kForgeColumns = false;
#endif

constexpr ColumnDef kCommitDefs[] = {
    {kCommitSubject, L"subject", L"Subject", 520},
    {kCommitAuthor, L"author", L"Author", 160},
    {kCommitDate, L"date", L"Date", 140},
    {kCommitInsertions, L"insertions", L"Insertions", 80, true},
    {kCommitDeletions, L"deletions", L"Deletions", 80, true},
    {kCommitChecks, L"checks", L"Checks", 80, false, true, true},
};

constexpr ColumnDef kChangeDefs[] = {
    {kChangeName, L"name", L"Name", 540},
    {kChangeState, L"state", L"State", 60},
    {kChangeInsertions, L"insertions", L"Insertions", 80, true},
    {kChangeDeletions, L"deletions", L"Deletions", 80, true},
};

constexpr ColumnDef kBranchDefs[] = {
    {kBranchName, L"name", L"Name", 360},
    {kBranchState, L"state", L"State", 50},
    {kBranchType, L"type", L"Type", 110},
    {kBranchUpstream, L"upstream", L"Upstream", 200},
    {kBranchTracking, L"tracking", L"Ahead/behind", 140},
    {kBranchChecks, L"checks", L"Checks", 80, false, false, true},
    {kBranchSubject, L"subject", L"Subject", 400},
};

constexpr ColumnDef kTodoDefs[] = {
    {kTodoAction,  L"action",  L"Action",  90 },
    {kTodoSubject, L"subject", L"Subject", 480},
    {kTodoHash,    L"hash",    L"Hash",    90 },
};

constexpr ColumnDef kPullDefs[] = {
    {kPullState, L"state", L"State", 70},
    {kPullChecks, L"checks", L"Checks", 80, false, false, true},
    {kPullNumber, L"number", L"Number", 70, true},
    {kPullTitle, L"title", L"Title", 460},
    {kPullAuthor, L"author", L"Author", 140},
    {kPullBranch, L"branch", L"Branch", 220},
    {kPullUpdated, L"updated", L"Updated", 130},
    {kPullComments, L"comments", L"Comments", 80, true},
};

constexpr ColumnDef kCheckDefs[] = {
    {kCheckState, L"state", L"State", 80},
    {kCheckName, L"name", L"Name", 320},
    {kCheckSummary, L"summary", L"Summary", 360},
    {kCheckDuration, L"duration", L"Duration", 90, true},
    {kCheckStarted, L"started", L"Started", 130},
};

constexpr ColumnDef kIssueDefs[] = {
    {kIssueState, L"state", L"State", 70},
    {kIssueNumber, L"number", L"Number", 70, true},
    {kIssueTitle, L"title", L"Title", 420},
    {kIssueAuthor, L"author", L"Author", 130},
    {kIssueLabels, L"labels", L"Labels", 160},
    {kIssueAssignees, L"assignees", L"Assignees", 140},
    {kIssueMilestone, L"milestone", L"Milestone", 110},
    {kIssueUpdated, L"updated", L"Updated", 130},
    {kIssueComments, L"comments", L"Comments", 80, true},
};

bool Available(const ColumnDef& def) {
    return kForgeColumns || !def.forge;
}

template <size_t N>
constexpr bool Indexed(const ColumnDef (&defs)[N], size_t count) {
    for (size_t i = 0; i < N; ++i) {
        if (defs[i].id != i) return false;
    }
    return N == count;
}

static_assert(Indexed(kCommitDefs, kCommitColumnCount));
static_assert(Indexed(kChangeDefs, kChangeColumnCount));
static_assert(Indexed(kBranchDefs, kBranchColumnCount));
static_assert(Indexed(kTodoDefs, kTodoColumnCount));
static_assert(Indexed(kPullDefs, kPullColumnCount));
static_assert(Indexed(kCheckDefs, kCheckColumnCount));
static_assert(Indexed(kIssueDefs, kIssueColumnCount));

}

const ColumnSet kCommitColumns{L"Commits", L"commitcolumns", kCommitDefs};
const ColumnSet kChangeColumns{L"Changes", L"changecolumns", kChangeDefs};
const ColumnSet kBranchColumns{L"Branches", L"branchcolumns", kBranchDefs};
const ColumnSet kTodoColumns{L"Rebase", L"todocolumns", kTodoDefs};
const ColumnSet kPullColumns{L"Pull requests", L"pullcolumns", kPullDefs};
const ColumnSet kCheckColumns{L"Checks", L"checkcolumns", kCheckDefs};
const ColumnSet kIssueColumns{L"Issues", L"issuecolumns", kIssueDefs};

std::span<const ColumnSet* const> ColumnSets() {
    static const ColumnSet* const sets[] = {
        &kCommitColumns, &kChangeColumns, &kBranchColumns, &kTodoColumns,
#if GITTOOLS_FORGE
        &kPullColumns,   &kIssueColumns,  &kCheckColumns,
#endif
    };
    return sets;
}

ColumnLayout LoadColumnLayout(const ColumnSet& set) {
    const size_t      count = set.columns.size();
    std::vector<bool> seen(count, false);
    ColumnLayout      layout;
    for (const std::wstring& raw : Split(ConfigGet(set.configKey), L',')) {
        std::wstring token  = Trim(raw);
        const bool   hidden = !token.empty() && token.front() == kHiddenPrefix;
        if (hidden) token.erase(0, 1);
        for (size_t id = 0; id < count; ++id) {
            if (seen[id] || token != set.columns[id].key) continue;
            if (!Available(set.columns[id])) break;
            seen[id] = true;
            layout.push_back({id, !hidden});
            break;
        }
    }
    for (size_t id = 0; id < count; ++id) {
        if (!seen[id] && Available(set.columns[id]))
            layout.push_back({id, !set.columns[id].hidden});
    }
    if (!layout.empty() && !AnyColumnShown(layout)) layout.front().shown = true;
    return layout;
}

std::vector<size_t> VisibleColumns(const ColumnSet& set) {
    std::vector<size_t> ids;
    for (const ColumnState& c : LoadColumnLayout(set)) {
        if (c.shown) ids.push_back(c.id);
    }
    return ids;
}

void SaveColumnLayout(const ColumnSet& set, const ColumnLayout& layout) {
    std::vector<std::wstring> tokens;
    for (const ColumnState& c : layout) {
        std::wstring token = c.shown ? std::wstring() : std::wstring(1, kHiddenPrefix);
        tokens.push_back(token + set.columns[c.id].key);
    }
    ConfigSet(set.configKey, Join(tokens, L","));
}

bool AnyColumnShown(const ColumnLayout& layout) {
    return std::ranges::any_of(layout, &ColumnState::shown);
}

std::vector<ColumnLayout> LoadColumnLayouts() {
    std::vector<ColumnLayout> layouts;
    for (const ColumnSet* set : ColumnSets()) layouts.push_back(LoadColumnLayout(*set));
    return layouts;
}

bool SaveColumnLayouts(const std::vector<ColumnLayout>& layouts) {
    const std::span<const ColumnSet* const> sets    = ColumnSets();
    bool                                    changed = false;
    for (size_t i = 0; i < sets.size() && i < layouts.size(); ++i) {
        if (layouts[i] == LoadColumnLayout(*sets[i])) continue;
        SaveColumnLayout(*sets[i], layouts[i]);
        changed = true;
    }
    return changed;
}

}
