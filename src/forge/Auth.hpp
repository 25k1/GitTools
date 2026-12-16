#pragma once

#include "forge/Http.hpp"
#include "forge/Remote.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

struct ForgeCredential {
    std::wstring user;
    std::wstring secret;
    std::wstring source;

    bool operator==(const ForgeCredential&) const = default;
};

[[nodiscard]] std::wstring HostKey(const RemoteRepo& repo);

[[nodiscard]] std::string CredentialRequest(const RemoteRepo& repo,
                                            std::wstring_view user);

[[nodiscard]] std::optional<ForgeCredential> ParseCredentialReply(std::string_view reply);

[[nodiscard]] std::wstring ForgeAccount(const RemoteRepo& repo, const std::wstring& cwd);

[[nodiscard]] std::optional<ForgeCredential> FindHostCredential(const RemoteRepo&   repo,
                                                                const std::wstring& cwd);

[[nodiscard]] std::optional<ForgeCredential> FindForgeCredential(ForgeKind           kind,
                                                                 const RemoteRepo&   repo,
                                                                 const std::wstring& cwd);

[[nodiscard]] HttpHeaders AuthHeaders(ForgeKind kind, const ForgeCredential& credential);

struct TeaLogin {
    std::wstring url;
    std::wstring user;
    std::wstring token;
};

[[nodiscard]] std::vector<TeaLogin> ParseTeaLogins(std::string_view yaml);

[[nodiscard]] std::optional<std::wstring> TeaToken(const RemoteRepo& repo);

[[nodiscard]] std::optional<std::wstring> GhToken(const RemoteRepo&   repo,
                                                  const std::wstring& user);

[[nodiscard]] std::wstring TokenPageUrl(ForgeKind kind, const RemoteRepo& repo);

[[nodiscard]] std::vector<std::wstring> ForgeAccounts(const RemoteRepo& repo);

[[nodiscard]] GitResult<> RememberForgeAccount(const RemoteRepo&   repo,
                                               const std::wstring& user,
                                               const std::wstring& cwd, bool forThisRepo);

[[nodiscard]] GitResult<> StoreForgeCredential(const RemoteRepo&   repo,
                                               const std::wstring& user,
                                               const std::wstring& secret,
                                               const std::wstring& cwd);

}
