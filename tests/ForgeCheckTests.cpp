#include "forge/Checks.hpp"
#include "forge/Dates.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;

namespace {

Json Parsed(const char* text) {
    std::optional<Json> json = ParseJson(text);
    REQUIRE(json);
    return *json;
}

constexpr char kCheckRuns[] = R"json({
  "total_count": 3,
  "check_runs": [
    {"id": 456, "name": "build / linux", "status": "completed", "conclusion": "success",
     "started_at": "2026-12-14T10:00:00Z", "completed_at": "2026-12-14T10:05:00Z",
     "html_url": "https://github.com/o/r/runs/456",
     "details_url": "https://github.com/o/r/actions/runs/123/job/456",
     "app": {"slug": "github-actions"}, "output": {"title": null, "summary": null}},
    {"id": 457, "name": "build / windows", "status": "completed", "conclusion": "timed_out",
     "html_url": "https://github.com/o/r/runs/457",
     "details_url": "https://github.com/o/r/actions/runs/123/job/457",
     "app": {"slug": "github-actions"}, "output": {"title": "Timed out"}},
    {"id": 9, "name": "codecov", "status": "in_progress", "conclusion": null,
     "details_url": "https://codecov.io/x", "app": {"slug": "codecov"},
     "output": {"title": "Coverage", "summary": "**80%** covered", "text": "more"}}
  ]
})json";

constexpr char kGitHubStatus[] = R"json({
  "state": "pending",
  "statuses": [
    {"id": 1, "context": "ci/legacy", "state": "pending", "description": "Waiting",
     "target_url": "https://ci.example/1", "created_at": "2026-12-14T10:00:00Z"}
  ]
})json";

constexpr char kGiteaStatus[] = R"json({
  "state": "failure",
  "statuses": [
    {"id": 5, "context": "CI / test (push)", "status": "failure",
     "description": "Failing after 20s", "target_url": "/o/r/actions/runs/12/jobs/0",
     "created_at": "2026-12-14T10:00:00Z", "updated_at": "2026-12-14T10:00:20Z"},
    {"id": 6, "context": "lint", "status": "warning", "description": "",
     "target_url": "https://other/lint"}
  ]
})json";

}

TEST_CASE("github check runs become checks") {
    const std::vector<Check> checks = ParseCheckRuns(Parsed(kCheckRuns));
    REQUIRE(checks.size() == 3);
    CHECK(checks[0].name == L"build / linux");
    CHECK(checks[0].state == CheckState::Success);
    CHECK(checks[0].actions);
    CHECK(checks[0].id == 456);
    CHECK(checks[0].runId == 123);
    CHECK(checks[0].url == L"https://github.com/o/r/actions/runs/123/job/456");
    CHECK(checks[0].completed - checks[0].started == 300);
    CHECK(checks[1].state == CheckState::Failure);
    CHECK(checks[1].summary == L"Timed out");
    CHECK(checks[2].state == CheckState::Running);
    CHECK_FALSE(checks[2].actions);
    CHECK(checks[2].runId == 0);
    CHECK(checks[2].details == L"**80%** covered\n\nmore");
    CHECK(CanControlCheck(ForgeKind::GitHub, checks[0]));
    CHECK_FALSE(CanControlCheck(ForgeKind::GitHub, checks[2]));
    CHECK_FALSE(CanControlCheck(ForgeKind::Gitea, checks[0]));
}

TEST_CASE("commit statuses become checks on github and gitea") {
    const std::vector<Check> github = ParseCommitStatuses(
        Parsed(kGitHubStatus), ForgeKind::GitHub, L"https://github.com");
    REQUIRE(github.size() == 1);
    CHECK(github[0].name == L"ci/legacy");
    CHECK(github[0].state == CheckState::Pending);
    CHECK(github[0].completed == 0);
    CHECK_FALSE(github[0].actions);

    const std::vector<Check> gitea = ParseCommitStatuses(
        Parsed(kGiteaStatus), ForgeKind::Gitea, L"https://g.example:3000/git");
    REQUIRE(gitea.size() == 2);
    CHECK(gitea[0].state == CheckState::Failure);
    CHECK(gitea[0].url == L"https://g.example:3000/o/r/actions/runs/12/jobs/0");
    CHECK(gitea[0].actions);
    CHECK(gitea[0].runId == 12);
    CHECK(gitea[0].completed - gitea[0].started == 20);
    CHECK(gitea[1].state == CheckState::Neutral);
    CHECK_FALSE(gitea[1].actions);
    CHECK_FALSE(CanControlCheck(ForgeKind::Gitea, gitea[0]));
}

