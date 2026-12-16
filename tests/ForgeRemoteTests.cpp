#include "forge/Remote.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;

namespace {

RemoteRepo Repo(const wchar_t* host, const wchar_t* webBase, const wchar_t* owner,
                const wchar_t* name, const wchar_t* user = L"") {
    return {host, user, webBase, owner, name};
}

}

TEST_CASE("remote urls of every common form are parsed") {
    const RemoteRepo hub = Repo(L"github.com", L"https://github.com", L"25k1",
                                L"GitTools");
    CHECK(ParseRemoteUrl(L"https://github.com/25k1/GitTools.git") == hub);
    CHECK(ParseRemoteUrl(L"https://github.com/25k1/GitTools/") == hub);
    CHECK(ParseRemoteUrl(L"  git@github.com:25k1/GitTools.git\n") == hub);
    CHECK(ParseRemoteUrl(L"ssh://git@github.com/25k1/GitTools") == hub);
    CHECK(ParseRemoteUrl(L"ssh://git@GitHub.com:22/25k1/GitTools.git") == hub);
    CHECK(ParseRemoteUrl(L"git://github.com/25k1/GitTools.git") == hub);

    CHECK(
        ParseRemoteUrl(L"https://alice:secret@git.example.com/team/app.git") ==
        Repo(L"git.example.com", L"https://git.example.com", L"team", L"app", L"alice"));
    CHECK(ParseRemoteUrl(L"http://Gitea.Local:3000/sub/path/team/app") ==
          Repo(L"gitea.local", L"http://gitea.local:3000/sub/path", L"team", L"app"));
    CHECK(ParseRemoteUrl(L"https://[::1]:3000/team/app") ==
          Repo(L"[::1]", L"https://[::1]:3000", L"team", L"app"));
    CHECK(ParseRemoteUrl(L"gitea@git.example.com:/team/app.git") ==
          Repo(L"git.example.com", L"https://git.example.com", L"team", L"app"));
}

TEST_CASE("local paths and unknown schemes are not remotes") {
    CHECK_FALSE(ParseRemoteUrl(L"/srv/git/app.git"));
    CHECK_FALSE(ParseRemoteUrl(L"C:\\repos\\app"));
    CHECK_FALSE(ParseRemoteUrl(L"C:/repos/app"));
    CHECK_FALSE(ParseRemoteUrl(L"../app"));
    CHECK_FALSE(ParseRemoteUrl(L"file:///srv/team/app.git"));
    CHECK_FALSE(ParseRemoteUrl(L"https://github.com/onlyowner"));
    CHECK_FALSE(ParseRemoteUrl(L""));
}

TEST_CASE("forge kinds and api bases") {
    CHECK(KnownForgeKind(L"github.com") == ForgeKind::GitHub);
    CHECK_FALSE(KnownForgeKind(L"git.example.com"));
    CHECK(ParseForgeKind(L" Gitea ") == ForgeKind::Gitea);
    CHECK(ParseForgeKind(L"github") == ForgeKind::GitHub);
    CHECK_FALSE(ParseForgeKind(L"gitlab"));
    CHECK(std::wstring(ForgeKindName(ForgeKind::Gitea)) == L"gitea");

    const RemoteRepo hub = *ParseRemoteUrl(L"https://github.com/o/r");
    const RemoteRepo tea = *ParseRemoteUrl(L"https://git.example.com:3000/sub/o/r");
    CHECK(ApiBase(ForgeKind::GitHub, hub) == L"https://api.github.com");
    CHECK(ApiBase(ForgeKind::Gitea, tea) == L"https://git.example.com:3000/sub/api/v1");
}

TEST_CASE("web urls are built and encoded per forge") {
    const RemoteRepo hub = *ParseRemoteUrl(L"git@github.com:o/r.git");
    const RemoteRepo tea = *ParseRemoteUrl(L"https://git.example.com/o/r.git");

    CHECK(EncodeUrlComponent(L"a b/c#\u00E9") == L"a%20b%2Fc%23%C3%A9");
    CHECK(EncodeUrlPath(L"dir/a b.txt") == L"dir/a%20b.txt");

    CHECK(CommitUrl(ForgeKind::GitHub, hub, L"abc123") ==
          L"https://github.com/o/r/commit/abc123");
    CHECK(FileUrl(ForgeKind::GitHub, hub, L"abc", L"src/a b.cpp", 12) ==
          L"https://github.com/o/r/blob/abc/src/a%20b.cpp#L12");
    CHECK(FileUrl(ForgeKind::Gitea, tea, L"abc", L"src/main.cpp", 0) ==
          L"https://git.example.com/o/r/src/commit/abc/src/main.cpp");
    CHECK(CompareUrl(ForgeKind::Gitea, tea, L"main", L"feature/x") ==
          L"https://git.example.com/o/r/compare/main...feature/x");
    CHECK(NewPullRequestUrl(ForgeKind::GitHub, hub, L"main", L"fix") ==
          L"https://github.com/o/r/compare/main...fix?expand=1");
    CHECK(NewPullRequestUrl(ForgeKind::Gitea, tea, L"main", L"fix") ==
          L"https://git.example.com/o/r/compare/main...fix");
}
