#include "forge/Reviews.hpp"

#include "forge/Dates.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <tuple>
#include <utility>

namespace git_tools {

namespace {

constexpr size_t kMaxThreadPages = 10;

constexpr char kThreadsQuery[] =
    "query($owner:String!,$name:String!,$number:Int!,$after:String){"
    "repository(owner:$owner,name:$name){pullRequest(number:$number){"
    "reviewThreads(first:100,after:$after){pageInfo{hasNextPage endCursor}"
    "nodes{id isResolved isOutdated path line originalLine startLine originalStartLine "
    "diffSide viewerCanResolve viewerCanUnresolve "
    "comments(first:100){nodes{databaseId author{login} body createdAt state}}}}}}}";

constexpr char kResolveMutation[] =
    "mutation($id:ID!){resolveReviewThread(input:{threadId:$id}){thread{id}}}";

constexpr char kUnresolveMutation[] =
    "mutation($id:ID!){unresolveReviewThread(input:{threadId:$id}){thread{id}}}";

std::int64_t JsonTime(const Json& object, std::string_view key) {
    return ParseIsoTime(JsonString(object, key)).value_or(0);
}

int JsonLine(const Json& object, std::string_view key) {
    return static_cast<int>(
        std::clamp<std::int64_t>(JsonInt(object, key).value_or(0), 0, 1 << 30));
}

std::wstring PullPath(std::int64_t number, std::wstring_view rest = {}) {
    return L"/pulls/" + std::to_wstring(number) + std::wstring(rest);
}

GitResult<> Ignore(GitResult<Json> result) {
    if (!result) return std::unexpected(result.error());
    return {};
}

GitResult<Json> GraphQL(const ForgeClient& client, const char* query, Json variables,
                        ProcessCanceller* cancel) {
    Json body            = Json::object();
    body["query"]        = query;
    body["variables"]    = std::move(variables);
    GitResult<Json> json = client.SendJson(L"POST", client.ApiUrl(L"/graphql"), body,
                                           cancel);
    if (!json) return json;
    const Json& errors = JsonMember(*json, "errors");
    if (errors.is_array() && !errors.empty()) {
        std::wstring message;
        for (const Json& error : errors) {
            if (!message.empty()) message += L" ";
            message += JsonString(error, "message");
        }
        return std::unexpected(GitError{L"GitHub refused the request: " + message});
    }
    return JsonMember(*json, "data");
}

std::vector<std::string_view> ByteLines(std::string_view text) {
    std::vector<std::string_view> lines;
    size_t                        at = 0;
    while (at < text.size()) {
        const size_t eol  = text.find('\n', at);
        const size_t next = eol == text.npos ? text.size() : eol + 1;
        lines.push_back(text.substr(at, next - at));
        at = next;
    }
    return lines;
}

std::string_view WithoutEol(std::string_view line) {
    if (line.ends_with('\n')) line.remove_suffix(1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    return line;
}

}

const wchar_t* ReviewEventName(ReviewEvent event) {
    switch (event) {
        case ReviewEvent::Approve:        return L"Approve";
        case ReviewEvent::RequestChanges: return L"Request changes";
        case ReviewEvent::Comment:        break;
    }
    return L"Comment";
}

std::vector<ReviewThread> ParseGitHubThreads(const Json& connection) {
    std::vector<ReviewThread> threads;
    const Json&               nodes = JsonMember(connection, "nodes");
    if (!nodes.is_array()) return threads;
    for (const Json& node : nodes) {
        ReviewThread thread;
        thread.id        = JsonString(node, "id");
        thread.path      = JsonString(node, "path");
        thread.side      = JsonString(node, "diffSide") == L"LEFT" ? DiffSide::Old
                                                                   : DiffSide::New;
        thread.resolved  = JsonBool(node, "isResolved");
        thread.outdated  = JsonBool(node, "isOutdated");
        thread.line      = JsonLine(node, "line");
        thread.startLine = JsonLine(node, "startLine");
        if (thread.line == 0) {
            thread.line      = JsonLine(node, "originalLine");
            thread.startLine = JsonLine(node, "originalStartLine");
            thread.outdated  = true;
        }
        thread.canResolve = JsonBool(
            node, thread.resolved ? "viewerCanUnresolve" : "viewerCanResolve");
        const Json& comments = JsonMember(JsonMember(node, "comments"), "nodes");
        if (comments.is_array()) {
            for (const Json& item : comments) {
                ReviewComment comment;
                comment.id      = JsonInt(item, "databaseId").value_or(0);
                comment.author  = JsonString(JsonMember(item, "author"), "login");
                comment.body    = JsonString(item, "body");
                comment.created = JsonTime(item, "createdAt");
                comment.pending = JsonString(item, "state") == L"PENDING";
                thread.comments.push_back(std::move(comment));
            }
        }
        if (!thread.id.empty() && !thread.comments.empty())
            threads.push_back(std::move(thread));
    }
    return threads;
}

std::vector<ReviewThread> ParseGiteaComments(const std::vector<Json>& comments,
                                             const std::vector<bool>& pending) {
    std::vector<ReviewThread>                            threads;
    std::map<std::tuple<std::wstring, int, int>, size_t> index;
    for (size_t i = 0; i < comments.size(); ++i) {
        const Json&    item    = comments[i];
        const int      newLine = JsonLine(item, "position");
        const int      oldLine = JsonLine(item, "original_position");
        const DiffSide side = newLine > 0 || oldLine == 0 ? DiffSide::New : DiffSide::Old;
        const int      line = side == DiffSide::New ? newLine : oldLine;
        const std::wstring path = JsonString(item, "path");
        const auto         key  = std::tuple(path, side == DiffSide::New ? 1 : 0, line);
        auto [it, added]        = index.try_emplace(key, threads.size());
        if (added) {
            ReviewThread thread;
            thread.path = path;
            thread.side = side;
            thread.line = line;
            threads.push_back(std::move(thread));
        }
        ReviewThread& thread = threads[it->second];
        ReviewComment comment;
        comment.id      = JsonInt(item, "id").value_or(0);
        comment.author  = JsonString(JsonMember(item, "user"), "login");
        comment.body    = JsonString(item, "body");
        comment.created = JsonTime(item, "created_at");
        comment.pending = i < pending.size() && pending[i];
        if (JsonMember(item, "resolver").is_object()) thread.resolved = true;
        thread.comments.push_back(std::move(comment));
    }
    for (ReviewThread& thread : threads) {
        std::ranges::stable_sort(thread.comments, {}, &ReviewComment::created);
        thread.id = std::to_wstring(thread.comments.front().id);
    }
    return threads;
}

Json ReviewBody(ReviewEvent event, const std::wstring& body,
                const std::vector<DraftComment>& drafts, const std::wstring& headSha,
                ForgeKind kind) {
    const bool github = kind == ForgeKind::GitHub;
    Json       out    = Json::object();
    if (!headSha.empty()) out["commit_id"] = JsonWide(headSha);
    out["body"] = JsonWide(body);
    switch (event) {
        case ReviewEvent::Approve:        out["event"] = github ? "APPROVE" : "APPROVED"; break;
        case ReviewEvent::RequestChanges: out["event"] = "REQUEST_CHANGES"; break;
        case ReviewEvent::Comment:        out["event"] = "COMMENT"; break;
    }
    Json comments = Json::array();
    for (const DraftComment& draft : drafts) {
        Json comment    = Json::object();
        comment["path"] = JsonWide(draft.path);
        comment["body"] = JsonWide(draft.body);
        if (github) {
            comment["line"] = draft.line;
            comment["side"] = draft.side == DiffSide::Old ? "LEFT" : "RIGHT";
        } else {
            comment["new_position"] = draft.side == DiffSide::New ? draft.line : 0;
            comment["old_position"] = draft.side == DiffSide::Old ? draft.line : 0;
        }
        comments.push_back(std::move(comment));
    }
    out["comments"] = std::move(comments);
    return out;
}

Json LineCommentBody(const DraftComment& draft, const std::wstring& headSha) {
    Json out         = Json::object();
    out["body"]      = JsonWide(draft.body);
    out["commit_id"] = JsonWide(headSha);
    out["path"]      = JsonWide(draft.path);
    out["line"]      = draft.line;
    out["side"]      = draft.side == DiffSide::Old ? "LEFT" : "RIGHT";
    return out;
}

std::wstring SuggestionBody(const std::wstring& comment,
                            const std::wstring& replacement) {
    const std::wstring lead = Trim(comment);
    std::wstring       code = replacement;
    std::erase(code, L'\r');
    while (code.ends_with(L'\n')) code.pop_back();
    return (lead.empty() ? L"" : lead + L"\n\n") + L"```suggestion\n" + code +
           (code.empty() ? L"" : L"\n") + L"```";
}

std::optional<std::wstring> FindSuggestion(std::wstring_view body) {
    std::vector<std::wstring> lines;
    for (const std::wstring& line : Split(body, L'\n')) {
        lines.push_back(line.ends_with(L'\r') ? line.substr(0, line.size() - 1) : line);
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        if (Trim(lines[i]) != L"```suggestion") continue;
        std::wstring code;
        for (size_t j = i + 1; j < lines.size(); ++j) {
            if (Trim(lines[j]).starts_with(L"```")) return code;
            if (j > i + 1) code += L'\n';
            code += lines[j];
        }
        return std::nullopt;
    }
    return std::nullopt;
}

GitResult<std::string> ReplaceLines(std::string_view text, int startLine, int endLine,
                                    std::string_view expected,
                                    std::string_view replacement) {
    const std::vector<std::string_view> lines = ByteLines(text);
    const std::vector<std::string_view> head  = ByteLines(expected);
    if (startLine < 1 || endLine < startLine) {
        return std::unexpected(GitError{L"The suggestion has no lines to replace."});
    }
    const size_t first = static_cast<size_t>(startLine) - 1;
    const size_t last  = static_cast<size_t>(endLine);
    if (last > lines.size() || last > head.size()) {
        return std::unexpected(
            GitError{L"The file is shorter than the suggestion expects."});
    }
    for (size_t i = first; i < last; ++i) {
        if (WithoutEol(lines[i]) != WithoutEol(head[i])) {
            return std::unexpected(GitError{
                L"The lines have changed since the pull request's head commit."});
        }
    }
    const bool crlf = lines[last - 1].ends_with("\r\n") ||
                      (!lines[last - 1].ends_with('\n') &&
                       text.find("\r\n") != text.npos);
    const std::string eol = crlf ? "\r\n" : "\n";
    std::string       out;
    for (size_t i = 0; i < first; ++i) out += lines[i];
    std::string code(replacement);
    std::erase(code, '\r');
    for (std::string_view line : ByteLines(code)) {
        out += WithoutEol(line);
        out += eol;
    }
    if (last == lines.size() && !lines[last - 1].ends_with('\n') && !code.empty()) {
        out.resize(out.size() - eol.size());
    }
    for (size_t i = last; i < lines.size(); ++i) out += lines[i];
    return out;
}

Json DraftsJson(const std::vector<DraftComment>& drafts) {
    Json out = Json::array();
    for (const DraftComment& draft : drafts) {
        Json item    = Json::object();
        item["path"] = JsonWide(draft.path);
        item["side"] = draft.side == DiffSide::Old ? "old" : "new";
        item["line"] = draft.line;
        item["body"] = JsonWide(draft.body);
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<DraftComment> ParseDrafts(const Json& json) {
    std::vector<DraftComment> drafts;
    if (!json.is_array()) return drafts;
    for (const Json& item : json) {
        DraftComment draft;
        draft.path = JsonString(item, "path");
        draft.side = JsonString(item, "side") == L"old" ? DiffSide::Old : DiffSide::New;
        draft.line = JsonLine(item, "line");
        draft.body = JsonString(item, "body");
        if (!draft.path.empty() && draft.line > 0) drafts.push_back(std::move(draft));
    }
    return drafts;
}

GitResult<std::vector<ReviewThread>> LoadReviewThreads(const ForgeClient& client,
                                                       std::int64_t       number,
                                                       ProcessCanceller*  cancel) {
    if (client.Target().kind == ForgeKind::GitHub) {
        std::vector<ReviewThread> threads;
        Json                      variables = Json::object();
        variables["owner"]                  = JsonWide(client.Target().repo.owner);
        variables["name"]                   = JsonWide(client.Target().repo.name);
        variables["number"]                 = number;
        variables["after"]                  = nullptr;
        for (size_t page = 0; page < kMaxThreadPages; ++page) {
            GitResult<Json> data = GraphQL(client, kThreadsQuery, variables, cancel);
            if (!data) return std::unexpected(data.error());
            const Json& connection = JsonMember(
                JsonMember(JsonMember(*data, "repository"), "pullRequest"),
                "reviewThreads");
            std::ranges::move(ParseGitHubThreads(connection),
                              std::back_inserter(threads));
            const Json& info = JsonMember(connection, "pageInfo");
            if (!JsonBool(info, "hasNextPage")) break;
            variables["after"] = JsonMember(info, "endCursor");
        }
        return threads;
    }
    GitResult<std::vector<Json>> reviews = client.GetPages(
        client.RepoApiUrl(PullPath(number, L"/reviews")) + L"?" + client.PageQuery(),
        cancel);
    if (!reviews) return std::unexpected(reviews.error());
    std::vector<Json> comments;
    std::vector<bool> pending;
    for (const Json& review : *reviews) {
        const std::optional<std::int64_t> id = JsonInt(review, "id");
        if (!id || JsonInt(review, "comments_count").value_or(1) == 0) continue;
        GitResult<Json> list = client.GetJson(
            client.RepoApiUrl(
                PullPath(number, L"/reviews/" + std::to_wstring(*id) + L"/comments")),
            cancel);
        if (!list) return std::unexpected(list.error());
        if (!list->is_array()) continue;
        const bool draft = JsonString(review, "state") == L"PENDING";
        for (const Json& comment : *list) {
            comments.push_back(comment);
            pending.push_back(draft);
        }
    }
    return ParseGiteaComments(comments, pending);
}

GitResult<> SubmitReview(const ForgeClient& client, std::int64_t number,
                         const std::wstring& headSha, ReviewEvent event,
                         const std::wstring&              body,
                         const std::vector<DraftComment>& drafts,
                         ProcessCanceller*                cancel) {
    return Ignore(client.SendJson(
        L"POST", client.RepoApiUrl(PullPath(number, L"/reviews")),
        ReviewBody(event, body, drafts, headSha, client.Target().kind), cancel));
}

GitResult<> CommentOnLine(const ForgeClient& client, std::int64_t number,
                          const std::wstring& headSha, const DraftComment& draft,
                          ProcessCanceller* cancel) {
    if (client.Target().kind != ForgeKind::GitHub) {
        return SubmitReview(client, number, headSha, ReviewEvent::Comment, {}, {draft},
                            cancel);
    }
    return Ignore(client.SendJson(L"POST",
                                  client.RepoApiUrl(PullPath(number, L"/comments")),
                                  LineCommentBody(draft, headSha), cancel));
}

GitResult<> ReplyToThread(const ForgeClient& client, std::int64_t number,
                          const std::wstring& headSha, const ReviewThread& thread,
                          const std::wstring& body, ProcessCanceller* cancel) {
    if (client.Target().kind != ForgeKind::GitHub) {
        return CommentOnLine(client, number, headSha,
                             {thread.path, thread.side, thread.line, body}, cancel);
    }
    if (thread.comments.empty() || thread.comments.front().id <= 0) {
        return std::unexpected(GitError{L"The thread has no comment to reply to."});
    }
    Json request    = Json::object();
    request["body"] = JsonWide(body);
    return Ignore(client.SendJson(
        L"POST",
        client.RepoApiUrl(PullPath(
            number,
            L"/comments/" + std::to_wstring(thread.comments.front().id) + L"/replies")),
        request, cancel));
}

bool CanResolveThreads(ForgeKind kind) {
    return kind == ForgeKind::GitHub;
}

GitResult<> SetThreadResolved(const ForgeClient& client, const ReviewThread& thread,
                              bool resolved, ProcessCanceller* cancel) {
    if (!CanResolveThreads(client.Target().kind)) {
        return std::unexpected(
            GitError{L"Gitea's API cannot resolve conversations. Use the web page."});
    }
    Json variables  = Json::object();
    variables["id"] = JsonWide(thread.id);
    return Ignore(GraphQL(client, resolved ? kResolveMutation : kUnresolveMutation,
                          std::move(variables), cancel));
}

GitResult<> ApplySuggestion(const ReviewThread& thread, const std::wstring& headSha,
                            const std::wstring& workTree) {
    std::optional<std::wstring> code;
    for (auto it = thread.comments.rbegin(); it != thread.comments.rend() && !code;
         ++it) {
        code = FindSuggestion(it->body);
    }
    if (!code) return std::unexpected(GitError{L"The thread has no suggestion."});
    if (thread.side != DiffSide::New || thread.line <= 0 || thread.outdated) {
        return std::unexpected(
            GitError{L"Only a suggestion on the current new lines can be applied."});
    }
    const ProcessResult head = RunGit({L"show", headSha + L":" + thread.path}, workTree);
    if (!head.ok()) {
        return std::unexpected(
            GitError{L"The pull request's head commit is not in this "
                     L"repository. Check out the pull request first."});
    }
    const std::wstring path = (std::filesystem::path(workTree) / thread.path).wstring();
    std::error_code    error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return std::unexpected(GitError{thread.path + L" is not in the working tree."});
    }
    GitResult<std::string> changed = ReplaceLines(
        ReadFileBytes(path), thread.startLine > 0 ? thread.startLine : thread.line,
        thread.line, head.stdoutText, WideToUtf8(*code));
    if (!changed) return std::unexpected(changed.error());
    if (!WriteFileBytes(path, *changed)) {
        return std::unexpected(GitError{L"Failed to write " + thread.path + L"."});
    }
    return {};
}

}
