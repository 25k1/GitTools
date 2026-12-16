#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace git_tools {

enum class ForgeKind { GitHub, Gitea };

struct RemoteRepo {
    std::wstring host;
    std::wstring user;
    std::wstring webBase;
    std::wstring owner;
    std::wstring name;

    std::wstring WebUrl() const { return webBase + L"/" + owner + L"/" + name; }
    bool         operator==(const RemoteRepo&) const = default;
};

struct ForgeTarget {
    ForgeKind    kind = ForgeKind::GitHub;
    RemoteRepo   repo;
    std::wstring remote;
};

[[nodiscard]] std::optional<RemoteRepo> ParseRemoteUrl(std::wstring_view url);

[[nodiscard]] std::optional<ForgeKind> KnownForgeKind(std::wstring_view host);

[[nodiscard]] std::optional<ForgeKind> ParseForgeKind(std::wstring_view text);

[[nodiscard]] const wchar_t* ForgeKindName(ForgeKind kind);

[[nodiscard]] std::wstring ApiBase(ForgeKind kind, const RemoteRepo& repo);

[[nodiscard]] std::wstring EncodeUrlPath(std::wstring_view path);

[[nodiscard]] std::wstring EncodeUrlComponent(std::wstring_view text);

[[nodiscard]] std::wstring CommitUrl(ForgeKind kind, const RemoteRepo& repo,
                                     std::wstring_view sha);

[[nodiscard]] std::wstring FileUrl(ForgeKind kind, const RemoteRepo& repo,
                                   std::wstring_view rev, std::wstring_view path,
                                   size_t line);

[[nodiscard]] std::wstring CompareUrl(ForgeKind kind, const RemoteRepo& repo,
                                      std::wstring_view base, std::wstring_view head);

[[nodiscard]] std::wstring NewPullRequestUrl(ForgeKind kind, const RemoteRepo& repo,
                                             std::wstring_view base,
                                             std::wstring_view head);

}