TEST_CASE("checks sort failures first and summarize") {
    std::vector<Check> checks = ParseCheckRuns(Parsed(kCheckRuns));
    for (Check& c : ParseCommitStatuses(Parsed(kGitHubStatus), ForgeKind::GitHub, {})) {
        checks.push_back(std::move(c));
    }
    checks = SortChecks(std::move(checks));
    REQUIRE(checks.size() == 4);
    CHECK(checks[0].name == L"build / windows");
    CHECK(checks[1].name == L"codecov");
    CHECK(checks[2].name == L"ci/legacy");
    CHECK(checks[3].name == L"build / linux");

    const CheckSummary summary = Summarize(checks);
    CHECK(summary.state == CheckState::Failure);
    CHECK(summary.failed == 1);
    CHECK(summary.running == 2);
    CHECK(summary.passed == 1);
    CHECK(SummaryText(summary) == L"Checks failed: 1 failed, 2 running, 1 passed.");

    CHECK(Summarize({}).state == CheckState::None);
    CHECK(SummaryText(Summarize({})) == L"No checks.");
    Check pending;
    pending.state = CheckState::Pending;
    CHECK(Summarize({pending}).state == CheckState::Pending);
    Check running;
    running.state = CheckState::Running;
    CHECK(Summarize({pending, running}).state == CheckState::Running);
    Check passed;
    passed.state = CheckState::Success;
    Check skipped;
    skipped.state = CheckState::Skipped;
    CHECK(Summarize({passed, skipped}).state == CheckState::Success);
    CHECK(SummaryText(Summarize({passed, skipped})) ==
          L"Checks passed: 1 passed, 1 other.");
    Check cancelled;
    cancelled.state = CheckState::Cancelled;
    CHECK(Summarize({passed, cancelled}).state == CheckState::Cancelled);
    CHECK(Summarize({skipped}).state == CheckState::Neutral);
    CHECK(CheckFinished(CheckState::Failure));
    CHECK_FALSE(CheckFinished(CheckState::Pending));
}

TEST_CASE("durations read as seconds, minutes and hours") {
    CHECK(FormatDuration(0) == L"0s");
    CHECK(FormatDuration(45) == L"45s");
    CHECK(FormatDuration(65) == L"1m 05s");
    CHECK(FormatDuration(3599) == L"59m 59s");
    CHECK(FormatDuration(3720) == L"1h 02m");
    CHECK(FormatDuration(-1).empty());
}

TEST_CASE("error lines are recognised in build output") {
    CHECK(IsErrorLine(L"src/a.cpp:10:5: error: expected ';'"));
    CHECK(IsErrorLine(L"a.cpp(10): error C2065: 'x': undeclared identifier"));
    CHECK(IsErrorLine(L"error[E0308]: mismatched types"));
    CHECK(IsErrorLine(L"main.ts(3,1): error TS2322: Type 'string'"));
    CHECK(IsErrorLine(L"fatal: not a git repository"));
    CHECK(IsErrorLine(L"Error: Process completed with exit code 1."));
    CHECK(IsErrorLine(L"npm ERR! code ELIFECYCLE"));
    CHECK(IsErrorLine(L"[  FAILED  ] Suite.Test"));
    CHECK(IsErrorLine(L"LINK : fatal error LNK1104: cannot open file"));
    CHECK_FALSE(IsErrorLine(L"0 errors, 2 warnings"));
    CHECK_FALSE(IsErrorLine(L"-Werror=format"));
    CHECK_FALSE(IsErrorLine(L"Compiling error_handler.cpp"));
    CHECK_FALSE(IsErrorLine(L"the error is: none"));
    CHECK_FALSE(IsErrorLine(L"terror: none"));
}

