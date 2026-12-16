#include "forge/Forge.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr int kProbeTimeoutSeconds = 10;

std::wstring ForgeKey(const RemoteRepo& repo) {
    return HostKey(repo) + L".forge";
}

}

std::wstring PreferredRemote(const std::wstring& cwd) {
    const std::wstring branch = GitOutput(
        {L"symbolic-ref", L"--quiet", L"--short", L"HEAD"}, cwd);
    if (!branch.empty()) {
        const std::wstring remote = GitOutput(
            {L"config", L"--get", L"branch." + branch + L".remote"}, cwd);
        if (!remote.empty() && remote != L".") return remote;
    }
    const std::vector<std::wstring> remotes = SplitLines(GitOutput({L"remote"}, cwd));
    for (const std::wstring& remote : remotes) {
        if (remote == L"origin") return remote;
    }
    return remotes.empty() ? std::wstring() : remotes.front();
}

GitResult<RemoteRepo> RemoteRepoOf(const std::wstring& remote, const std::wstring& cwd) {
    if (remote.empty()) {
        return std::unexpected(GitError{L"This repository has no remotes."});
    }
    const std::wstring url = GitOutput({L"remote", L"get-url", L"--", remote}, cwd);
    if (std::optional<RemoteRepo> repo = ParseRemoteUrl(url)) return std::move(*repo);
    return std::unexpected(GitError{L"The remote " + remote + L" (" + url +
                                    L") is not the address of a hosted repository."});
}

std::wstring HttpProxyFor(const std::wstring& url, const std::wstring& cwd) {
    return GitOutput({L"config", L"--get-urlmatch", L"http.proxy", url}, cwd);
}

GitResult<ForgeKind> ResolveForgeKind(const RemoteRepo& repo, const std::wstring& cwd,
                                      ProcessCanceller* cancel) {
    if (const std::optional<ForgeKind> configured = ParseForgeKind(
            ConfigGet(ForgeKey(repo)))) {
        return *configured;
    }
    if (const std::optional<ForgeKind> known = KnownForgeKind(repo.host)) return *known;

    HttpRequest probe;
    probe.url            = repo.webBase + L"/api/v1/version";
    probe.proxy          = HttpProxyFor(probe.url, cwd);
    probe.timeoutSeconds = kProbeTimeoutSeconds;
    probe.headers        = {
        {"Accept", "application/json"}
    };
    GitResult<HttpResponse> response = HttpSend(probe, cancel);
    if (!response) return std::unexpected(response.error());
    if (response->Ok()) {
        const std::optional<Json> body = ParseJson(response->body);
        if (body && !JsonString(*body, "version").empty()) {
            (void)ConfigSet(ForgeKey(repo), ForgeKindName(ForgeKind::Gitea));
            return ForgeKind::Gitea;
        }
    }
    return std::unexpected(
        GitError{repo.host +
                 L" does not look like a GitHub or Gitea server. If it "
                 L"is one, set gittools." +
                 ForgeKey(repo) + L" to github or gitea."});
}

GitResult<ForgeTarget> FindForge(const std::wstring& cwd, ProcessCanceller* cancel,
                                 const std::wstring& remote) {
    ForgeTarget target;
    target.remote              = remote.empty() ? PreferredRemote(cwd) : remote;
    GitResult<RemoteRepo> repo = RemoteRepoOf(target.remote, cwd);
    if (!repo) return std::unexpected(repo.error());
    target.repo               = std::move(*repo);
    GitResult<ForgeKind> kind = ResolveForgeKind(target.repo, cwd, cancel);
    if (!kind) return std::unexpected(kind.error());
    target.kind = *kind;
    return target;
}

GitResult<std::wstring> DefaultBranch(const ForgeTarget& target, const std::wstring& cwd,
                                      ProcessCanceller* cancel) {
    const std::wstring prefix = target.remote + L"/";
    const std::wstring head   = GitOutput({L"symbolic-ref", L"--quiet", L"--short",
                                           L"refs/remotes/" + target.remote + L"/HEAD"},
                                          cwd);
    if (head.starts_with(prefix) && head.size() > prefix.size()) {
        return head.substr(prefix.size());
    }
    const ForgeClient client = ForgeClient::For(target, cwd);
    GitResult<Json>   repo   = client.GetJson(client.RepoApiUrl(L""), cancel);
    if (!repo) return std::unexpected(repo.error());
    std::wstring branch = JsonString(*repo, "default_branch");
    if (branch.empty()) {
        return std::unexpected(GitError{L"Failed to find the default branch of " +
                                        target.repo.WebUrl() + L"."});
    }
    return branch;
}

std::wstring ForgeErrorMessage(const HttpResponse& response, std::wstring_view host) {
    const std::optional<Json> body = ParseJson(response.body);
    const std::wstring message     = body ? JsonString(*body, "message") : std::wstring();
    const std::wstring detail      = message.empty() ? L"" : L" " + message;
    const std::wstring where(host);
    if (response.status == 401) {
        return where + L" did not accept the credentials (HTTP 401)." + detail;
    }
    if ((response.status == 403 || response.status == 429) &&
        response.Header("x-ratelimit-remaining") == "0") {
        return L"The " + where + L" API rate limit was reached. Try again later.";
    }
    if (response.status == 404) {
        return L"Not found on " + where +
               L" (HTTP 404). The repository may be private, or the account may have no "
               L"access to it.";
    }
    return where + L" answered HTTP " + std::to_wstring(response.status) + L"." + detail;
}

