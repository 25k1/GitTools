#include "forge/Redmine.hpp"

#include "forge/Dates.hpp"
#include "forge/Forge.hpp"
#include "forge/ForgeTracker.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <utility>

namespace git_tools {

namespace {

constexpr wchar_t kGitCredential[] = L"git credential";
constexpr size_t  kPage            = 100;

std::int64_t JsonTime(const Json& object, std::string_view key) {
    return ParseIsoTime(JsonString(object, key)).value_or(0);
}

std::wstring Authority(std::wstring_view url) {
    const size_t scheme = url.find(L"://");
    if (scheme == url.npos) return std::wstring(url.substr(0, url.find(L'/')));
    const std::wstring_view rest = url.substr(scheme + 3);
    return std::wstring(rest.substr(0, rest.find(L'/')));
}

bool LooksLikeKey(std::wstring_view secret) {
    return secret.size() == 40 &&
           std::ranges::all_of(secret, [](wchar_t c) { return std::iswxdigit(c) != 0; });
}

std::wstring ValueText(const Json& value) {
    if (value.is_string()) return JsonText(value);
    if (value.is_number_integer()) return std::to_wstring(value.get<std::int64_t>());
    if (value.is_boolean()) return value.get<bool>() ? L"yes" : L"no";
    if (value.is_array()) {
        std::vector<std::wstring> parts;
        for (const Json& item : value) parts.push_back(ValueText(item));
        return Join(parts, L", ");
    }
    return {};
}

std::optional<std::int64_t> IdOf(const Json& object, std::string_view key) {
    return JsonInt(JsonMember(object, key), "id");
}

std::vector<FieldChoice> Choices(const std::vector<Json>& items,
                                 std::string_view         name = "name") {
    std::vector<FieldChoice> choices;
    for (const Json& item : items) {
        FieldChoice choice{JsonInt(item, "id").value_or(0), JsonString(item, name)};
        if (choice.id > 0 && !choice.name.empty()) choices.push_back(std::move(choice));
    }
    return choices;
}

std::vector<Json> Items(const Json& json, std::string_view key) {
    const Json& list = JsonMember(json, key);
    if (!list.is_array()) return {};
    return std::vector<Json>(list.begin(), list.end());
}

void Ensure(std::vector<FieldChoice>& choices, std::int64_t id,
            const std::wstring& name) {
    if (id <= 0) return;
    if (std::ranges::find(choices, id, &FieldChoice::id) == choices.end()) {
        choices.push_back({id, name.empty() ? L"#" + std::to_wstring(id) : name});
    }
}

std::wstring EscapeMnemonic(std::wstring_view text) {
    std::wstring out;
    for (wchar_t c : text) {
        if (c == L'&') out.push_back(L'&');
        out.push_back(c);
    }
    return out;
}

struct AttrLabel {
    std::string_view key;
    const wchar_t*   label;
};

constexpr AttrLabel kAttrLabels[] = {
    {"status_id",        L"Status"        },
    {"assigned_to_id",   L"Assignee"      },
    {"priority_id",      L"Priority"      },
    {"tracker_id",       L"Tracker"       },
    {"fixed_version_id", L"Target version"},
    {"category_id",      L"Category"      },
    {"done_ratio",       L"% Done"        },
    {"subject",          L"Subject"       },
    {"due_date",         L"Due date"      },
    {"start_date",       L"Start date"    },
    {"estimated_hours",  L"Estimated time"},
    {"parent_id",        L"Parent task"   },
    {"is_private",       L"Private"       },
    {"project_id",       L"Project"       },
};

std::wstring Changed(const std::wstring& label, const std::wstring& before,
                     const std::wstring& after) {
    if (before.empty()) return label + L" set to " + after;
    if (after.empty()) return label + L" deleted (" + before + L")";
    return label + L" changed from " + before + L" to " + after;
}

}

struct RedmineCache {
    std::mutex                           mu;
    std::optional<std::int64_t>          projectId;
    std::optional<RedmineNames>          names;
    std::vector<FieldChoice>             trackers;
    std::vector<Json>                    statuses;
    std::map<std::int64_t, std::int64_t> trackerDefault;
    std::vector<FieldChoice>             priorities;
    std::int64_t                         defaultPriority = 0;
    std::vector<FieldChoice>             members;
    std::vector<FieldChoice>             versions;
};

std::wstring NormalizeRedmineUrl(std::wstring_view text) {
    std::wstring url = Trim(text);
    if (url.empty()) return url;
    if (url.find(L"://") == std::wstring::npos) url = L"https://" + url;
    const size_t scheme = url.find(L"://") + 3;
    for (std::wstring_view marker : {L"/projects/", L"/projects", L"/issues", L"/my/"}) {
        const size_t at = url.find(marker, scheme);
        if (at != std::wstring::npos &&
            (at + marker.size() == url.size() || marker.back() == L'/' ||
             url[at + marker.size()] == L'/' || url[at + marker.size()] == L'?')) {
            url.erase(at);
        }
    }
    while (url.ends_with(L'/')) url.pop_back();
    return url;
}

RemoteRepo RedmineRepo(const std::wstring& url) {
    return RemoteRepo{Authority(url), {}, url, {}, {}};
}

std::optional<RedmineLink> LoadRedmineLink(const std::wstring& cwd) {
    RedmineLink link;
    link.url = NormalizeRedmineUrl(GitOutput({L"config", L"--get", kRedmineUrlKey}, cwd));
    link.project = GitOutput({L"config", L"--get", kRedmineProjectKey}, cwd);
    if (link.url.empty() || link.project.empty()) return std::nullopt;
    return link;
}

std::wstring IssueSource(const std::wstring& cwd) {
    return GitOutput({L"config", L"--get", kIssueSourceKey}, cwd);
}

GitResult<> SaveRedmineLink(const RedmineLink& link, const std::wstring& cwd) {
    for (const auto& [key, value] : {
             std::pair{kRedmineUrlKey,     link.url    },
             std::pair{kRedmineProjectKey, link.project}
    }) {
        if (GitResult<> r = Checked(L"git config",
                                    RunGit({L"config", L"--local", key, value}, cwd));
            !r) {
            return r;
        }
    }
    return SetIssueSource(L"redmine", cwd);
}

GitResult<> SetIssueSource(const std::wstring& source, const std::wstring& cwd) {
    return Checked(L"git config",
                   RunGit({L"config", L"--local", kIssueSourceKey, source}, cwd));
}

HttpHeaders RedmineAuthHeaders(const ForgeCredential& credential) {
    const bool basic = !credential.user.empty() &&
                       (credential.source == L"password" ||
                        (credential.source == kGitCredential &&
                         !LooksLikeKey(credential.secret)));
    if (basic) {
        return {
            {"Authorization", "Basic " + Base64(WideToUtf8(credential.user) + ":" +
                                                WideToUtf8(credential.secret))}
        };
    }
    return {
        {"X-Redmine-API-Key", WideToUtf8(credential.secret)}
    };
}

std::optional<ForgeCredential> FindRedmineCredential(const std::wstring& url,
                                                     const std::wstring& cwd) {
    if (auto credential = FindHostCredential(RedmineRepo(url), cwd)) return credential;
    if (std::wstring key = Trim(EnvironmentVariable(L"REDMINE_API_KEY")); !key.empty()) {
        return ForgeCredential{{}, std::move(key), L"REDMINE_API_KEY"};
    }
    return std::nullopt;
}

std::wstring RedmineErrorMessage(const HttpResponse& response, std::wstring_view host) {
    const std::wstring where(host);
    if (response.status == 401) {
        return where + L" did not accept the credentials (HTTP 401).";
    }
    if (response.status == 403) {
        return where + L" does not allow this for the account (HTTP 403).";
    }
    if (response.status == 404) {
        return L"Not found on " + where +
               L" (HTTP 404). The project may be private, or the REST API may be off.";
    }
    std::vector<std::wstring> errors;
    if (const std::optional<Json> body = ParseJson(response.body)) {
        for (const Json& error : Items(*body, "errors")) {
            if (std::wstring text = ValueText(error); !text.empty()) {
                errors.push_back(std::move(text));
            }
        }
    }
    if (!errors.empty()) return where + L": " + Join(errors, L"; ") + L".";
    return where + L" answered HTTP " + std::to_wstring(response.status) + L".";
}

RedmineClient::RedmineClient(std::wstring url, std::optional<ForgeCredential> credential,
                             std::wstring proxy)
    : url_(std::move(url)),
      credential_(std::move(credential)),
      proxy_(std::move(proxy)) {}

RedmineClient RedmineClient::For(const std::wstring& url, const std::wstring& cwd) {
    return RedmineClient(url, FindRedmineCredential(url, cwd), HttpProxyFor(url, cwd));
}

std::wstring RedmineClient::Host() const {
    return Authority(url_);
}

HttpRequest RedmineClient::Request(std::wstring method, std::wstring_view path,
                                   std::string body) const {
    HttpRequest request;
    request.method  = std::move(method);
    request.url     = url_ + std::wstring(path);
    request.body    = std::move(body);
    request.proxy   = proxy_;
    request.headers = {
        {"Accept",     "application/json"},
        {"User-Agent", "gittools"        },
    };
    if (!request.body.empty())
        request.headers.emplace_back("Content-Type", "application/json");
    if (credential_) {
        for (auto& header : RedmineAuthHeaders(*credential_)) {
            request.headers.push_back(std::move(header));
        }
    }
    return request;
}

GitResult<HttpResponse> RedmineClient::Send(const HttpRequest& request,
                                            ProcessCanceller*  cancel) const {
    GitResult<HttpResponse> response = HttpSend(request, cancel);
    if (response && !response->Ok()) {
        return std::unexpected(GitError{RedmineErrorMessage(*response, Host())});
    }
    return response;
}

GitResult<Json> RedmineClient::GetJson(std::wstring_view path,
                                       ProcessCanceller* cancel) const {
    GitResult<HttpResponse> response = Send(Request(L"GET", path), cancel);
    if (!response) return std::unexpected(response.error());
    if (std::optional<Json> body = ParseJson(response->body)) return std::move(*body);
    return std::unexpected(GitError{Host() + L" sent a response that is not JSON."});
}

GitResult<Json> RedmineClient::SendJson(std::wstring method, std::wstring_view path,
                                        const Json&       body,
                                        ProcessCanceller* cancel) const {
    GitResult<HttpResponse> response = Send(
        Request(std::move(method), path, DumpJson(body)), cancel);
    if (!response) return std::unexpected(response.error());
    if (response->body.empty()) return Json();
    return ParseJson(response->body).value_or(Json());
}

GitResult<std::vector<Json>> RedmineClient::GetList(std::wstring_view path,
                                                    std::string_view  key,
                                                    ProcessCanceller* cancel,
                                                    size_t            maxItems) const {
    std::vector<Json> items;
    const wchar_t     separator = path.find(L'?') == path.npos ? L'?' : L'&';
    while (items.size() < maxItems) {
        GitResult<Json> page = GetJson(std::wstring(path) + separator + L"limit=" +
                                           std::to_wstring(kPage) + L"&offset=" +
                                           std::to_wstring(items.size()),
                                       cancel);
        if (!page) return std::unexpected(page.error());
        std::vector<Json> got = Items(*page, key);
        if (got.empty()) break;
        for (Json& item : got) items.push_back(std::move(item));
        const std::optional<std::int64_t> total = JsonInt(*page, "total_count");
        if (!total || static_cast<std::int64_t>(items.size()) >= *total) break;
    }
    return items;
}

GitResult<RedmineUser> VerifyRedmineCredential(const RedmineClient& client,
                                               ProcessCanceller*    cancel) {
    GitResult<Json> json = client.GetJson(L"/users/current.json", cancel);
    if (!json) return std::unexpected(json.error());
    const Json& user = JsonMember(*json, "user");
    RedmineUser out{JsonString(user, "login"), JsonString(user, "api_key")};
    if (out.login.empty()) {
        return std::unexpected(
            GitError{client.Host() + L" did not say who is signed in."});
    }
    return out;
}

std::vector<RedmineProject> ParseRedmineProjects(const std::vector<Json>& items) {
    std::vector<RedmineProject> projects;
    for (const Json& item : items) {
        RedmineProject project{JsonInt(item, "id").value_or(0),
                               JsonString(item, "identifier"), JsonString(item, "name"),
                               JsonString(JsonMember(item, "parent"), "name")};
        if (!project.identifier.empty()) projects.push_back(std::move(project));
    }
    return projects;
}

GitResult<std::vector<RedmineProject>> ListRedmineProjects(const RedmineClient& client,
                                                           ProcessCanceller*    cancel) {
    GitResult<std::vector<Json>> items = client.GetList(L"/projects.json", "projects",
                                                        cancel, 1000);
    if (!items) return std::unexpected(items.error());
    return ParseRedmineProjects(*items);
}

Issue ParseRedmineIssue(const Json& json, const std::wstring& url) {
    Issue issue;
    issue.number       = JsonInt(json, "id").value_or(0);
    issue.title        = JsonString(json, "subject");
    issue.author       = JsonString(JsonMember(json, "author"), "name");
    issue.body         = JsonString(json, "description");
    issue.url          = url + L"/issues/" + std::to_wstring(issue.number);
    const Json& status = JsonMember(json, "status");
    issue.status       = JsonString(status, "name");
    const Json& closed = JsonMember(status, "is_closed");
    issue.open         = closed.is_boolean() ? !closed.get<bool>()
                                             : JsonString(json, "closed_on").empty();
    for (std::string_view key : {"tracker", "priority"}) {
        if (std::wstring name = JsonString(JsonMember(json, key), "name");
            !name.empty()) {
            issue.labels.push_back(std::move(name));
        }
    }
    if (std::wstring who = JsonString(JsonMember(json, "assigned_to"), "name");
        !who.empty()) {
        issue.assignees.push_back(std::move(who));
    }
    const Json& version = JsonMember(json, "fixed_version");
    issue.milestone     = JsonString(version, "name");
    issue.milestoneId   = JsonInt(version, "id").value_or(0);
    issue.created       = JsonTime(json, "created_on");
    issue.updated       = JsonTime(json, "updated_on");
    return issue;
}

std::wstring DescribeJournalDetail(const Json& detail, const RedmineNames& names) {
    const std::wstring property = JsonString(detail, "property");
    const std::wstring name     = JsonString(detail, "name");
    std::wstring       before   = ValueText(JsonMember(detail, "old_value"));
    std::wstring       after    = ValueText(JsonMember(detail, "new_value"));
    if (property == L"attachment") {
        return after.empty() ? L"File deleted: " + before : L"File added: " + after;
    }
    if (property == L"relation") {
        return after.empty() ? L"Relation " + name + L" removed: #" + before
                             : L"Relation " + name + L" added: #" + after;
    }
    std::wstring label = name;
    if (property == L"cf") {
        const std::optional<std::uint64_t> id = ParseUnsigned(std::wstring_view(name));
        const auto it = id ? names.customFields.find(static_cast<std::int64_t>(*id))
                           : names.customFields.end();
        label = it != names.customFields.end() ? it->second : L"Custom field " + name;
    } else if (property == L"attr") {
        const std::string key = WideToUtf8(name);
        if (key == "description") return L"Description changed";
        for (const AttrLabel& attr : kAttrLabels) {
            if (attr.key == key) label = attr.label;
        }
        if (key == "parent_id") {
            if (!before.empty()) before = L"#" + before;
            if (!after.empty()) after = L"#" + after;
        } else if (const auto field = names.byField.find(key);
                   field != names.byField.end()) {
            const auto lookup = [&](std::wstring& value) {
                const std::optional<std::uint64_t> id = ParseUnsigned(
                    std::wstring_view(value));
                if (!id) return;
                const auto it = field->second.find(static_cast<std::int64_t>(*id));
                if (it != field->second.end()) value = it->second;
            };
            lookup(before);
            lookup(after);
        }
        if (key == "done_ratio") {
            if (!before.empty()) before += L"%";
            if (!after.empty()) after += L"%";
        }
    }
    return Changed(label, before, after);
}

std::vector<PullEvent> ParseJournals(const Json& journals, const RedmineNames& names) {
    std::vector<PullEvent> events;
    if (!journals.is_array()) return events;
    for (const Json& journal : journals) {
        std::vector<std::wstring> lines;
        for (const Json& detail : Items(journal, "details")) {
            lines.push_back(DescribeJournalDetail(detail, names));
        }
        const std::wstring notes = JsonString(journal, "notes");
        if (lines.empty() && notes.empty()) continue;
        PullEvent event;
        event.author = JsonString(JsonMember(journal, "user"), "name");
        event.time   = JsonTime(journal, "created_on");
        event.action = lines.empty()   ? L"commented"
                       : notes.empty() ? L"updated"
                                       : L"updated and commented";
        if (JsonBool(journal, "private_notes")) event.action += L" privately";
        event.body = Join(lines, L"\n");
        if (!notes.empty()) event.body += (event.body.empty() ? L"" : L"\n\n") + notes;
        events.push_back(std::move(event));
    }
    return events;
}

Json RedmineFieldsBody(const std::vector<IssueField>& fields) {
    Json issue  = Json::object();
    Json custom = Json::array();
    for (const IssueField& field : fields) {
        if (field.key.starts_with("cf:")) {
            const std::optional<std::uint64_t> id = ParseUnsigned(
                std::string_view(field.key).substr(3));
            if (!id) continue;
            Json entry  = Json::object();
            entry["id"] = static_cast<std::int64_t>(*id);
            if (field.multiple) {
                Json values = Json::array();
                for (const std::wstring& part : Split(field.text, L',')) {
                    if (std::wstring value = Trim(part); !value.empty()) {
                        values.push_back(JsonWide(value));
                    }
                }
                entry["value"] = std::move(values);
            } else {
                entry["value"] = JsonWide(field.text);
            }
            custom.push_back(std::move(entry));
        } else if (field.kind == FieldKind::Choice) {
            issue[field.key] = field.selected.empty() ? Json("")
                                                      : Json(field.selected.front());
        }
    }
    if (!custom.empty()) issue["custom_fields"] = std::move(custom);
    Json body     = Json::object();
    body["issue"] = std::move(issue);
    return body;
}

Json RedmineTimeBody(std::int64_t issue, const TimeEntry& entry) {
    Json time        = Json::object();
    time["issue_id"] = issue;
    time["hours"]    = entry.hours;
    if (entry.activity > 0) time["activity_id"] = entry.activity;
    if (!entry.date.empty()) time["spent_on"] = JsonWide(entry.date);
    time["comments"]   = JsonWide(entry.comment);
    Json body          = Json::object();
    body["time_entry"] = std::move(time);
    return body;
}

std::optional<std::int64_t> PickStatus(const std::vector<Json>& statuses, bool closed,
                                       std::int64_t preferred) {
    std::optional<std::int64_t> first;
    for (const Json& status : statuses) {
        if (JsonBool(status, "is_closed") != closed) continue;
        const std::optional<std::int64_t> id = JsonInt(status, "id");
        if (!id) continue;
        if (*id == preferred) return id;
        if (!first) first = id;
    }
    return first;
}

RedmineTracker::RedmineTracker(RedmineClient client, std::wstring project)
    : client_(std::move(client)),
      project_(std::move(project)),
      cache_(std::make_shared<RedmineCache>()) {}

std::wstring RedmineTracker::Title() const {
    return client_.Url() + L"/projects/" + project_;
}

std::wstring RedmineTracker::IssueUrl(std::int64_t number) const {
    return client_.Url() + L"/issues/" + std::to_wstring(number);
}

bool RedmineTracker::IsLocal(const IssueRef& ref) const {
    if (ref.number <= 0 || !ref.ownerRepo.empty()) return false;
    return ref.url.empty() ||
           ToLower(ref.url).starts_with(ToLower(client_.Url() + L"/issues/"));
}

std::wstring RedmineTracker::RefUrl(const IssueRef& ref) const {
    if (!ref.url.empty()) return ref.url;
    return ref.ownerRepo.empty() ? IssueUrl(ref.number) : std::wstring();
}

GitResult<std::int64_t> RedmineTracker::ProjectId(ProcessCanceller* cancel) const {
    {
        std::lock_guard lock(cache_->mu);
        if (cache_->projectId) return *cache_->projectId;
    }
    GitResult<Json> json = client_.GetJson(
        L"/projects/" + EncodeUrlComponent(project_) + L".json?include=trackers", cancel);
    if (!json) return std::unexpected(json.error());
    const Json&                       project = JsonMember(*json, "project");
    const std::optional<std::int64_t> id      = JsonInt(project, "id");
    if (!id)
        return std::unexpected(GitError{L"Redmine did not describe " + project_ + L"."});
    std::lock_guard lock(cache_->mu);
    cache_->projectId = id;
    cache_->trackers  = Choices(Items(project, "trackers"));
    return *id;
}

GitResult<RedmineNames> RedmineTracker::Names(ProcessCanceller* cancel) const {
    {
        std::lock_guard lock(cache_->mu);
        if (cache_->names) return *cache_->names;
    }
    GitResult<std::int64_t> projectId = ProjectId(cancel);
    if (!projectId) return std::unexpected(projectId.error());
    const std::wstring project = L"/projects/" + std::to_wstring(*projectId);

    GitResult<Json> statuses = client_.GetJson(L"/issue_statuses.json", cancel);
    if (!statuses) return std::unexpected(statuses.error());
    GitResult<Json> priorities = client_.GetJson(L"/enumerations/issue_priorities.json",
                                                 cancel);
    if (!priorities) return std::unexpected(priorities.error());
    const GitResult<Json> trackers = client_.GetJson(L"/trackers.json", cancel);
    const GitResult<std::vector<Json>> members = client_.GetList(
        project + L"/memberships.json", "memberships", cancel);
    const GitResult<Json> versions = client_.GetJson(project + L"/versions.json", cancel);

    RedmineNames names;
    const auto   remember = [&](std::string_view                key,
                              const std::vector<FieldChoice>& list) {
        auto& map = names.byField[std::string(key)];
        for (const FieldChoice& choice : list) map[choice.id] = choice.name;
    };
    std::vector<Json>        statusItems = Items(*statuses, "issue_statuses");
    std::vector<FieldChoice> priorityList;
    std::int64_t             defaultPriority = 0;
    for (const Json& item : Items(*priorities, "issue_priorities")) {
        const FieldChoice choice{JsonInt(item, "id").value_or(0),
                                 JsonString(item, "name")};
        if (choice.id <= 0) continue;
        if (JsonBool(item, "is_default")) defaultPriority = choice.id;
        priorityList.push_back(choice);
    }
    std::map<std::int64_t, std::int64_t> trackerDefault;
    std::vector<FieldChoice>             trackerList;
    if (trackers) {
        for (const Json& item : Items(*trackers, "trackers")) {
            const std::optional<std::int64_t> id = JsonInt(item, "id");
            if (!id) continue;
            trackerList.push_back({*id, JsonString(item, "name")});
            if (const auto status = IdOf(item, "default_status"))
                trackerDefault[*id] = *status;
        }
    }
    std::vector<FieldChoice> memberList;
    if (members) {
        for (const Json& item : *members) {
            const Json& who = JsonMember(item, "user").is_object()
                                  ? JsonMember(item, "user")
                                  : JsonMember(item, "group");
            Ensure(memberList, JsonInt(who, "id").value_or(0), JsonString(who, "name"));
        }
        std::ranges::sort(memberList, {}, &FieldChoice::name);
    }
    std::vector<FieldChoice> versionList;
    std::vector<FieldChoice> openVersions;
    if (versions) {
        for (const Json& item : Items(*versions, "versions")) {
            const FieldChoice choice{JsonInt(item, "id").value_or(0),
                                     JsonString(item, "name")};
            if (choice.id <= 0) continue;
            versionList.push_back(choice);
            if (JsonString(item, "status") == L"open") openVersions.push_back(choice);
        }
    }
    remember("status_id", Choices(statusItems));
    remember("priority_id", priorityList);
    remember("tracker_id", trackerList);
    remember("assigned_to_id", memberList);
    remember("fixed_version_id", versionList);

    std::lock_guard lock(cache_->mu);
    cache_->names           = names;
    cache_->statuses        = std::move(statusItems);
    cache_->trackerDefault  = std::move(trackerDefault);
    cache_->priorities      = std::move(priorityList);
    cache_->defaultPriority = defaultPriority;
    cache_->members         = std::move(memberList);
    cache_->versions        = std::move(openVersions);
    return names;
}

GitResult<Json> RedmineTracker::IssueJson(std::int64_t number, const wchar_t* include,
                                          ProcessCanceller* cancel) const {
    std::wstring path = L"/issues/" + std::to_wstring(number) + L".json";
    if (include) path += L"?include=" + std::wstring(include);
    GitResult<Json> json = client_.GetJson(path, cancel);
    if (!json) return std::unexpected(json.error());
    Json issue = JsonMember(*json, "issue");
    if (!issue.is_object()) {
        return std::unexpected(GitError{L"Redmine did not describe issue #" +
                                        std::to_wstring(number) + L"."});
    }
    return issue;
}

GitResult<std::vector<Issue>> RedmineTracker::ListIssues(PullFilter        filter,
                                                         ProcessCanceller* cancel) const {
    GitResult<std::int64_t> projectId = ProjectId(cancel);
    if (!projectId) return std::unexpected(projectId.error());
    const wchar_t*               status = filter == PullFilter::Open     ? L"open"
                                          : filter == PullFilter::Closed ? L"closed"
                                                                         : L"*";
    GitResult<std::vector<Json>> items  = client_.GetList(
        L"/issues.json?project_id=" + std::to_wstring(*projectId) + L"&status_id=" +
            status + L"&sort=updated_on:desc",
        "issues", cancel);
    if (!items) return std::unexpected(items.error());
    std::vector<Issue> issues;
    for (const Json& item : *items)
        issues.push_back(ParseRedmineIssue(item, client_.Url()));
    return issues;
}

GitResult<Issue> RedmineTracker::LoadIssue(std::int64_t      number,
                                           ProcessCanceller* cancel) const {
    GitResult<Json> json = IssueJson(number, nullptr, cancel);
    if (!json) return std::unexpected(json.error());
    return ParseRedmineIssue(*json, client_.Url());
}

GitResult<std::vector<PullEvent>> RedmineTracker::LoadConversation(
    const Issue& issue, ProcessCanceller* cancel) const {
    GitResult<Json> json = IssueJson(issue.number, L"journals", cancel);
    if (!json) return std::unexpected(json.error());
    GitResult<RedmineNames> names = Names(cancel);
    if (!names) return std::unexpected(names.error());
    for (const Json& field : Items(*json, "custom_fields")) {
        if (const auto id = JsonInt(field, "id")) {
            names->customFields[*id] = JsonString(field, "name");
        }
    }
    const Issue            parsed = ParseRedmineIssue(*json, client_.Url());
    std::vector<PullEvent> events{
        PullEvent{parsed.author, L"opened this", parsed.created, parsed.body}
    };
    for (PullEvent& event : ParseJournals(JsonMember(*json, "journals"), *names)) {
        events.push_back(std::move(event));
    }
    return events;
}

GitResult<std::vector<IssueField>> RedmineTracker::LoadFields(
    const Issue* issue, ProcessCanceller* cancel) const {
    GitResult<RedmineNames> names = Names(cancel);
    if (!names) return std::unexpected(names.error());
    Json current = Json::object();
    if (issue) {
        GitResult<Json> json = IssueJson(issue->number, L"allowed_statuses", cancel);
        if (!json) return std::unexpected(json.error());
        current = std::move(*json);
    }
    std::lock_guard lock(cache_->mu);
    const auto      selected = [&](std::string_view key) -> std::vector<std::int64_t> {
        if (const auto id = IdOf(current, key)) return {*id};
        return {};
    };
    const auto name = [&](std::string_view key) {
        return JsonString(JsonMember(current, key), "name");
    };

    std::vector<IssueField> fields;
    IssueField tracker = MakeField("tracker_id", L"&Tracker:", FieldKind::Choice, false,
                                   cache_->trackers);
    tracker.selected   = selected("tracker");
    if (!tracker.selected.empty())
        Ensure(tracker.choices, tracker.selected[0], name("tracker"));
    if (tracker.selected.empty() && !tracker.choices.empty()) {
        tracker.selected = {tracker.choices.front().id};
    }
    if (!tracker.choices.empty()) fields.push_back(std::move(tracker));

    if (issue) {
        IssueField status = MakeField("status_id", L"&Status:", FieldKind::Choice, false);
        status.choices    = Choices(Items(current, "allowed_statuses"));
        if (status.choices.empty()) status.choices = Choices(cache_->statuses);
        status.selected = selected("status");
        if (!status.selected.empty())
            Ensure(status.choices, status.selected[0], name("status"));
        fields.push_back(std::move(status));
    }

    IssueField priority = MakeField("priority_id", L"&Priority:", FieldKind::Choice,
                                    false, cache_->priorities);
    priority.selected   = selected("priority");
    if (!priority.selected.empty()) {
        Ensure(priority.choices, priority.selected[0], name("priority"));
    } else if (cache_->defaultPriority > 0) {
        priority.selected = {cache_->defaultPriority};
    }
    if (!priority.choices.empty()) fields.push_back(std::move(priority));

    IssueField assignee = MakeField("assigned_to_id", L"&Assignee:", FieldKind::Choice,
                                    true, cache_->members);
    assignee.selected   = selected("assigned_to");
    if (!assignee.selected.empty()) {
        Ensure(assignee.choices, assignee.selected[0], name("assigned_to"));
    }
    fields.push_back(std::move(assignee));

    IssueField version = MakeField("fixed_version_id", L"Target &version:",
                                   FieldKind::Choice, true, cache_->versions);
    version.selected   = selected("fixed_version");
    if (!version.selected.empty()) {
        Ensure(version.choices, version.selected[0], name("fixed_version"));
    }
    if (!version.choices.empty()) fields.push_back(std::move(version));

    if (issue) {
        IssueField done = MakeField("done_ratio", L"% &Done:", FieldKind::Choice, false);
        for (std::int64_t percent = 0; percent <= 100; percent += 10) {
            done.choices.push_back({percent, std::to_wstring(percent) + L"%"});
        }
        const std::int64_t ratio = JsonInt(current, "done_ratio").value_or(0);
        Ensure(done.choices, ratio, std::to_wstring(ratio) + L"%");
        done.selected = {ratio};
        fields.push_back(std::move(done));

        for (const Json& item : Items(current, "custom_fields")) {
            const std::optional<std::int64_t> id = JsonInt(item, "id");
            if (!id) continue;
            IssueField  custom = MakeField("cf:" + std::to_string(*id),
                                           EscapeMnemonic(JsonString(item, "name")) + L":",
                                           FieldKind::Text);
            const Json& value  = JsonMember(item, "value");
            custom.multiple    = JsonBool(item, "multiple") || value.is_array();
            custom.text        = ValueText(value);
            fields.push_back(std::move(custom));
        }
    }
    return fields;
}

GitResult<Issue> RedmineTracker::CreateIssue(const std::wstring&            title,
                                             const std::wstring&            body,
                                             const std::vector<IssueField>& fields,
                                             ProcessCanceller* cancel) const {
    GitResult<std::int64_t> projectId = ProjectId(cancel);
    if (!projectId) return std::unexpected(projectId.error());
    Json request                    = RedmineFieldsBody(fields);
    request["issue"]["project_id"]  = *projectId;
    request["issue"]["subject"]     = JsonWide(title);
    request["issue"]["description"] = JsonWide(body);
    GitResult<Json> created = client_.SendJson(L"POST", L"/issues.json", request, cancel);
    if (!created) return std::unexpected(created.error());
    return ParseRedmineIssue(JsonMember(*created, "issue"), client_.Url());
}

GitResult<> RedmineTracker::UpdateIssue(std::int64_t                   number,
                                        const std::vector<IssueField>& fields,
                                        ProcessCanceller*              cancel) const {
    GitResult<Json> updated = client_.SendJson(
        L"PUT", L"/issues/" + std::to_wstring(number) + L".json",
        RedmineFieldsBody(fields), cancel);
    if (!updated) return std::unexpected(updated.error());
    return {};
}

GitResult<> RedmineTracker::Comment(std::int64_t number, const std::wstring& text,
                                    ProcessCanceller* cancel) const {
    return Note(number, text, 0, cancel);
}

GitResult<std::vector<FieldChoice>> RedmineTracker::Statuses(
    ProcessCanceller* cancel) const {
    if (GitResult<RedmineNames> names = Names(cancel); !names) {
        return std::unexpected(names.error());
    }
    std::lock_guard lock(cache_->mu);
    return Choices(cache_->statuses);
}

GitResult<> RedmineTracker::Note(std::int64_t number, const std::wstring& text,
                                 std::int64_t status, ProcessCanceller* cancel) const {
    Json body              = Json::object();
    body["issue"]          = Json::object();
    body["issue"]["notes"] = JsonWide(text);
    if (status > 0) body["issue"]["status_id"] = status;
    GitResult<Json> sent = client_.SendJson(
        L"PUT", L"/issues/" + std::to_wstring(number) + L".json", body, cancel);
    if (!sent) return std::unexpected(sent.error());
    return {};
}

GitResult<> RedmineTracker::SetOpen(std::int64_t number, bool open,
                                    ProcessCanceller* cancel) const {
    GitResult<Json> current = IssueJson(number, L"allowed_statuses", cancel);
    if (!current) return std::unexpected(current.error());
    if (GitResult<RedmineNames> names = Names(cancel); !names) {
        return std::unexpected(names.error());
    }
    std::vector<Json> statuses  = Items(*current, "allowed_statuses");
    std::int64_t      preferred = 0;
    {
        std::lock_guard lock(cache_->mu);
        if (statuses.empty()) statuses = cache_->statuses;
        if (const auto tracker = IdOf(*current, "tracker")) {
            if (const auto it = cache_->trackerDefault.find(*tracker);
                it != cache_->trackerDefault.end()) {
                preferred = it->second;
            }
        }
        if (!Items(*current, "allowed_statuses").empty()) {
            for (Json& status : statuses) {
                const auto id = JsonInt(status, "id");
                if (!JsonMember(status, "is_closed").is_boolean() && id) {
                    for (const Json& known : cache_->statuses) {
                        if (JsonInt(known, "id") == id) {
                            status["is_closed"] = JsonBool(known, "is_closed");
                        }
                    }
                }
            }
        }
    }
    const std::optional<std::int64_t> status = PickStatus(statuses, !open,
                                                          open ? preferred : 0);
    if (!status) {
        return std::unexpected(
            GitError{open ? L"No open status is allowed for this issue."
                          : L"No closed status is allowed for this issue."});
    }
    IssueField field = MakeField("status_id", {}, FieldKind::Choice, false, {},
                                 {*status});
    return UpdateIssue(number, {field}, cancel);
}

GitResult<std::vector<FieldChoice>> RedmineTracker::TimeActivities(
    ProcessCanceller* cancel) const {
    GitResult<Json> json = client_.GetJson(L"/enumerations/time_entry_activities.json",
                                           cancel);
    if (!json) return std::unexpected(json.error());
    std::vector<FieldChoice> activities;
    for (const Json& item : Items(*json, "time_entry_activities")) {
        FieldChoice choice{JsonInt(item, "id").value_or(0), JsonString(item, "name")};
        if (choice.id <= 0) continue;
        if (JsonBool(item, "is_default")) {
            activities.insert(activities.begin(), std::move(choice));
        } else {
            activities.push_back(std::move(choice));
        }
    }
    return activities;
}

GitResult<> RedmineTracker::LogTime(std::int64_t number, const TimeEntry& entry,
                                    ProcessCanceller* cancel) const {
    GitResult<Json> logged = client_.SendJson(L"POST", L"/time_entries.json",
                                              RedmineTimeBody(number, entry), cancel);
    if (!logged) return std::unexpected(logged.error());
    return {};
}

GitResult<TrackerPtr> OpenTracker(const std::wstring& cwd, ProcessCanceller* cancel) {
    const std::wstring               source = IssueSource(cwd);
    const std::optional<RedmineLink> link   = LoadRedmineLink(cwd);
    if (source == L"redmine" || (source.empty() && link)) {
        if (!link) {
            return std::unexpected(GitError{L"This repository uses Redmine for issues, "
                                            L"but no Redmine project is linked."});
        }
        return std::make_shared<const RedmineTracker>(RedmineClient::For(link->url, cwd),
                                                      link->project);
    }
    GitResult<ForgeClient> client = ForgeClient::Connect(cwd, cancel);
    if (!client) return std::unexpected(client.error());
    return std::make_shared<const ForgeTracker>(std::move(*client));
}

}
