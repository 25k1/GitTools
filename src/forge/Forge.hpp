#pragma once

#include "forge/Auth.hpp"
#include "forge/Http.hpp"
#include "forge/Json.hpp"
#include "forge/Remote.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

[[nodiscard]] std::wstring PreferredRemote(const std::wstring& cwd);

[[nodiscard]] GitResult<RemoteRepo> RemoteRepoOf(const std::wstring& remote,
                                                 const std::wstring& cwd);

[[nodiscard]] std::wstring HttpProxyFor(const std::wstring& url, const std::wstring& cwd);

[[nodiscard]] GitResult<ForgeKind> ResolveForgeKind(const RemoteRepo&   repo,
                                                    const std::wstring& cwd,
                                                    ProcessCanceller*   cancel);

[[nodiscard]] GitResult<ForgeTarget> FindForge(const std::wstring& cwd,
                                               ProcessCanceller*   cancel,
                                               const std::wstring& remote = {});

[[nodiscard]] std::wstring ForgeErrorMessage(const HttpResponse& response,
                                             std::wstring_view   host);

[[nodiscard]] GitResult<std::wstring> DefaultBranch(const ForgeTarget&  target,
                                                    const std::wstring& cwd,
                                                    ProcessCanceller*   cancel);

[[nodiscard]] GitResult<std::wstring> VerifyForgeToken(const ForgeTarget&  target,
                                                       const std::wstring& token,
                                                       const std::wstring& cwd,
                                                       ProcessCanceller*   cancel);

class ForgeClient {
public:
    ForgeClient(ForgeTarget target, std::optional<ForgeCredential> credential,
                std::wstring proxy);

    [[nodiscard]] static GitResult<ForgeClient> Connect(const std::wstring& cwd,
                                                        ProcessCanceller*   cancel);
    [[nodiscard]] static ForgeClient For(ForgeTarget target, const std::wstring& cwd);

    [[nodiscard]] const ForgeTarget& Target() const { return target_; }
    [[nodiscard]] ForgeClient        WithCredential(ForgeCredential credential) const {
        return ForgeClient(target_, std::move(credential), proxy_);
    }
    [[nodiscard]] bool         HasCredential() const { return credential_.has_value(); }
    [[nodiscard]] std::wstring ApiUrl(std::wstring_view path) const;
    [[nodiscard]] std::wstring RepoApiUrl(std::wstring_view path) const;

    [[nodiscard]] HttpRequest Request(std::wstring method, std::wstring url,
                                      std::string body = {}) const;

    [[nodiscard]] GitResult<HttpResponse> Send(const HttpRequest& request,
                                               ProcessCanceller*  cancel) const;

    [[nodiscard]] GitResult<Json> GetJson(const std::wstring& url,
                                          ProcessCanceller*   cancel) const;

    [[nodiscard]] GitResult<std::vector<Json>> GetPages(std::wstring      url,
                                                        ProcessCanceller* cancel,
                                                        size_t maxPages = 20) const;

    [[nodiscard]] GitResult<Json> SendJson(std::wstring method, std::wstring url,
                                           const Json&       body,
                                           ProcessCanceller* cancel) const;

    [[nodiscard]] GitResult<std::string> GetText(std::wstring url, std::string accept,
                                                 ProcessCanceller* cancel) const;

    [[nodiscard]] std::wstring PageQuery() const;

private:
    ForgeTarget                    target_;
    std::optional<ForgeCredential> credential_;
    std::wstring                   proxy_;
};

}
