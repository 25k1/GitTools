#include "forge/Auth.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include <algorithm>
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

std::optional<ForgeCredential> FindHostCredential(const RemoteRepo&   repo,
                                                  const std::wstring& cwd) {
    const std::wstring user = ForgeAccount(repo, cwd);
    if (auto credential = FromGitCredential(repo, user, cwd)) return credential;
    if (std::wstring token = Trim(ConfigGet(HostKey(repo) + L".token")); !token.empty()) {
        return ForgeCredential{user, std::move(token),
                               L"gittools." + HostKey(repo) + L".token"};
    }
    return std::nullopt;
}

std::optional<ForgeCredential> FindForgeCredential(ForgeKind kind, const RemoteRepo& repo,
                                                   const std::wstring& cwd) {
    if (auto credential = FindHostCredential(repo, cwd)) return credential;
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

std::vector<TeaLogin> ParseTeaLogins(std::string_view yaml) {
    std::vector<TeaLogin> logins;
    bool                  inLogins = false;
    ForEachLine(Utf8ToWide(yaml), [&](std::wstring_view line) {
        const size_t indent = line.find_first_not_of(L' ');
        if (indent == line.npos || line[indent] == L'#') return;
        if (indent == 0 && line[0] != L'-') {
            inLogins = line.starts_with(L"logins:");
            return;
        }
        if (!inLogins) return;
        std::wstring_view entry = line.substr(indent);
        if (entry.starts_with(L"- ")) {
            logins.emplace_back();
            entry.remove_prefix(2);
        }
        if (logins.empty()) return;
        const size_t colon = entry.find(L':');
        if (colon == entry.npos) return;
        const std::wstring key   = Trim(entry.substr(0, colon));
        std::wstring       value = Trim(entry.substr(colon + 1));
        if (value.size() >= 2 && (value.front() == L'"' || value.front() == L'\'') &&
            value.back() == value.front()) {
            value = value.substr(1, value.size() - 2);
        }
        if (key == L"url") logins.back().url = value;
        if (key == L"user") logins.back().user = value;
        if (key == L"token") logins.back().token = value;
    });
    std::erase_if(logins,
                  [](const TeaLogin& l) { return l.url.empty() || l.token.empty(); });
    return logins;
}

std::optional<std::wstring> TeaToken(const RemoteRepo& repo) {
    std::vector<std::wstring> files;
    if (std::wstring xdg = EnvironmentVariable(L"XDG_CONFIG_HOME"); !xdg.empty()) {
        files.push_back(xdg + L"/tea/config.yml");
    }
#ifdef _WIN32
    for (const wchar_t* base : {L"LOCALAPPDATA", L"APPDATA"}) {
        if (std::wstring dir = EnvironmentVariable(base); !dir.empty()) {
            files.push_back(dir + L"\\tea\\config.yml");
        }
    }
#else
    if (std::wstring home = EnvironmentVariable(L"HOME"); !home.empty()) {
        files.push_back(home + L"/.config/tea/config.yml");
    }
#endif
    for (const std::wstring& file : files) {
        for (const TeaLogin& login : ParseTeaLogins(ReadFileBytes(file))) {
            const std::optional<RemoteRepo> server = ParseRemoteUrl(login.url + L"/x/y");
            if (server && server->host == repo.host) return login.token;
        }
    }
    return std::nullopt;
}

std::optional<std::wstring> GhToken(const RemoteRepo& repo, const std::wstring& user) {
#ifdef _WIN32
    const std::wstring gh = FindOnPath(L"gh.exe");
#else
    const std::wstring gh = FindOnPath(L"gh");
#endif
    if (gh.empty()) return std::nullopt;
    std::vector<std::wstring> args = {L"auth", L"token", L"--hostname", repo.host};
    if (!user.empty()) args.insert(args.end(), {L"--user", user});
    const ProcessResult r     = RunProcess(gh, args, L"");
    std::wstring        token = Trim(Utf8ToWide(r.stdoutText));
    if (!r.ok() || token.empty()) return std::nullopt;
    return token;
}

std::wstring TokenPageUrl(ForgeKind kind, const RemoteRepo& repo) {
    if (kind == ForgeKind::GitHub) {
        return repo.webBase +
               L"/settings/tokens/new?scopes=repo,read:org,workflow&description=gittools";
    }
    return repo.webBase + L"/user/settings/applications";
}

std::vector<std::wstring> ForgeAccounts(const RemoteRepo& repo) {
    std::vector<std::wstring> accounts;
    const std::wstring        list = ConfigGet(HostKey(repo) + L".accounts");
    for (size_t pos = 0; pos <= list.size();) {
        const size_t       comma = std::min(list.find(L',', pos), list.size());
        const std::wstring name  = Trim(std::wstring_view(list).substr(pos, comma - pos));
        if (!name.empty() && std::ranges::find(accounts, name) == accounts.end()) {
            accounts.push_back(name);
        }
        pos = comma + 1;
    }
    return accounts;
}

GitResult<> RememberForgeAccount(const RemoteRepo& repo, const std::wstring& user,
                                 const std::wstring& cwd, bool forThisRepo) {
    std::vector<std::wstring> accounts = ForgeAccounts(repo);
    if (std::ranges::find(accounts, user) == accounts.end()) {
        accounts.push_back(user);
        if (!ConfigSet(HostKey(repo) + L".accounts", Join(accounts, L","))) {
            return std::unexpected(GitError{L"Failed to save the account list."});
        }
    }
    if (!forThisRepo) return {};
    return Checked(
        L"git config",
        RunGit({L"config", L"--local", L"gittools." + HostKey(repo) + L".account", user},
               cwd));
}

GitResult<> StoreForgeCredential(const RemoteRepo& repo, const std::wstring& user,
                                 const std::wstring& secret, const std::wstring& cwd) {
    std::string request = CredentialRequest(repo, user);
    request.pop_back();
    request += "password=" + WideToUtf8(secret) + "\n\n";
    const ProcessResult r = RunGitUnlogged({L"credential", L"approve"}, cwd, &request,
                                           nullptr);
    if (r.ok()) return {};
    return std::unexpected(
        GitError{L"git credential approve failed: " + Trim(Utf8ToWide(r.stderrText))});
}

}
