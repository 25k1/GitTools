#include "forge/Auth.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include <span>

namespace git_tools {

namespace {

constexpr wchar_t kCredentialSource[] = L"git credential";

std::wstring_view Authority(std::wstring_view webBase, std::wstring_view& scheme) {
    const size_t start = webBase.find(L"://");
    if (start == webBase.npos) {
        scheme = L"https";
        return webBase;
    }
    scheme                 = webBase.substr(0, start);
    std::wstring_view rest = webBase.substr(start + 3);
    return rest.substr(0, rest.find(L'/'));
}

std::optional<ForgeCredential> FromGitCredential(const RemoteRepo&   repo,
                                                 const std::wstring& user,
                                                 const std::wstring& cwd) {
    const std::string request = CredentialRequest(repo, user);
    const ProcessEnv  env     = {
        {L"GIT_TERMINAL_PROMPT", L"0"    },
        {L"GIT_ASKPASS",         L""     },
        {L"SSH_ASKPASS",         L""     },
        {L"GCM_INTERACTIVE",     L"never"},
    };
    const ProcessResult r = RunGitUnlogged({L"-c", L"credential.interactive=false", L"-c",
                                            L"core.askPass=", L"credential", L"fill"},
                                           cwd, &request, &env);
    if (!r.ok()) return std::nullopt;
    return ParseCredentialReply(r.stdoutText);
}

std::optional<ForgeCredential> FromEnvironment(ForgeKind kind) {
    const wchar_t* const github[] = {L"GH_TOKEN", L"GITHUB_TOKEN"};
    const wchar_t* const gitea[]  = {L"GITEA_TOKEN"};
    for (const wchar_t* name : kind == ForgeKind::GitHub
                                   ? std::span<const wchar_t* const>(github)
                                   : std::span<const wchar_t* const>(gitea)) {
        if (std::wstring value = Trim(EnvironmentVariable(name)); !value.empty()) {
            return ForgeCredential{{}, std::move(value), name};
        }
    }
    return std::nullopt;
}

}

std::wstring HostKey(const RemoteRepo& repo) {
    return repo.host;
}

std::string CredentialRequest(const RemoteRepo& repo, std::wstring_view user) {
    std::wstring_view       scheme;
    const std::wstring_view authority = Authority(repo.webBase, scheme);
    std::string             request   = "protocol=" + WideToUtf8(scheme) +
                          "\nhost=" + WideToUtf8(authority) + "\n";
    if (!user.empty()) request += "username=" + WideToUtf8(user) + "\n";
    return request + "\n";
}

std::optional<ForgeCredential> ParseCredentialReply(std::string_view reply) {
    ForgeCredential credential;
    credential.source = kCredentialSource;
    ForEachLine(Utf8ToWide(reply), [&](std::wstring_view line) {
        const size_t eq = line.find(L'=');
        if (eq == line.npos) return;
        const std::wstring_view key = line.substr(0, eq);
        if (key == L"username") credential.user = line.substr(eq + 1);
        if (key == L"password") credential.secret = line.substr(eq + 1);
    });
    if (credential.secret.empty()) return std::nullopt;
    return credential;
}

std::wstring ForgeAccount(const RemoteRepo& repo, const std::wstring& cwd) {
    if (!repo.user.empty()) return repo.user;
    const std::wstring key = HostKey(repo);
    if (std::wstring local = GitOutput(
            {L"config", L"--get", L"gittools." + key + L".account"}, cwd);
        !local.empty()) {
        return local;
    }
    const std::wstring accounts = ConfigGet(key + L".accounts");
    return Trim(std::wstring_view(accounts).substr(0, accounts.find(L',')));
}

std::optional<ForgeCredential> FindForgeCredential(ForgeKind kind, const RemoteRepo& repo,
                                                   const std::wstring& cwd) {
    const std::wstring user = ForgeAccount(repo, cwd);
    if (auto credential = FromGitCredential(repo, user, cwd)) return credential;
    if (std::wstring token = Trim(ConfigGet(HostKey(repo) + L".token")); !token.empty()) {
        return ForgeCredential{user, std::move(token),
                               L"gittools." + HostKey(repo) + L".token"};
    }
    return FromEnvironment(kind);
}

HttpHeaders AuthHeaders(ForgeKind kind, const ForgeCredential& credential) {
    const std::string secret = WideToUtf8(credential.secret);
    if (kind == ForgeKind::GitHub)
        return {
            {"Authorization", "Bearer " + secret}
        };
    if (credential.source == kCredentialSource && !credential.user.empty()) {
        return {
            {"Authorization",
             "Basic " + Base64(WideToUtf8(credential.user) + ":" + secret)}
        };
    }
    return {
        {"Authorization", "token " + secret}
    };
}

}
