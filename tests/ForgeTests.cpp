#include "TempRepo.hpp"
#include "forge/Forge.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;

TEST_CASE("json accessors never abort on missing or mistyped members") {
    const std::optional<Json> json = ParseJson(
        "{\"name\":\"caf\xC3\xA9\",\"n\":42,\"big\":18446744073709551615,\"neg\":-3,"
        "\"ok\":true,\"o\":{\"x\":\"y\"}}");
    REQUIRE(json);
    CHECK(JsonString(*json, "name") == L"caf\u00E9");
    CHECK(JsonString(*json, "n").empty());
    CHECK(JsonString(*json, "missing").empty());
    CHECK(JsonInt(*json, "n") == 42);
    CHECK(JsonInt(*json, "neg") == -3);
    CHECK_FALSE(JsonInt(*json, "big"));
    CHECK_FALSE(JsonInt(*json, "name"));
    CHECK(JsonBool(*json, "ok"));
    CHECK(JsonBool(*json, "name", true));
    CHECK(JsonString(JsonMember(*json, "o"), "x") == L"y");
    CHECK(JsonString(JsonMember(JsonMember(*json, "nope"), "x"), "y").empty());
    CHECK(JsonString(Json::array(), "x").empty());

    CHECK_FALSE(ParseJson("{"));
    CHECK_FALSE(ParseJson(""));
    CHECK(DumpJson(JsonWide(L"a\"\u00E9")) == "\"a\\\"\xC3\xA9\"");
}

TEST_CASE("http header blocks keep only the final response") {
    const HttpHeaders headers = ParseHeaderBlock("HTTP/1.1 301 Moved\r\n"
                                                 "Location: /b\r\n"
                                                 "\r\n"
                                                 "HTTP/2 200\r\n"
                                                 "Content-Type: application/json\r\n"
                                                 "ETag:  \"abc\" \r\n"
                                                 "bad line\r\n"
                                                 "\r\n");
    REQUIRE(headers.size() == 2);
    HttpResponse response;
    response.headers = headers;
    CHECK(response.Header("etag") == "\"abc\"");
    CHECK(response.Header("Content-Type") == "application/json");
    CHECK(response.Header("location").empty());
}

TEST_CASE("the next page link is found among the others") {
    CHECK(NextPageUrl(R"(<https://api.github.com/x?page=1>; rel="prev", )"
                      R"(<https://api.github.com/x?page=3>; rel="next", )"
                      R"(<https://api.github.com/x?page=9>; rel="last")") ==
          "https://api.github.com/x?page=3");
    CHECK(NextPageUrl(R"(<https://g/x?page=2>;rel=next)") == "https://g/x?page=2");
    CHECK(NextPageUrl(R"(<https://g/x?page=1>; rel="first")").empty());
    CHECK(NextPageUrl("").empty());
}

TEST_CASE("base64 pads to whole quads") {
    CHECK(Base64("").empty());
    CHECK(Base64("f") == "Zg==");
    CHECK(Base64("fo") == "Zm8=");
    CHECK(Base64("foo") == "Zm9v");
    CHECK(Base64("bob:s3cret") == "Ym9iOnMzY3JldA==");
}

TEST_CASE("credential requests and replies") {
    const RemoteRepo tea = *ParseRemoteUrl(L"http://git.example.com:3000/sub/team/app");
    CHECK(CredentialRequest(tea, L"") == "protocol=http\nhost=git.example.com:3000\n\n");
    const RemoteRepo hub = *ParseRemoteUrl(L"git@github.com:o/r.git");
    CHECK(CredentialRequest(hub, L"alice") ==
          "protocol=https\nhost=github.com\nusername=alice\n\n");

    const std::optional<ForgeCredential> reply = ParseCredentialReply(
        "protocol=https\r\nhost=github.com\nusername=alice\npassword=gho_x=y\n"
        "password_expiry_utc=1\n");
    REQUIRE(reply);
    CHECK(reply->user == L"alice");
    CHECK(reply->secret == L"gho_x=y");
    CHECK_FALSE(ParseCredentialReply("username=alice\n"));
}

TEST_CASE("auth headers per forge") {
    const ForgeCredential helper{L"bob", L"s3cret", L"git credential"};
    const ForgeCredential token{L"bob", L"t0k", L"GITEA_TOKEN"};
    CHECK(AuthHeaders(ForgeKind::GitHub, helper) ==
          HttpHeaders{
              {"Authorization", "Bearer s3cret"}
    });
    CHECK(AuthHeaders(ForgeKind::Gitea, helper) ==
          HttpHeaders{
              {"Authorization", "Basic Ym9iOnMzY3JldA=="}
    });
    CHECK(AuthHeaders(ForgeKind::Gitea, token) == HttpHeaders{
                                                      {"Authorization", "token t0k"}
    });
}

