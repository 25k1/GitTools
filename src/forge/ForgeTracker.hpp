#pragma once

#include "forge/Tracker.hpp"

#include <utility>

namespace git_tools {

class ForgeTracker : public IssueTracker {
public:
    explicit ForgeTracker(ForgeClient client) : client_(std::move(client)) {}

    [[nodiscard]] const ForgeClient& Client() const { return client_; }

    [[nodiscard]] TrackerKind  Kind() const override { return TrackerKind::Forge; }
    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] bool HasCredential() const override { return client_.HasCredential(); }
    [[nodiscard]] std::wstring IssueUrl(std::int64_t number) const override;
    [[nodiscard]] bool         IsLocal(const IssueRef& ref) const override;
    [[nodiscard]] std::wstring RefUrl(const IssueRef& ref) const override;

    [[nodiscard]] GitResult<std::vector<Issue>> ListIssues(
        PullFilter filter, ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<std::vector<Issue>> ListReferences(
        ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<Issue>                  LoadIssue(std::int64_t      number,
                                                              ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<std::vector<PullEvent>> LoadConversation(
        const Issue& issue, ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<std::vector<IssueField>> LoadFields(
        const Issue* issue, ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<Issue> CreateIssue(const std::wstring&            title,
                                               const std::wstring&            body,
                                               const std::vector<IssueField>& fields,
                                               ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<>      UpdateIssue(std::int64_t                   number,
                                               const std::vector<IssueField>& fields,
                                               ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<>      Comment(std::int64_t number, const std::wstring& text,
                                           ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<>      SetOpen(std::int64_t number, bool open,
                                           ProcessCanceller* cancel) const override;

private:
    ForgeClient client_;
};

[[nodiscard]] std::vector<IssueField> ForgeIssueFields(const IssueFields& fields,
                                                       const Issue*       issue);

[[nodiscard]] IssueEdit ForgeIssueEdit(const std::vector<IssueField>& fields,
                                       IssueFields*                   lookup = nullptr);

}
