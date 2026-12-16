#pragma once

#include "forge/Auth.hpp"
#include "forge/Json.hpp"
#include "forge/Tracker.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

inline constexpr wchar_t kRedmineUrlKey[]     = L"gittools.redmine.url";
inline constexpr wchar_t kRedmineProjectKey[] = L"gittools.redmine.project";
inline constexpr wchar_t kIssueSourceKey[]    = L"gittools.issues";

struct RedmineLink {
    std::wstring url;
    std::wstring project;
};

[[nodiscard]] std::wstring NormalizeRedmineUrl(std::wstring_view text);

[[nodiscard]] RemoteRepo RedmineRepo(const std::wstring& url);

[[nodiscard]] std::optional<RedmineLink> LoadRedmineLink(const std::wstring& cwd);

[[nodiscard]] std::wstring IssueSource(const std::wstring& cwd);

[[nodiscard]] GitResult<> SaveRedmineLink(const RedmineLink&  link,
                                          const std::wstring& cwd);

[[nodiscard]] GitResult<> SetIssueSource(const std::wstring& source,
                                         const std::wstring& cwd);

[[nodiscard]] HttpHeaders RedmineAuthHeaders(const ForgeCredential& credential);

[[nodiscard]] std::optional<ForgeCredential> FindRedmineCredential(
    const std::wstring& url, const std::wstring& cwd);

[[nodiscard]] std::wstring RedmineErrorMessage(const HttpResponse& response,
                                               std::wstring_view   host);

class RedmineClient {
public:
    RedmineClient(std::wstring url, std::optional<ForgeCredential> credential,
                  std::wstring proxy);

    [[nodiscard]] static RedmineClient For(const std::wstring& url,
                                           const std::wstring& cwd);

    [[nodiscard]] const std::wstring& Url() const { return url_; }
    [[nodiscard]] std::wstring        Host() const;
    [[nodiscard]] bool          HasCredential() const { return credential_.has_value(); }
    [[nodiscard]] RedmineClient WithCredential(ForgeCredential credential) const {
        return RedmineClient(url_, std::move(credential), proxy_);
    }

    [[nodiscard]] HttpRequest Request(std::wstring method, std::wstring_view path,
                                      std::string body = {}) const;

    [[nodiscard]] GitResult<HttpResponse> Send(const HttpRequest& request,
                                               ProcessCanceller*  cancel) const;

    [[nodiscard]] GitResult<Json> GetJson(std::wstring_view path,
                                          ProcessCanceller* cancel) const;

    [[nodiscard]] GitResult<Json> SendJson(std::wstring method, std::wstring_view path,
                                           const Json&       body,
                                           ProcessCanceller* cancel) const;

    [[nodiscard]] GitResult<std::vector<Json>> GetList(std::wstring_view path,
                                                       std::string_view  key,
                                                       ProcessCanceller* cancel,
                                                       size_t maxItems = 500) const;

private:
    std::wstring                   url_;
    std::optional<ForgeCredential> credential_;
    std::wstring                   proxy_;
};

struct RedmineUser {
    std::wstring login;
    std::wstring key;
};

[[nodiscard]] GitResult<RedmineUser> VerifyRedmineCredential(const RedmineClient& client,
                                                             ProcessCanceller*    cancel);

struct RedmineProject {
    std::int64_t id = 0;
    std::wstring identifier;
    std::wstring name;
    std::wstring parent;
};

[[nodiscard]] std::vector<RedmineProject> ParseRedmineProjects(
    const std::vector<Json>& items);

[[nodiscard]] GitResult<std::vector<RedmineProject>> ListRedmineProjects(
    const RedmineClient& client, ProcessCanceller* cancel);

struct RedmineNames {
    std::map<std::string, std::map<std::int64_t, std::wstring>, std::less<>> byField;
    std::map<std::int64_t, std::wstring>                                     customFields;
};

[[nodiscard]] Issue ParseRedmineIssue(const Json& json, const std::wstring& url);

[[nodiscard]] std::wstring DescribeJournalDetail(const Json&         detail,
                                                 const RedmineNames& names);

[[nodiscard]] std::vector<PullEvent> ParseJournals(const Json&         journals,
                                                   const RedmineNames& names);

[[nodiscard]] Json RedmineFieldsBody(const std::vector<IssueField>& fields);

[[nodiscard]] Json RedmineTimeBody(std::int64_t issue, const TimeEntry& entry);

[[nodiscard]] std::optional<std::int64_t> PickStatus(const std::vector<Json>& statuses,
                                                     bool closed, std::int64_t preferred);

struct RedmineCache;

class RedmineTracker : public IssueTracker {
public:
    RedmineTracker(RedmineClient client, std::wstring project);

    [[nodiscard]] const RedmineClient& Client() const { return client_; }
    [[nodiscard]] const std::wstring&  Project() const { return project_; }

    [[nodiscard]] TrackerKind  Kind() const override { return TrackerKind::Redmine; }
    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] bool HasCredential() const override { return client_.HasCredential(); }
    [[nodiscard]] std::wstring IssueUrl(std::int64_t number) const override;
    [[nodiscard]] bool         IsLocal(const IssueRef& ref) const override;
    [[nodiscard]] std::wstring RefUrl(const IssueRef& ref) const override;

    [[nodiscard]] GitResult<std::vector<Issue>> ListIssues(
        PullFilter filter, ProcessCanceller* cancel) const override;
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

    [[nodiscard]] GitResult<std::vector<FieldChoice>> Statuses(
        ProcessCanceller* cancel) const;
    [[nodiscard]] GitResult<> Note(std::int64_t number, const std::wstring& text,
                                   std::int64_t status, ProcessCanceller* cancel) const;

    [[nodiscard]] bool LogsTime() const override { return true; }
    [[nodiscard]] GitResult<std::vector<FieldChoice>> TimeActivities(
        ProcessCanceller* cancel) const override;
    [[nodiscard]] GitResult<> LogTime(std::int64_t number, const TimeEntry& entry,
                                      ProcessCanceller* cancel) const override;

private:
    [[nodiscard]] GitResult<std::int64_t> ProjectId(ProcessCanceller* cancel) const;
    [[nodiscard]] GitResult<RedmineNames> Names(ProcessCanceller* cancel) const;
    [[nodiscard]] GitResult<Json> IssueJson(std::int64_t number, const wchar_t* include,
                                            ProcessCanceller* cancel) const;

    RedmineClient                 client_;
    std::wstring                  project_;
    std::shared_ptr<RedmineCache> cache_;
};

[[nodiscard]] GitResult<TrackerPtr> OpenTracker(const std::wstring& cwd,
                                                ProcessCanceller*   cancel);

}