TEST_CASE("forge errors explain common statuses") {
    HttpResponse response;
    response.status = 401;
    response.body   = R"({"message":"Bad credentials"})";
    CHECK(ForgeErrorMessage(response, L"github.com") ==
          L"github.com did not accept the credentials (HTTP 401). Bad credentials");
    response.status  = 403;
    response.headers = {
        {"x-ratelimit-remaining", "0"}
    };
    CHECK(ForgeErrorMessage(response, L"github.com").find(L"rate limit") !=
          std::wstring::npos);
    response.status  = 500;
    response.headers = {};
    response.body    = "oops";
    CHECK(ForgeErrorMessage(response, L"g") == L"g answered HTTP 500.");
}

TEST_CASE("forge client requests carry the forge's headers") {
    const ForgeTarget hub{ForgeKind::GitHub, *ParseRemoteUrl(L"https://github.com/o/r"),
                          L"origin"};
    const ForgeClient anonymous(hub, std::nullopt, L"http://proxy:8080");
    CHECK(anonymous.RepoApiUrl(L"/pulls") == L"https://api.github.com/repos/o/r/pulls");
    const HttpRequest get = anonymous.Request(L"GET", anonymous.RepoApiUrl(L"/pulls"));
    CHECK(get.proxy == L"http://proxy:8080");
    CHECK(get.headers == HttpHeaders{
                             {"Accept",               "application/vnd.github+json"},
                             {"X-GitHub-Api-Version", "2022-11-28"                 },
                             {"User-Agent",           "gittools"                   }
    });

    const ForgeTarget tea{ForgeKind::Gitea,
                          *ParseRemoteUrl(L"https://g.example/sub/o/r b"), L"origin"};
    const ForgeClient client(tea, ForgeCredential{{}, L"t", L"GITEA_TOKEN"}, {});
    CHECK(client.RepoApiUrl(L"") == L"https://g.example/sub/api/v1/repos/o/r%20b");
    const HttpRequest post = client.Request(L"POST", client.ApiUrl(L"/x"), "{}");
    CHECK(post.headers == HttpHeaders{
                              {"Accept",        "application/json"},
                              {"User-Agent",    "gittools"        },
                              {"Content-Type",  "application/json"},
                              {"Authorization", "token t"         }
    });
}

TEST_CASE("child processes see environment overrides") {
    const ProcessEnv env = {
        {L"GIT_CONFIG_COUNT",   L"1"                   },
        {L"GIT_CONFIG_KEY_0",   L"gittools.envtest"    },
        {L"GIT_CONFIG_VALUE_0", L"from the environment"},
    };
    const ProcessResult r = RunGitUnlogged({L"config", L"--get", L"gittools.envtest"},
                                           L"", nullptr, &env);
    CHECK(r.ok());
    CHECK(r.stdoutText == "from the environment\n");
}

TEST_CASE("the preferred remote follows the branch upstream") {
    const TempRepo repo("gittools-tests-forge");
    repo.Commit(L"first");
    CHECK(PreferredRemote(repo.Path()).empty());
    CHECK_FALSE(RemoteRepoOf(L"", repo.Path()));

    repo.Git({L"remote", L"add", L"aaa", L"https://git.example.invalid/x/aaa.git"});
    CHECK(PreferredRemote(repo.Path()) == L"aaa");
    repo.Git({L"remote", L"add", L"origin", L"git@github.com:team/app.git"});
    repo.Git({L"remote", L"add", L"local", L"/srv/app.git"});
    CHECK(PreferredRemote(repo.Path()) == L"origin");
    repo.Git({L"config", L"branch.main.remote", L"aaa"});
    CHECK(PreferredRemote(repo.Path()) == L"aaa");

    const GitResult<RemoteRepo> origin = RemoteRepoOf(L"origin", repo.Path());
    REQUIRE(origin);
    CHECK(origin->WebUrl() == L"https://github.com/team/app");
    CHECK_FALSE(RemoteRepoOf(L"local", repo.Path()));
}

TEST_CASE("credentials come from git's credential helpers without prompting") {
    const TempRepo repo("gittools-tests-forge-credential");
    repo.Git({L"config", L"--add", L"credential.helper", L""});
    repo.Git({L"config", L"--add", L"credential.helper",
              L"!f() { cat >/dev/null; echo username=bob; echo password=s3cret; }; f"});
    repo.Git({L"config", L"gittools.git.example.invalid.account", L"bob"});
    const RemoteRepo tea = *ParseRemoteUrl(L"https://git.example.invalid/team/app.git");
    CHECK(ForgeAccount(tea, repo.Path()) == L"bob");
    const std::optional<ForgeCredential> found = FindForgeCredential(ForgeKind::Gitea,
                                                                     tea, repo.Path());
    REQUIRE(found);
    CHECK(*found == ForgeCredential{L"bob", L"s3cret", L"git credential"});

    repo.Git({L"config", L"--replace-all", L"credential.helper", L""});
    const std::optional<ForgeCredential> none = FindForgeCredential(ForgeKind::Gitea, tea,
                                                                    repo.Path());
    if (none) CHECK(none->source != L"git credential");
}