TEST_CASE("ci logs lose timestamps, colors and workflow markers") {
    const std::string raw =
        "\xef\xbb\xbf"
        "2026-12-14T10:00:00.1234567Z ##[group]Run actions/checkout@v4\r\n"
        "2026-12-14T10:00:00.2Z with: x\n"
        "2026-12-14T10:00:01Z ##[endgroup]\n"
        "2026-12-14T10:00:02Z ##[command]/usr/bin/git version\n"
        "2026-12-14T10:00:03Z \x1b[1;31mred\x1b[0m "
        "text\x1b]8;;http://x\x07link\x1b]8;;\x07\n"
        "2026-12-14T10:00:04Z 10%\r50%\r100%\n"
        "::group::Build\n"
        "src/a.cpp:1:1: error: boom\n"
        "##[error]Process completed with exit code 1.\n"
        "::warning file=a.cpp,line=1::careful\n"
        "plain";
    const CiLog log = CleanCiLog(raw);
    CHECK(log.text == L"Run actions/checkout@v4\n"
                      L"with: x\n"
                      L"$ /usr/bin/git version\n"
                      L"red textlink\n"
                      L"100%\n"
                      L"Build\n"
                      L"src/a.cpp:1:1: error: boom\n"
                      L"Error: Process completed with exit code 1.\n"
                      L"Warning: careful\n"
                      L"plain\n");
    CHECK(log.steps == std::vector<size_t>{0, 73});
    CHECK(log.errors == std::vector<size_t>{79, 106});
    CHECK_FALSE(log.truncated);

    const CiLog tail = CleanCiLog(raw, 40);
    CHECK(tail.truncated);
    CHECK(tail.text == L"Warning: careful\nplain\n");
    CHECK(tail.steps.empty());
    CHECK(tail.errors.empty());
    const CiLog wider = CleanCiLog(raw, 70);
    CHECK(wider.text.starts_with(L"Error: Process"));
    CHECK(wider.errors == std::vector<size_t>{0});
}

TEST_CASE("statuses on a live gitea server load as checks" *
          doctest::skip(EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN").empty())) {
    const std::wstring    url   = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL");
    const std::wstring    token = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN");
    const ForgeCredential credential{{}, token, L"GITEA_TOKEN"};
    const ForgeClient     server(
        {ForgeKind::Gitea, *ParseRemoteUrl(url + L"/x/y"), L"origin"}, credential, {});
    const GitResult<Json> user = server.GetJson(server.ApiUrl(L"/user"), nullptr);
    REQUIRE(user);
    const std::wstring login   = JsonString(*user, "login");
    const std::wstring repoUrl = url + L"/" + login + L"/gittools-checks";
    const ForgeClient  client({ForgeKind::Gitea, *ParseRemoteUrl(repoUrl), L"origin"},
                              credential, {});
    (void)HttpSend(client.Request(L"DELETE", client.RepoApiUrl(L"")));
    Json repo         = Json::object();
    repo["name"]      = "gittools-checks";
    repo["auto_init"] = true;
    REQUIRE(client.SendJson(L"POST", client.ApiUrl(L"/user/repos"), repo, nullptr));
    const GitResult<Json> branch = client.GetJson(client.RepoApiUrl(L"/branches/main"),
                                                  nullptr);
    REQUIRE(branch);
    const std::wstring sha = JsonString(JsonMember(*branch, "commit"), "id");
    REQUIRE_FALSE(sha.empty());

    const GitResult<std::vector<Check>> none = LoadChecks(client, sha, nullptr);
    REQUIRE(none);
    CHECK(none->empty());

    const auto post = [&](const char* context, const char* state) {
        Json status           = Json::object();
        status["context"]     = context;
        status["state"]       = state;
        status["description"] = std::string(context) + " is " + state;
        status["target_url"]  = "https://ci.example/" + std::string(context);
        REQUIRE(client.SendJson(L"POST", client.RepoApiUrl(L"/statuses/" + sha), status,
                                nullptr));
    };
    post("build", "pending");
    post("lint", "success");
    GitResult<std::vector<Check>> checks = LoadChecks(client, sha, nullptr);
    REQUIRE(checks);
    REQUIRE(checks->size() == 2);
    CHECK(checks->at(0).name == L"build");
    CHECK(checks->at(0).state == CheckState::Pending);
    CHECK(Summarize(*checks).state == CheckState::Pending);

    post("build", "failure");
    checks = LoadChecks(client, sha, nullptr);
    REQUIRE(checks);
    REQUIRE(checks->size() == 2);
    CHECK(checks->at(0).state == CheckState::Failure);
    CHECK(checks->at(0).url == L"https://ci.example/build");
    CHECK(Summarize(*checks).state == CheckState::Failure);
    const GitResult<std::string> log = LoadCheckLog(client, checks->at(0), nullptr);
    REQUIRE(log);
    CHECK(*log == "build is failure");
    CHECK_FALSE(ControlCheck(client, checks->at(0), CheckAction::RerunAll, nullptr));
}
