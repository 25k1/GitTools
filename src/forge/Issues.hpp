#pragma once

#include "forge/PullRequests.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

struct Issue {
    std::int64_t              number = 0;
    std::wstring              title;
    std::wstring              author;
    std::wstring              body;
    std::wstring              url;
    bool                      open   = true;
    bool                      isPull = false;
    std::wstring              status;
    std::vector<std::wstring> labels;
    std::vector<std::wstring> assignees;
    std::wstring              milestone;
    std::int64_t              milestoneId = 0;
    std::int64_t              created     = 0;
    std::int64_t              updated     = 0;
    std::int64_t              comments    = -1;
};

struct IssueLabel {
    std::int64_t id = 0;
    std::wstring name;
};

struct IssueMilestone {
    std::int64_t id = 0;
    std::wstring title;
};

struct IssueFields {
    std::vector<IssueLabel>     labels;
    std::vector<IssueMilestone> milestones;
    std::vector<std::wstring>   assignees;
};

struct IssueEdit {
    std::vector<std::wstring> labels;
    std::vector<std::wstring> assignees;
    std::int64_t              milestone = 0;
};

struct NewIssue {
    std::wstring title;
    std::wstring body;
    IssueEdit    fields;
};

struct IssueRef {
    std::int64_t number = 0;
    std::wstring ownerRepo;
    std::wstring url;
};

[[nodiscard]] Issue ParseIssue(const Json& json, ForgeKind kind);

[[nodiscard]] std::vector<IssueLabel> ParseLabels(const Json& json);

[[nodiscard]] std::vector<IssueMilestone> ParseMilestones(const Json& json,
                                                          ForgeKind   kind);

[[nodiscard]] std::vector<std::wstring> ParseAssignees(const Json& json);

[[nodiscard]] std::vector<PullEvent> IssueConversation(const Issue&           issue,
                                                       std::vector<PullEvent> comments);

[[nodiscard]] Json NewIssueBody(const NewIssue& issue, const IssueFields& fields,
                                ForgeKind kind);

[[nodiscard]] Json IssueEditBody(const IssueEdit& edit, ForgeKind kind);

[[nodiscard]] Json IssueLabelsBody(const std::vector<std::wstring>& labels,
                                   const IssueFields& fields, ForgeKind kind);

[[nodiscard]] std::wstring IssueBranchName(const Issue& issue);

[[nodiscard]] std::optional<IssueRef> IssueRefAt(std::wstring_view text, size_t caret);

[[nodiscard]] bool IsLocalIssueRef(const IssueRef& ref, const RemoteRepo& repo);

[[nodiscard]] std::wstring IssueRefUrl(const IssueRef& ref, const RemoteRepo& repo);

[[nodiscard]] GitResult<std::vector<Issue>> ListIssues(const ForgeClient& client,
                                                       PullFilter         filter,
                                                       ProcessCanceller*  cancel,
                                                       bool withPulls = false);

[[nodiscard]] GitResult<Issue> LoadIssue(const ForgeClient& client, std::int64_t number,
                                         ProcessCanceller* cancel);

[[nodiscard]] GitResult<std::vector<PullEvent>> LoadIssueConversation(
    const ForgeClient& client, const Issue& issue, ProcessCanceller* cancel);

[[nodiscard]] GitResult<IssueFields> LoadIssueFields(const ForgeClient& client,
                                                     ProcessCanceller*  cancel);

[[nodiscard]] GitResult<Issue> CreateIssue(const ForgeClient& client,
                                           const NewIssue&    issue,
                                           const IssueFields& fields,
                                           ProcessCanceller*  cancel);

[[nodiscard]] GitResult<> SetIssueOpen(const ForgeClient& client, std::int64_t number,
                                       bool open, ProcessCanceller* cancel);

[[nodiscard]] GitResult<> UpdateIssue(const ForgeClient& client, std::int64_t number,
                                      const IssueEdit& edit, const IssueFields& fields,
                                      ProcessCanceller* cancel);

[[nodiscard]] GitResult<std::wstring> CreateIssueBranch(const ForgeTarget*  target,
                                                        const std::wstring& name,
                                                        const std::wstring& cwd,
                                                        ProcessCanceller*   cancel);

}