TEST_CASE("a live gitea server answers through the http layer" *
          doctest::skip(EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL").empty())) {
    const RemoteRepo server = *ParseRemoteUrl(
        EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL") + L"/gittools/probe.git");
    HttpRequest version;
    version.url                            = server.webBase + L"/api/v1/version";
    const GitResult<HttpResponse> answered = HttpSend(version);
    REQUIRE(answered);
    CHECK(answered->Ok());
    const std::optional<Json> body = ParseJson(answered->body);
    REQUIRE(body);
    CHECK_FALSE(JsonString(*body, "version").empty());

    HttpRequest missing;
    missing.url = server.webBase + L"/api/v1/repos/nobody/nothing";
    const GitResult<HttpResponse> response = HttpSend(missing);
    REQUIRE(response);
    CHECK(response->status == 404);
}

TEST_CASE("a live gitea server serves the api to a token" *
          doctest::skip(EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN").empty())) {
    const std::wstring url   = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL");
    const std::wstring token = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN");
    const ForgeClient  anonymous(
        {ForgeKind::Gitea, *ParseRemoteUrl(url + L"/x/y"), L"origin"},
        ForgeCredential{{}, L"wrong", L"GITEA_TOKEN"}, {});
    const GitResult<Json> rejected = anonymous.GetJson(anonymous.ApiUrl(L"/user"),
                                                       nullptr);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().message.find(L"HTTP 401") != std::wstring::npos);

    const ForgeClient probe({ForgeKind::Gitea, *ParseRemoteUrl(url + L"/x/y"), L"origin"},
                            ForgeCredential{{}, token, L"GITEA_TOKEN"}, {});
    const GitResult<Json> user = probe.GetJson(probe.ApiUrl(L"/user"), nullptr);
    REQUIRE(user);
    const std::wstring login = JsonString(*user, "login");
    REQUIRE_FALSE(login.empty());

    const std::string             body    = DumpJson(Json{
                       {"name",      "gittools-probe"},
                       {"auto_init", true            }
    });
    const GitResult<HttpResponse> created = HttpSend(
        probe.Request(L"POST", probe.ApiUrl(L"/user/repos"), body));
    REQUIRE(created);
    CHECK((created->status == 201 || created->status == 409));

    const ForgeClient client(
        {ForgeKind::Gitea, *ParseRemoteUrl(url + L"/" + login + L"/gittools-probe.git"),
         L"origin"},
        ForgeCredential{login, token, L"git credential"}, {});
    const GitResult<Json> repo = client.GetJson(client.RepoApiUrl(L""), nullptr);
    REQUIRE(repo);
    CHECK(JsonString(*repo, "name") == L"gittools-probe");
    CHECK(JsonString(JsonMember(*repo, "owner"), "login") == login);
}

TEST_CASE("tea logins are read from its config") {
    const std::vector<TeaLogin> logins = ParseTeaLogins("# tea\n"
                                                        "logins:\n"
                                                        "- name: home\n"
                                                        "  url: https://git.example.com\n"
                                                        "  token: \"abc\"\n"
                                                        "  user: bob\n"
                                                        "- name: broken\n"
                                                        "  url: https://other\n"
                                                        "preferences:\n"
                                                        "  editor: false\n"
                                                        "  token: nope\n");
    REQUIRE(logins.size() == 1);
    CHECK(logins[0].url == L"https://git.example.com");
    CHECK(logins[0].user == L"bob");
    CHECK(logins[0].token == L"abc");
    CHECK(ParseTeaLogins("").empty());
}

TEST_CASE("credentials are stored through git's credential helpers") {
    const TempRepo     repo("gittools-tests-forge-store");
    const std::wstring store = repo.Path() + L"/store";
    repo.Git({L"config", L"--add", L"credential.helper", L""});
    std::wstring helper = L"store --file=" + store;
    std::ranges::replace(helper, L'\\', L'/');
    repo.Git({L"config", L"--add", L"credential.helper", helper});
    const RemoteRepo server = *ParseRemoteUrl(L"https://git.example.invalid/team/app");
    REQUIRE(StoreForgeCredential(server, L"bob", L"t0ken", repo.Path()));
    const std::optional<ForgeCredential> found = FindForgeCredential(ForgeKind::Gitea,
                                                                     server, repo.Path());
    REQUIRE(found);
    CHECK(found->secret == L"t0ken");
    CHECK(found->user == L"bob");
}
