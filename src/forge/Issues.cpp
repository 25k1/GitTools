#include "forge/Issues.hpp"

#include "forge/Dates.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"

#include <algorithm>
#include <cwctype>
#include <utility>

namespace git_tools {

namespace {

constexpr size_t kMaxSlug = 40;

std::int64_t JsonTime(const Json& object, std::string_view key) {
    return ParseIsoTime(JsonString(object, key)).value_or(0);
}

std::wstring IssuePath(std::int64_t number, std::wstring_view rest = {}) {
    return L"/issues/" + std::to_wstring(number) + std::wstring(rest);
}

std::vector<std::wstring> Names(const Json& list, std::string_view key) {
    std::vector<std::wstring> names;
    if (!list.is_array()) return names;
    for (const Json& item : list) {
        std::wstring name = JsonString(item, key);
        if (!name.empty()) names.push_back(std::move(name));
    }
    return names;
}

Json WideArray(const std::vector<std::wstring>& items) {
    Json array = Json::array();
    for (const std::wstring& item : items) array.push_back(JsonWide(item));
    return array;
}

Json LabelIds(const std::vector<std::wstring>& labels, const IssueFields& fields) {
    Json ids = Json::array();
    for (const std::wstring& name : labels) {
        const auto it = std::ranges::find(fields.labels, name, &IssueLabel::name);
        if (it != fields.labels.end()) ids.push_back(it->id);
    }
    return ids;
}

bool Delimiter(wchar_t c) {
    return std::iswspace(c) || c == L'(' || c == L')' || c == L'[' || c == L']' ||
           c == L'<' || c == L'>' || c == L'"' || c == L'\'' || c == L',' || c == L'`';
}

std::optional<std::int64_t> Digits(std::wstring_view text) {
    if (text.empty() || text.size() > 12) return std::nullopt;
    std::int64_t value = 0;
    for (wchar_t c : text) {
        if (!std::iswdigit(c)) return std::nullopt;
        value = value * 10 + (c - L'0');
    }
    return value > 0 ? std::optional(value) : std::nullopt;
}

std::wstring Lowered(std::wstring_view text) {
    return ToLower(std::wstring(text));
}

GitResult<std::vector<Json>> Pages(const ForgeClient& client, std::wstring_view path,
                                   ProcessCanceller* cancel, size_t maxPages = 20) {
    const wchar_t separator = path.find(L'?') == path.npos ? L'?' : L'&';
    return client.GetPages(client.RepoApiUrl(path) + separator + client.PageQuery(),
                           cancel, maxPages);
}

GitResult<> Ignore(GitResult<Json> result) {
    if (!result) return std::unexpected(result.error());
    return {};
}

}

Issue ParseIssue(const Json& json, ForgeKind kind) {
    Issue issue;
    issue.number    = JsonInt(json, "number").value_or(0);
    issue.title     = JsonString(json, "title");
    issue.author    = JsonString(JsonMember(json, "user"), "login");
    issue.body      = JsonString(json, "body");
    issue.url       = JsonString(json, "html_url");
    issue.open      = JsonString(json, "state") != L"closed";
    issue.isPull    = JsonMember(json, "pull_request").is_object();
    issue.labels    = Names(JsonMember(json, "labels"), "name");
    issue.assignees = Names(JsonMember(json, "assignees"), "login");
    if (issue.assignees.empty()) {
        if (std::wstring one = JsonString(JsonMember(json, "assignee"), "login");
            !one.empty()) {
            issue.assignees.push_back(std::move(one));
        }
    }
    const Json& milestone = JsonMember(json, "milestone");
    issue.milestone       = JsonString(milestone, "title");
    issue.milestoneId =
        JsonInt(milestone, kind == ForgeKind::GitHub ? "number" : "id").value_or(0);
    issue.created  = JsonTime(json, "created_at");
    issue.updated  = JsonTime(json, "updated_at");
    issue.comments = JsonInt(json, "comments").value_or(-1);
    return issue;
}

std::vector<IssueLabel> ParseLabels(const Json& json) {
    std::vector<IssueLabel> labels;
    if (!json.is_array()) return labels;
    for (const Json& item : json) {
        IssueLabel label{JsonInt(item, "id").value_or(0), JsonString(item, "name")};
        if (!label.name.empty()) labels.push_back(std::move(label));
    }
    return labels;
}

std::vector<IssueMilestone> ParseMilestones(const Json& json, ForgeKind kind) {
    std::vector<IssueMilestone> milestones;
    if (!json.is_array()) return milestones;
    for (const Json& item : json) {
        IssueMilestone milestone{
            JsonInt(item, kind == ForgeKind::GitHub ? "number" : "id").value_or(0),
            JsonString(item, "title")};
        if (milestone.id > 0) milestones.push_back(std::move(milestone));
    }
    return milestones;
}

std::vector<std::wstring> ParseAssignees(const Json& json) {
    return Names(json, "login");
}

std::vector<PullEvent> IssueConversation(const Issue&           issue,
                                         std::vector<PullEvent> comments) {
    std::ranges::stable_sort(comments, {}, &PullEvent::time);
    comments.insert(comments.begin(),
                    PullEvent{issue.author, L"opened this", issue.created, issue.body});
    return comments;
}

Json NewIssueBody(const NewIssue& issue, const IssueFields& fields, ForgeKind kind) {
    Json body     = Json::object();
    body["title"] = JsonWide(issue.title);
    body["body"]  = JsonWide(issue.body);
    if (!issue.fields.labels.empty()) {
        body["labels"] = kind == ForgeKind::GitHub
                             ? WideArray(issue.fields.labels)
                             : LabelIds(issue.fields.labels, fields);
    }
    if (!issue.fields.assignees.empty())
        body["assignees"] = WideArray(issue.fields.assignees);
    if (issue.fields.milestone > 0) body["milestone"] = issue.fields.milestone;
    return body;
}

Json IssueEditBody(const IssueEdit& edit, ForgeKind kind) {
    Json body         = Json::object();
    body["assignees"] = WideArray(edit.assignees);
    if (kind == ForgeKind::GitHub) {
        body["labels"]    = WideArray(edit.labels);
        body["milestone"] = edit.milestone > 0 ? Json(edit.milestone) : Json();
    } else {
        body["milestone"] = edit.milestone;
    }
    return body;
}

Json IssueLabelsBody(const std::vector<std::wstring>& labels, const IssueFields& fields,
                     ForgeKind kind) {
    Json body      = Json::object();
    body["labels"] = kind == ForgeKind::GitHub ? WideArray(labels)
                                               : LabelIds(labels, fields);
    return body;
}

std::wstring IssueBranchName(const Issue& issue) {
    std::wstring slug;
    for (wchar_t c : issue.title) {
        if (c < 0x80 && std::iswalnum(c)) {
            slug.push_back(static_cast<wchar_t>(std::towlower(c)));
        } else if (!slug.empty() && slug.back() != L'-') {
            slug.push_back(L'-');
        }
        if (slug.size() >= kMaxSlug) break;
    }
    while (!slug.empty() && slug.back() == L'-') slug.pop_back();
    const std::wstring number = std::to_wstring(issue.number);
    return slug.empty() ? L"issue-" + number : number + L"-" + slug;
}

std::optional<IssueRef> IssueRefAt(std::wstring_view text, size_t caret) {
    caret = std::min(caret, text.size());
    if ((caret == text.size() || Delimiter(text[caret])) && caret > 0 &&
        !Delimiter(text[caret - 1])) {
        --caret;
    }
    if (caret >= text.size() || Delimiter(text[caret])) return std::nullopt;
    size_t start = caret;
    while (start > 0 && !Delimiter(text[start - 1])) --start;
    size_t end = caret;
    while (end < text.size() && !Delimiter(text[end])) ++end;
    std::wstring_view token = text.substr(start, end - start);
    while (!token.empty() &&
           std::wstring_view(L".:;!?").find(token.back()) != std::wstring_view::npos) {
        token.remove_suffix(1);
    }

    if (token.starts_with(L"https://") || token.starts_with(L"http://")) {
        IssueRef ref;
        ref.url = std::wstring(token);
        for (std::wstring_view marker : {L"/issues/", L"/pull/", L"/pulls/"}) {
            const size_t at = token.rfind(marker);
            if (at == token.npos) continue;
            std::wstring_view rest = token.substr(at + marker.size());
            rest                   = rest.substr(0, rest.find_first_of(L"/#?"));
            if (const auto n = Digits(rest)) {
                ref.number = *n;
                break;
            }
        }
        return ref;
    }
    const size_t hash = token.rfind(L'#');
    if (hash == token.npos) return std::nullopt;
    const std::optional<std::int64_t> number = Digits(token.substr(hash + 1));
    if (!number) return std::nullopt;
    IssueRef ref;
    ref.number                    = *number;
    const std::wstring_view owner = token.substr(0, hash);
    if (owner.empty()) return ref;
    const size_t slash = owner.find(L'/');
    if (slash == owner.npos || slash == 0 || slash + 1 == owner.size() ||
        owner.find(L'/', slash + 1) != owner.npos) {
        return std::nullopt;
    }
    ref.ownerRepo = std::wstring(owner);
    return ref;
}

bool IsLocalIssueRef(const IssueRef& ref, const RemoteRepo& repo) {
    if (ref.number <= 0) return false;
    if (!ref.url.empty()) {
        const std::wstring base = Lowered(repo.WebUrl()) + L"/";
        return Lowered(ref.url).starts_with(base);
    }
    return ref.ownerRepo.empty() ||
           Lowered(ref.ownerRepo) == Lowered(repo.owner + L"/" + repo.name);
}

std::wstring IssueRefUrl(const IssueRef& ref, const RemoteRepo& repo) {
    if (!ref.url.empty()) return ref.url;
    const std::wstring path = ref.ownerRepo.empty() ? repo.owner + L"/" + repo.name
                                                    : ref.ownerRepo;
    return repo.webBase + L"/" + path + L"/issues/" + std::to_wstring(ref.number);
}

GitResult<std::vector<Issue>> ListIssues(const ForgeClient& client, PullFilter filter,
                                         ProcessCanceller* cancel, bool withPulls) {
    const wchar_t*     state = filter == PullFilter::Open     ? L"open"
                               : filter == PullFilter::Closed ? L"closed"
                                                              : L"all";
    const ForgeKind    kind  = client.Target().kind;
    const std::wstring extra = kind == ForgeKind::GitHub ? L"&sort=updated&direction=desc"
                               : withPulls               ? L""
                                                         : L"&type=issues";
    GitResult<std::vector<Json>> items = Pages(
        client, L"/issues?state=" + std::wstring(state) + extra, cancel, 10);
    if (!items) return std::unexpected(items.error());
    std::vector<Issue> issues;
    for (const Json& item : *items) {
        Issue issue = ParseIssue(item, kind);
        if (withPulls || !issue.isPull) issues.push_back(std::move(issue));
    }
    return issues;
}

GitResult<Issue> LoadIssue(const ForgeClient& client, std::int64_t number,
                           ProcessCanceller* cancel) {
    GitResult<Json> json = client.GetJson(client.RepoApiUrl(IssuePath(number)), cancel);
    if (!json) return std::unexpected(json.error());
    return ParseIssue(*json, client.Target().kind);
}

GitResult<std::vector<PullEvent>> LoadIssueConversation(const ForgeClient& client,
                                                        const Issue&       issue,
                                                        ProcessCanceller*  cancel) {
    GitResult<std::vector<Json>> comments = Pages(
        client, IssuePath(issue.number, L"/comments"), cancel);
    if (!comments) return std::unexpected(comments.error());
    return IssueConversation(issue, ParseComments(Json(*comments)));
}

GitResult<IssueFields> LoadIssueFields(const ForgeClient& client,
                                       ProcessCanceller*  cancel) {
    IssueFields                  fields;
    GitResult<std::vector<Json>> labels = Pages(client, L"/labels", cancel, 5);
    if (!labels) return std::unexpected(labels.error());
    fields.labels                           = ParseLabels(Json(*labels));
    GitResult<std::vector<Json>> milestones = Pages(client, L"/milestones?state=open",
                                                    cancel, 5);
    if (!milestones) return std::unexpected(milestones.error());
    fields.milestones = ParseMilestones(Json(*milestones), client.Target().kind);
    GitResult<std::vector<Json>> assignees = Pages(client, L"/assignees", cancel, 5);
    if (assignees) fields.assignees = ParseAssignees(Json(*assignees));
    return fields;
}

GitResult<Issue> CreateIssue(const ForgeClient& client, const NewIssue& issue,
                             const IssueFields& fields, ProcessCanceller* cancel) {
    const ForgeKind kind    = client.Target().kind;
    GitResult<Json> created = client.SendJson(L"POST", client.RepoApiUrl(L"/issues"),
                                              NewIssueBody(issue, fields, kind), cancel);
    if (!created) return std::unexpected(created.error());
    return ParseIssue(*created, kind);
}

GitResult<> SetIssueOpen(const ForgeClient& client, std::int64_t number, bool open,
                         ProcessCanceller* cancel) {
    Json body     = Json::object();
    body["state"] = open ? "open" : "closed";
    return Ignore(
        client.SendJson(L"PATCH", client.RepoApiUrl(IssuePath(number)), body, cancel));
}

GitResult<> UpdateIssue(const ForgeClient& client, std::int64_t number,
                        const IssueEdit& edit, const IssueFields& fields,
                        ProcessCanceller* cancel) {
    const ForgeKind kind = client.Target().kind;
    if (GitResult<> patched = Ignore(client.SendJson(L"PATCH",
                                                     client.RepoApiUrl(IssuePath(number)),
                                                     IssueEditBody(edit, kind), cancel));
        !patched || kind == ForgeKind::GitHub) {
        return patched;
    }
    return Ignore(client.SendJson(L"PUT",
                                  client.RepoApiUrl(IssuePath(number, L"/labels")),
                                  IssueLabelsBody(edit.labels, fields, kind), cancel));
}

GitResult<std::wstring> CreateIssueBranch(const ForgeTarget*  target,
                                          const std::wstring& name,
                                          const std::wstring& cwd,
                                          ProcessCanceller*   cancel) {
    if (name.empty() || name.starts_with(L'-') ||
        !RunGit({L"check-ref-format", L"--branch", name}, cwd).ok()) {
        return std::unexpected(
            GitError{L"\"" + name + L"\" is not a valid branch name."});
    }
    if (RunGit({L"show-ref", L"--verify", L"--quiet", L"refs/heads/" + name}, cwd).ok()) {
        if (GitResult<> r = Checked(L"git switch", RunGit({L"switch", L"--", name}, cwd));
            !r) {
            return std::unexpected(r.error());
        }
        return name;
    }
    std::wstring start = L"HEAD";
    std::wstring base;
    if (target) {
        if (GitResult<std::wstring> found = DefaultBranch(*target, cwd, cancel)) {
            base = target->remote + L"/" + *found;
        }
    } else if (const std::wstring remote = PreferredRemote(cwd); !remote.empty()) {
        base = GitOutput({L"symbolic-ref", L"--quiet", L"--short",
                          L"refs/remotes/" + remote + L"/HEAD"},
                         cwd);
    }
    if (!base.empty() &&
        RunGit({L"rev-parse", L"--verify", L"--quiet", base + L"^{commit}"}, cwd).ok()) {
        start = base;
    }
    if (GitResult<> r = Checked(
            L"git switch", RunGit({L"switch", L"--no-track", L"-c", name, start}, cwd));
        !r) {
        return std::unexpected(r.error());
    }
    return name;
}

}