ForgeClient::ForgeClient(ForgeTarget target, std::optional<ForgeCredential> credential,
                         std::wstring proxy)
    : target_(std::move(target)),
      credential_(std::move(credential)),
      proxy_(std::move(proxy)) {}

GitResult<ForgeClient> ForgeClient::Connect(const std::wstring& cwd,
                                            ProcessCanceller*   cancel) {
    GitResult<ForgeTarget> target = FindForge(cwd, cancel);
    if (!target) return std::unexpected(target.error());
    return For(std::move(*target), cwd);
}

ForgeClient ForgeClient::For(ForgeTarget target, const std::wstring& cwd) {
    std::optional<ForgeCredential> credential = FindForgeCredential(target.kind,
                                                                    target.repo, cwd);
    std::wstring                   proxy      = HttpProxyFor(target.repo.webBase, cwd);
    return ForgeClient(std::move(target), std::move(credential), std::move(proxy));
}

std::wstring ForgeClient::ApiUrl(std::wstring_view path) const {
    return ApiBase(target_.kind, target_.repo) + std::wstring(path);
}

std::wstring ForgeClient::RepoApiUrl(std::wstring_view path) const {
    return ApiUrl(L"/repos/" + EncodeUrlComponent(target_.repo.owner) + L"/" +
                  EncodeUrlComponent(target_.repo.name) + std::wstring(path));
}

HttpRequest ForgeClient::Request(std::wstring method, std::wstring url,
                                 std::string body) const {
    HttpRequest request;
    request.method = std::move(method);
    request.url    = std::move(url);
    request.body   = std::move(body);
    request.proxy  = proxy_;
    if (target_.kind == ForgeKind::GitHub) {
        request.headers = {
            {"Accept",               "application/vnd.github+json"},
            {"X-GitHub-Api-Version", "2022-11-28"                 },
        };
    } else {
        request.headers = {
            {"Accept", "application/json"}
        };
    }
    request.headers.emplace_back("User-Agent", "gittools");
    if (!request.body.empty())
        request.headers.emplace_back("Content-Type", "application/json");
    if (credential_) {
        for (auto& header : AuthHeaders(target_.kind, *credential_)) {
            request.headers.push_back(std::move(header));
        }
    }
    return request;
}

GitResult<HttpResponse> ForgeClient::Send(const HttpRequest& request,
                                          ProcessCanceller*  cancel) const {
    GitResult<HttpResponse> response = HttpSend(request, cancel);
    if (response && !response->Ok()) {
        return std::unexpected(GitError{ForgeErrorMessage(*response, target_.repo.host)});
    }
    return response;
}

GitResult<Json> ForgeClient::GetJson(const std::wstring& url,
                                     ProcessCanceller*   cancel) const {
    GitResult<HttpResponse> response = Send(Request(L"GET", url), cancel);
    if (!response) return std::unexpected(response.error());
    if (std::optional<Json> body = ParseJson(response->body)) return std::move(*body);
    return std::unexpected(
        GitError{target_.repo.host + L" sent a response that is not JSON."});
}

GitResult<std::vector<Json>> ForgeClient::GetPages(std::wstring      url,
                                                   ProcessCanceller* cancel,
                                                   size_t            maxPages) const {
    std::vector<Json> items;
    for (size_t page = 0; page < maxPages && !url.empty(); ++page) {
        GitResult<HttpResponse> response = Send(Request(L"GET", url), cancel);
        if (!response) return std::unexpected(response.error());
        std::optional<Json> body = ParseJson(response->body);
        if (!body || !body->is_array()) {
            return std::unexpected(GitError{
                target_.repo.host + L" sent a response that is not a JSON list."});
        }
        if (body->empty()) break;
        for (Json& item : *body) items.push_back(std::move(item));
        url = Utf8ToWide(NextPageUrl(response->Header("link")));
    }
    return items;
}

GitResult<Json> ForgeClient::SendJson(std::wstring method, std::wstring url,
                                      const Json& body, ProcessCanceller* cancel) const {
    GitResult<HttpResponse> response = Send(
        Request(std::move(method), std::move(url), DumpJson(body)), cancel);
    if (!response) return std::unexpected(response.error());
    if (response->body.empty()) return Json();
    return ParseJson(response->body).value_or(Json());
}

GitResult<std::string> ForgeClient::GetText(std::wstring url, std::string accept,
                                            ProcessCanceller* cancel) const {
    HttpRequest request = Request(L"GET", std::move(url));
    for (auto& [name, value] : request.headers) {
        if (name == "Accept") value = std::move(accept);
    }
    GitResult<HttpResponse> response = Send(request, cancel);
    if (!response) return std::unexpected(response.error());
    return std::move(response->body);
}

std::wstring ForgeClient::PageQuery() const {
    return target_.kind == ForgeKind::GitHub ? L"per_page=100" : L"limit=50";
}

GitResult<std::wstring> VerifyForgeToken(const ForgeTarget&  target,
                                         const std::wstring& token,
                                         const std::wstring& cwd,
                                         ProcessCanceller*   cancel) {
    const ForgeClient client(target, ForgeCredential{{}, token, L"token"},
                             HttpProxyFor(target.repo.webBase, cwd));
    GitResult<Json>   user = client.GetJson(client.ApiUrl(L"/user"), cancel);
    if (!user) return std::unexpected(user.error());
    std::wstring login = JsonString(*user, "login");
    if (login.empty()) {
        return std::unexpected(
            GitError{target.repo.host + L" did not say whose token it is."});
    }
    return login;
}

}
