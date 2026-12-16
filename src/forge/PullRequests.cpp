#include "forge/PullRequests.hpp"

#include "forge/Dates.hpp"
#include "forge/Markdown.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <utility>

namespace git_tools {

namespace {

std::int64_t JsonTime(const Json& object, std::string_view key) {
    return ParseIsoTime(JsonString(object, key)).value_or(0);
}

std::wstring Login(const Json& object, std::string_view key) {
    return JsonString(JsonMember(object, key), "login");
}

std::wstring Number(std::int64_t number) {
    return std::to_wstring(number);
}

std::wstring PullPath(std::int64_t number, std::wstring_view rest = {}) {
    return L"/pulls/" + Number(number) + std::wstring(rest);
}

std::vector<PullEvent> ParseEvents(const Json& json, bool reviews) {
    std::vector<PullEvent> events;
    if (!json.is_array()) return events;
    for (const Json& item : json) {
        PullEvent event;
        event.author = Login(item, "user");
        event.body   = JsonString(item, "body");
        if (reviews) {
            const std::wstring state = JsonString(item, "state");
            if (state == L"APPROVED") {
                event.action = L"approved";
            } else if (state == L"CHANGES_REQUESTED" || state == L"REQUEST_CHANGES") {
                event.action = L"requested changes";
            } else if (state == L"COMMENTED" || state == L"COMMENT") {
                event.action = L"reviewed";
            } else if (state == L"DISMISSED") {
                event.action = L"review dismissed";
            } else {
                continue;
            }
            event.time = JsonTime(item, "submitted_at");
        } else {
            event.action = L"commented";
            event.time   = JsonTime(item, "created_at");
        }
        events.push_back(std::move(event));
    }
    return events;
}

GitResult<std::vector<Json>> Pages(const ForgeClient& client, std::wstring_view path,
                                   ProcessCanceller* cancel) {
    const wchar_t separator = path.find(L'?') == path.npos ? L'?' : L'&';
    return client.GetPages(client.RepoApiUrl(path) + separator + client.PageQuery(),
                           cancel);
}

bool BranchExists(const std::wstring& name, const std::wstring& cwd) {
    return RunGit({L"show-ref", L"--verify", L"--quiet", L"refs/heads/" + name}, cwd)
        .ok();
}

std::wstring UpstreamOf(const std::wstring& branch, const std::wstring& cwd) {
    return GitOutput({L"rev-parse", L"--abbrev-ref", branch + L"@{upstream}"}, cwd);
}

GitResult<> Git(const wchar_t* what, const std::vector<std::wstring>& args,
                const std::wstring& cwd) {
    return Checked(what, RunGit(args, cwd));
}

GitResult<std::wstring> SwitchExisting(const std::wstring& name, const std::wstring& tip,
                                       const std::wstring& cwd) {
    if (GitResult<> r = Git(L"git switch", {L"switch", L"--", name}, cwd); !r) {
        return std::unexpected(r.error());
    }
    if (GitResult<> r = Git(L"git merge",
                            {L"merge", L"--ff-only", L"--end-of-options", tip}, cwd);
        !r) {
        return std::unexpected(r.error());
    }
    return name;
}

std::wstring ForkRemoteName(const PullRequest& pr) {
    std::wstring name = ToLower(pr.headOwner);
    std::ranges::replace_if(name, [](wchar_t c) { return c == L' ' || c == L'/'; }, L'-');
    return name.empty() ? L"pr-" + Number(pr.number) : name;
}

}

const wchar_t* PullStateText(const PullRequest& pr) {
    switch (pr.state) {
        case PullState::Merged: return L"merged";
        case PullState::Closed: return L"closed";
        case PullState::Open:   return pr.draft ? L"draft" : L"open";
    }
    return L"";
}

const wchar_t* MergeMethodName(MergeMethod method) {
    switch (method) {
        case MergeMethod::Merge:  return L"merge";
        case MergeMethod::Squash: return L"squash";
        case MergeMethod::Rebase: return L"rebase";
    }
    return L"";
}

PullRequest ParsePullRequest(const Json& json, ForgeKind kind) {
    PullRequest pr;
    pr.number = JsonInt(json, "number").value_or(0);
    pr.title  = JsonString(json, "title");
    pr.author = Login(json, "user");
    pr.body   = JsonString(json, "body");
    pr.url    = JsonString(json, "html_url");

    const bool merged = JsonBool(json, "merged") ||
                        !JsonString(json, "merged_at").empty();
    pr.state                                  = merged ? PullState::Merged
                                                : JsonString(json, "state") == L"closed" ? PullState::Closed
                                                                                         : PullState::Open;
    static constexpr std::wstring_view kWip[] = {L"wip:", L"[wip]"};
    pr.draft                                  = JsonBool(json, "draft") ||
               (kind == ForgeKind::Gitea && StartsWithAny(ToLower(pr.title), kWip));

    const Json& head     = JsonMember(json, "head");
    const Json& headRepo = JsonMember(head, "repo");
    const Json& baseRepo = JsonMember(JsonMember(json, "base"), "repo");
    pr.headRef           = JsonString(head, "ref");
    pr.headSha           = JsonString(head, "sha");
    pr.headOwner         = Login(headRepo, "owner");
    pr.headCloneUrl      = JsonString(headRepo, "clone_url");
    pr.baseRef           = JsonString(JsonMember(json, "base"), "ref");
    pr.fromFork          = headRepo.is_null() ||
                  JsonString(headRepo, "full_name") != JsonString(baseRepo, "full_name");
    pr.maintainerCanModify = JsonBool(json, "maintainer_can_modify") ||
                             JsonBool(json, "allow_maintainer_edit");
    pr.created  = JsonTime(json, "created_at");
    pr.updated  = JsonTime(json, "updated_at");
    pr.comments = JsonInt(json, "comments").value_or(-1);
    return pr;
}

std::vector<PullEvent> ParseComments(const Json& json) {
    return ParseEvents(json, false);
}

std::vector<PullEvent> ParseReviews(const Json& json) {
    return ParseEvents(json, true);
}

std::vector<FileChange> ParsePullFiles(const Json& json) {
    std::vector<FileChange> files;
    if (!json.is_array()) return files;
    for (const Json& item : json) {
        FileChange         fc;
        const std::wstring status = JsonString(item, "status");
        fc.kindChar               = status == L"added"                             ? L'A'
                                    : status == L"removed" || status == L"deleted" ? L'D'
                                    : status == L"renamed"                         ? L'R'
                                    : status == L"copied"                          ? L'C'
                                                                                   : L'M';
        fc.kind                   = KindFromChar(fc.kindChar);
        fc.path                   = JsonString(item, "filename");
        if (HasOldPath(fc.kind)) fc.oldPath = JsonString(item, "previous_filename");
        if (const auto added = JsonInt(item, "additions")) {
            fc.insertions = LineCount::Of(static_cast<int>(*added));
        }
        if (const auto removed = JsonInt(item, "deletions")) {
            fc.deletions = LineCount::Of(static_cast<int>(*removed));
        }
        files.push_back(std::move(fc));
    }
    return files;
}

std::vector<MergeMethod> ParseMergeMethods(const Json& repo, ForgeKind kind) {
    const bool               github = kind == ForgeKind::GitHub;
    std::vector<MergeMethod> methods;
    if (JsonBool(repo, github ? "allow_merge_commit" : "allow_merge_commits", true)) {
        methods.push_back(MergeMethod::Merge);
    }
    if (JsonBool(repo, "allow_squash_merge", true))
        methods.push_back(MergeMethod::Squash);
    if (JsonBool(repo, github ? "allow_rebase_merge" : "allow_rebase", true)) {
        methods.push_back(MergeMethod::Rebase);
    }
    if (methods.empty())
        methods = {MergeMethod::Merge, MergeMethod::Squash, MergeMethod::Rebase};
    return methods;
}

std::vector<PullEvent> Conversation(const PullRequest&     pr,
                                    std::vector<PullEvent> comments,
                                    std::vector<PullEvent> reviews) {
    std::vector<PullEvent> events = std::move(comments);
    std::ranges::move(reviews, std::back_inserter(events));
    std::ranges::stable_sort(events, {}, &PullEvent::time);
    events.insert(events.begin(),
                  PullEvent{pr.author, L"opened this", pr.created, pr.body});
    return events;
}

std::wstring FormatConversation(const std::vector<PullEvent>& events,
                                std::vector<size_t>*          starts) {
    std::wstring text;
    for (const PullEvent& event : events) {
        if (!text.empty()) text += L"\n\n";
        if (starts) starts->push_back(text.size());
        const std::wstring when = FormatForgeTime(event.time);
        const std::wstring body = CleanMarkdown(event.body);
        text += (event.author.empty() ? L"Someone" : event.author) + L" " + event.action +
                (when.empty() ? L"" : L", " + when) + (body.empty() ? L"." : L":");
        if (!body.empty()) text += L"\n" + body;
    }
    return text;
}

Json NewPullRequestBody(const NewPullRequest& pr, ForgeKind kind) {
    const bool wip  = pr.draft && kind == ForgeKind::Gitea;
    Json       body = Json::object();
    body["title"]   = JsonWide(wip ? L"WIP: " + pr.title : pr.title);
    body["body"]    = JsonWide(pr.body);
    body["head"]    = JsonWide(pr.head);
    body["base"]    = JsonWide(pr.base);
    if (kind == ForgeKind::GitHub && pr.draft) body["draft"] = true;
    return body;
}

Json MergeBody(MergeMethod method, ForgeKind kind) {
    Json body                                               = Json::object();
    body[kind == ForgeKind::GitHub ? "merge_method" : "Do"] = JsonWide(
        MergeMethodName(method));
    return body;
}

GitResult<std::vector<PullRequest>> ListPullRequests(const ForgeClient& client,
                                                     PullFilter         filter,
                                                     ProcessCanceller*  cancel) {
    const wchar_t*     state = filter == PullFilter::Open     ? L"open"
                               : filter == PullFilter::Closed ? L"closed"
                                                              : L"all";
    const ForgeKind    kind  = client.Target().kind;
    const std::wstring sort  = kind == ForgeKind::GitHub ? L"&sort=updated&direction=desc"
                                                         : L"&sort=recentupdate";
    GitResult<std::vector<Json>> items = Pages(
        client, L"/pulls?state=" + std::wstring(state) + sort, cancel);
    if (!items) return std::unexpected(items.error());
    std::vector<PullRequest> pulls;
    for (const Json& item : *items) pulls.push_back(ParsePullRequest(item, kind));
    return pulls;
}

GitResult<PullRequest> LoadPullRequest(const ForgeClient& client, std::int64_t number,
                                       ProcessCanceller* cancel) {
    GitResult<Json> json = client.GetJson(client.RepoApiUrl(PullPath(number)), cancel);
    if (!json) return std::unexpected(json.error());
    return ParsePullRequest(*json, client.Target().kind);
}

GitResult<std::vector<PullEvent>> LoadConversation(const ForgeClient& client,
                                                   const PullRequest& pr,
                                                   ProcessCanceller*  cancel) {
    GitResult<std::vector<Json>> comments = Pages(
        client, L"/issues/" + Number(pr.number) + L"/comments", cancel);
    if (!comments) return std::unexpected(comments.error());
    GitResult<std::vector<Json>> reviews = Pages(client, PullPath(pr.number, L"/reviews"),
                                                 cancel);
    if (!reviews) return std::unexpected(reviews.error());
    return Conversation(pr, ParseComments(Json(*comments)), ParseReviews(Json(*reviews)));
}

GitResult<std::vector<FileChange>> LoadPullFiles(const ForgeClient& client,
                                                 std::int64_t       number,
                                                 ProcessCanceller*  cancel) {
    GitResult<std::vector<Json>> files = Pages(client, PullPath(number, L"/files"),
                                               cancel);
    if (!files) return std::unexpected(files.error());
    return ParsePullFiles(Json(*files));
}

GitResult<std::wstring> LoadPullDiff(const ForgeClient& client, std::int64_t number,
                                     ProcessCanceller* cancel) {
    const bool             github = client.Target().kind == ForgeKind::GitHub;
    GitResult<std::string> diff   = client.GetText(
        client.RepoApiUrl(PullPath(number, github ? L"" : L".diff")),
        github ? "application/vnd.github.diff" : "text/plain", cancel);
    if (!diff) return std::unexpected(diff.error());
    return Utf8ToWide(*diff);
}

GitResult<std::vector<MergeMethod>> LoadMergeMethods(const ForgeClient& client,
                                                     ProcessCanceller*  cancel) {
    GitResult<Json> repo = client.GetJson(client.RepoApiUrl(L""), cancel);
    if (!repo) return std::unexpected(repo.error());
    return ParseMergeMethods(*repo, client.Target().kind);
}

GitResult<PullRequest> CreatePullRequest(const ForgeClient&    client,
                                         const NewPullRequest& pr,
                                         ProcessCanceller*     cancel) {
    const ForgeKind kind    = client.Target().kind;
    GitResult<Json> created = client.SendJson(L"POST", client.RepoApiUrl(L"/pulls"),
                                              NewPullRequestBody(pr, kind), cancel);
    if (!created) return std::unexpected(created.error());
    PullRequest result = ParsePullRequest(*created, kind);
    if (!pr.reviewers.empty() && result.number > 0) {
        Json reviewers = Json::array();
        for (const std::wstring& name : pr.reviewers) reviewers.push_back(JsonWide(name));
        Json body                 = Json::object();
        body["reviewers"]         = std::move(reviewers);
        GitResult<Json> requested = client.SendJson(
            L"POST", client.RepoApiUrl(PullPath(result.number, L"/requested_reviewers")),
            body, cancel);
        if (!requested) {
            return std::unexpected(GitError{L"Pull request #" + Number(result.number) +
                                            L" was created, but requesting reviewers "
                                            L"failed: " +
                                            requested.error().message});
        }
    }
    return result;
}

GitResult<> MergePullRequest(const ForgeClient& client, std::int64_t number,
                             MergeMethod method, ProcessCanceller* cancel) {
    const ForgeKind kind   = client.Target().kind;
    GitResult<Json> merged = client.SendJson(
        kind == ForgeKind::GitHub ? L"PUT" : L"POST",
        client.RepoApiUrl(PullPath(number, L"/merge")), MergeBody(method, kind), cancel);
    if (!merged) return std::unexpected(merged.error());
    return {};
}

GitResult<> SetPullRequestOpen(const ForgeClient& client, std::int64_t number, bool open,
                               ProcessCanceller* cancel) {
    Json body               = Json::object();
    body["state"]           = open ? "open" : "closed";
    GitResult<Json> changed = client.SendJson(
        L"PATCH", client.RepoApiUrl(PullPath(number)), body, cancel);
    if (!changed) return std::unexpected(changed.error());
    return {};
}

GitResult<> AddPullComment(const ForgeClient& client, std::int64_t number,
                           const std::wstring& text, ProcessCanceller* cancel) {
    Json body             = Json::object();
    body["body"]          = JsonWide(text);
    GitResult<Json> added = client.SendJson(
        L"POST", client.RepoApiUrl(L"/issues/" + Number(number) + L"/comments"), body,
        cancel);
    if (!added) return std::unexpected(added.error());
    return {};
}

GitResult<std::optional<PullRequest>> FindOpenPullForBranch(const ForgeClient&  client,
                                                            const std::wstring& branch,
                                                            ProcessCanceller*   cancel) {
    GitResult<std::vector<PullRequest>> pulls = ListPullRequests(client, PullFilter::Open,
                                                                 cancel);
    if (!pulls) return std::unexpected(pulls.error());
    for (PullRequest& pr : *pulls) {
        if (pr.headRef == branch && !pr.fromFork) return std::optional(std::move(pr));
    }
    return std::optional<PullRequest>();
}

GitResult<std::wstring> CheckoutPullRequest(const ForgeTarget&  target,
                                            const PullRequest&  pr,
                                            const std::wstring& cwd) {
    const std::wstring number    = Number(pr.number);
    const std::wstring head      = pr.headRef.empty() ? L"pr-" + number : pr.headRef;
    const std::wstring alternate = L"pr-" + number + L"-" + head;

    if (!pr.fromFork || (pr.maintainerCanModify && !pr.headCloneUrl.empty())) {
        std::wstring remote = target.remote;
        if (pr.fromFork) {
            remote = ForkRemoteName(pr);
            if (GitOutput({L"remote", L"get-url", L"--", remote}, cwd).empty()) {
                if (GitResult<> r = Git(
                        L"git remote add",
                        {L"remote", L"add", L"--", remote, pr.headCloneUrl}, cwd);
                    !r) {
                    return std::unexpected(r.error());
                }
            }
        }
        if (GitResult<> r = Git(L"git fetch", {L"fetch", L"--", remote, pr.headRef}, cwd);
            !r) {
            return std::unexpected(r.error());
        }
        const std::wstring tracking = remote + L"/" + pr.headRef;
        for (const std::wstring& name : {head, alternate}) {
            if (!BranchExists(name, cwd)) {
                if (GitResult<> r = Git(L"git switch",
                                        {L"switch", L"-c", name, L"--track", tracking},
                                        cwd);
                    !r) {
                    return std::unexpected(r.error());
                }
                return name;
            }
            if (UpstreamOf(name, cwd) == tracking)
                return SwitchExisting(name, tracking, cwd);
        }
        return std::unexpected(GitError{L"Branches " + head + L" and " + alternate +
                                        L" already exist and track something else."});
    }

    if (GitResult<> r = Git(
            L"git fetch",
            {L"fetch", L"--", target.remote, L"refs/pull/" + number + L"/head"}, cwd);
        !r) {
        return std::unexpected(r.error());
    }
    const std::wstring tip  = GitOutput({L"rev-parse", L"FETCH_HEAD"}, cwd);
    const std::wstring name = BranchExists(head, cwd) ? alternate : head;
    if (BranchExists(name, cwd)) return SwitchExisting(name, tip, cwd);
    if (GitResult<> r = Git(L"git switch", {L"switch", L"-c", name, tip}, cwd); !r) {
        return std::unexpected(r.error());
    }
    return name;
}

bool ShouldOfferPullRequest(const std::wstring& cwd, ProcessCanceller* cancel) {
    const std::wstring branch = GitOutput(
        {L"symbolic-ref", L"--quiet", L"--short", L"HEAD"}, cwd);
    if (branch.empty()) return false;
    GitResult<ForgeClient> client = ForgeClient::Connect(cwd, cancel);
    if (!client) return false;
    GitResult<std::wstring> base = DefaultBranch(client->Target(), cwd, cancel);
    if (!base || *base == branch) return false;
    GitResult<std::optional<PullRequest>> found = FindOpenPullForBranch(*client, branch,
                                                                        cancel);
    return found && !found->has_value();
}

}
