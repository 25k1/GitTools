#pragma once

#include "forge/Http.hpp"
#include "forge/Remote.hpp"

#include <optional>
#include <string>
#include <string_view>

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

[[nodiscard]] std::optional<ForgeCredential> FindForgeCredential(ForgeKind           kind,
                                                                 const RemoteRepo&   repo,
                                                                 const std::wstring& cwd);

[[nodiscard]] HttpHeaders AuthHeaders(ForgeKind kind, const ForgeCredential& credential);

}
