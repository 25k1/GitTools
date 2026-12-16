#include "forge/Remote.hpp"

#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <vector>

namespace git_tools {

namespace {

std::wstring_view StripSuffix(std::wstring_view s, std::wstring_view suffix) {
    if (s.ends_with(suffix)) s.remove_suffix(suffix.size());
    return s;
}

std::vector<std::wstring_view> PathSegments(std::wstring_view path) {
    std::vector<std::wstring_view> segments;
    size_t                         pos = 0;
    while (pos <= path.size()) {
        const size_t            slash = path.find(L'/', pos);
        const size_t            end   = slash == path.npos ? path.size() : slash;
        const std::wstring_view part  = path.substr(pos, end - pos);
        if (!part.empty()) segments.push_back(part);
        if (slash == path.npos) break;
        pos = slash + 1;
    }
    return segments;
}

bool SplitRepoPath(std::wstring_view path, RemoteRepo& repo, std::wstring& prefix) {
    std::vector<std::wstring_view> segments = PathSegments(path);
    if (segments.size() < 2) return false;
    repo.name  = StripSuffix(segments.back(), L".git");
    repo.owner = segments[segments.size() - 2];
    if (repo.name.empty() || repo.owner.empty()) return false;
    prefix.clear();
    for (size_t i = 0; i + 2 < segments.size(); ++i) {
        prefix += L"/";
        prefix += segments[i];
    }
    return true;
}

std::wstring Encode(std::wstring_view text, bool keepSlash) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::wstring          out;
    for (const unsigned char c : WideToUtf8(text)) {
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
                           c == '~' || (keepSlash && c == '/');
        if (plain) {
            out += static_cast<wchar_t>(c);
        } else {
            out += L'%';
            out += static_cast<wchar_t>(kHex[c >> 4]);
            out += static_cast<wchar_t>(kHex[c & 15]);
        }
    }
    return out;
}

std::optional<RemoteRepo> ParseSchemeUrl(std::wstring_view url, size_t schemeEnd) {
    const std::wstring scheme = ToLower(std::wstring(url.substr(0, schemeEnd)));
    const bool         web    = scheme == L"https" || scheme == L"http";
    if (!web && scheme != L"ssh" && scheme != L"git" && scheme != L"git+ssh" &&
        scheme != L"ssh+git") {
        return std::nullopt;
    }
    std::wstring_view       rest      = url.substr(schemeEnd + 3);
    const size_t            slash     = rest.find(L'/');
    std::wstring_view       authority = rest.substr(0, slash);
    const std::wstring_view path      = slash == rest.npos ? std::wstring_view()
                                                           : rest.substr(slash);

    RemoteRepo   repo;
    const size_t at = authority.rfind(L'@');
    if (at != authority.npos) {
        if (web) repo.user = authority.substr(0, std::min(authority.find(L':'), at));
        authority.remove_prefix(at + 1);
    }
    const size_t colon = authority.rfind(L':');
    const bool   port  = colon != authority.npos &&
                      authority.find(L']', colon) == authority.npos;
    repo.host = ToLower(std::wstring(port ? authority.substr(0, colon) : authority));
    if (repo.host.empty()) return std::nullopt;

    std::wstring prefix;
    if (!SplitRepoPath(path, repo, prefix)) return std::nullopt;
    repo.webBase = web ? scheme + L"://" + ToLower(std::wstring(authority)) + prefix
                       : L"https://" + repo.host;
    return repo;
}

std::optional<RemoteRepo> ParseScpUrl(std::wstring_view url) {
    const size_t colon = url.find(L':');
    if (colon == url.npos || url.substr(0, colon).find_first_of(L"/\\") != url.npos) {
        return std::nullopt;
    }
    std::wstring_view authority = url.substr(0, colon);
    const size_t      at        = authority.rfind(L'@');
    if (at != authority.npos) authority.remove_prefix(at + 1);
    if (authority.size() < 2) return std::nullopt;

    RemoteRepo   repo;
    std::wstring prefix;
    repo.host = ToLower(std::wstring(authority));
    if (!SplitRepoPath(url.substr(colon + 1), repo, prefix)) return std::nullopt;
    repo.webBase = L"https://" + repo.host;
    return repo;
}

}

std::optional<RemoteRepo> ParseRemoteUrl(std::wstring_view url) {
    const std::wstring trimmed = Trim(url);
    std::wstring_view  text    = StripSuffix(trimmed, L"/");
    const size_t       scheme  = text.find(L"://");
    return scheme != text.npos ? ParseSchemeUrl(text, scheme) : ParseScpUrl(text);
}

std::optional<ForgeKind> KnownForgeKind(std::wstring_view host) {
    if (host == L"github.com" || host == L"www.github.com") return ForgeKind::GitHub;
    return std::nullopt;
}

std::optional<ForgeKind> ParseForgeKind(std::wstring_view text) {
    const std::wstring lower = ToLower(Trim(text));
    if (lower == L"github") return ForgeKind::GitHub;
    if (lower == L"gitea") return ForgeKind::Gitea;
    return std::nullopt;
}

const wchar_t* ForgeKindName(ForgeKind kind) {
    return kind == ForgeKind::GitHub ? L"github" : L"gitea";
}

std::wstring ApiBase(ForgeKind kind, const RemoteRepo& repo) {
    if (kind == ForgeKind::Gitea) return repo.webBase + L"/api/v1";
    if (KnownForgeKind(repo.host)) return L"https://api.github.com";
    return repo.webBase + L"/api/v3";
}

std::wstring EncodeUrlPath(std::wstring_view path) {
    return Encode(path, true);
}

std::wstring EncodeUrlComponent(std::wstring_view text) {
    return Encode(text, false);
}

std::wstring CommitUrl(ForgeKind, const RemoteRepo& repo, std::wstring_view sha) {
    return repo.WebUrl() + L"/commit/" + EncodeUrlComponent(sha);
}

std::wstring FileUrl(ForgeKind kind, const RemoteRepo& repo, std::wstring_view rev,
                     std::wstring_view path, size_t line) {
    std::wstring url = repo.WebUrl() +
                       (kind == ForgeKind::GitHub ? L"/blob/" : L"/src/commit/") +
                       EncodeUrlComponent(rev) + L"/" + EncodeUrlPath(path);
    if (line > 0) url += L"#L" + std::to_wstring(line);
    return url;
}

std::wstring CompareUrl(ForgeKind, const RemoteRepo& repo, std::wstring_view base,
                        std::wstring_view head) {
    return repo.WebUrl() + L"/compare/" + EncodeUrlPath(base) + L"..." +
           EncodeUrlPath(head);
}

std::wstring NewPullRequestUrl(ForgeKind kind, const RemoteRepo& repo,
                               std::wstring_view base, std::wstring_view head) {
    std::wstring url = CompareUrl(kind, repo, base, head);
    if (kind == ForgeKind::GitHub) url += L"?expand=1";
    return url;
}

}
