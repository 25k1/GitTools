#include "TempRepo.hpp"
#include "forge/Issues.hpp"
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

constexpr char kGitHubIssue[] = R"json({
  "number": 12, "title": "Crash on start", "html_url": "https://github.com/o/r/issues/12",
  "state": "open", "body": "It *crashes*", "user": {"login": "alice"},
  "labels": [{"id": 1, "name": "bug"}, {"id": 2, "name": "ui"}],
  "assignee": {"login": "bob"}, "assignees": [{"login": "bob"}],
  "milestone": {"id": 900, "number": 3, "title": "1.0"},
  "comments": 2, "created_at": "2026-12-10T10:00:00Z", "updated_at": "2026-12-11T10:00:00Z"
})json";

constexpr char kGiteaIssue[] = R"json({
  "number": 4, "title": "Docs", "html_url": "https://g/o/r/issues/4", "state": "closed",
  "body": "", "user": {"login": "carol"}, "labels": [], "assignee": null,
  "assignees": null, "milestone": {"id": 7, "title": "next"}, "comments": 0,
  "pull_request": null, "created_at": "2026-12-10T10:00:00+03:00"
})json";

constexpr char kGitHubPullAsIssue[] = R"json({
  "number": 13, "title": "Fix", "state": "open",
  "pull_request": {"url": "https://api.github.com/repos/o/r/pulls/13"}
})json";

IssueFields Fields() {
    IssueFields fields;
    fields.labels = {
        {11, L"bug"},
        {12, L"ui" }
    };
    fields.milestones = {
        {7, L"next"}
    };
    fields.assignees = {L"bob"};
    return fields;
}

}

TEST_CASE("issues parse on github and gitea") {
    const Issue github = ParseIssue(Parsed(kGitHubIssue), ForgeKind::GitHub);
    CHECK(github.number == 12);
    CHECK(github.title == L"Crash on start");
    CHECK(github.author == L"alice");
    CHECK(github.open);
    CHECK_FALSE(github.isPull);
    CHECK(github.labels == std::vector<std::wstring>{L"bug", L"ui"});
    CHECK(github.assignees == std::vector<std::wstring>{L"bob"});
    CHECK(github.milestone == L"1.0");
    CHECK(github.milestoneId == 3);
    CHECK(github.comments == 2);
    CHECK(github.updated - github.created == 86400);

    const Issue gitea = ParseIssue(Parsed(kGiteaIssue), ForgeKind::Gitea);
    CHECK(gitea.number == 4);
    CHECK_FALSE(gitea.open);
    CHECK_FALSE(gitea.isPull);
    CHECK(gitea.labels.empty());
    CHECK(gitea.assignees.empty());
    CHECK(gitea.milestoneId == 7);
    CHECK(gitea.created == 1796886000);

    CHECK(ParseIssue(Parsed(kGitHubPullAsIssue), ForgeKind::GitHub).isPull);
}

TEST_CASE("labels, milestones and assignees parse") {
    const auto labels = ParseLabels(Parsed(R"([{"id": 5, "name": "bug"}, {"id": 6}])"));
    REQUIRE(labels.size() == 1);
    CHECK(labels[0].id == 5);
    CHECK(labels[0].name == L"bug");
    const char* milestones = R"([{"id": 70, "number": 2, "title": "1.0"}])";
    CHECK(ParseMilestones(Parsed(milestones), ForgeKind::GitHub)[0].id == 2);
    CHECK(ParseMilestones(Parsed(milestones), ForgeKind::Gitea)[0].id == 70);
    CHECK(ParseAssignees(Parsed(R"([{"login": "a"}, {"login": "b"}])")) ==
          std::vector<std::wstring>{L"a", L"b"});
}

TEST_CASE("issue request bodies follow each forge") {
    NewIssue issue;
    issue.title            = L"Title";
    issue.body             = L"Body";
    issue.fields.labels    = {L"ui", L"missing"};
    issue.fields.assignees = {L"bob"};
    issue.fields.milestone = 7;
    CHECK(DumpJson(NewIssueBody(issue, Fields(), ForgeKind::GitHub)) ==
          R"({"assignees":["bob"],"body":"Body","labels":["ui","missing"],"milestone":7,)"
          R"("title":"Title"})");
    CHECK(
        DumpJson(NewIssueBody(issue, Fields(), ForgeKind::Gitea)) ==
        R"({"assignees":["bob"],"body":"Body","labels":[12],"milestone":7,"title":"Title"})");
    NewIssue plain;
    plain.title = L"T";
    CHECK(DumpJson(NewIssueBody(plain, Fields(), ForgeKind::GitHub)) ==
          R"({"body":"","title":"T"})");

    IssueEdit edit;
    edit.labels = {L"bug"};
    CHECK(DumpJson(IssueEditBody(edit, ForgeKind::GitHub)) ==
          R"({"assignees":[],"labels":["bug"],"milestone":null})");
    CHECK(DumpJson(IssueEditBody(edit, ForgeKind::Gitea)) ==
          R"({"assignees":[],"milestone":0})");
    CHECK(DumpJson(IssueLabelsBody(edit.labels, Fields(), ForgeKind::Gitea)) ==
          R"({"labels":[11]})");
}

TEST_CASE("issue branch names come from the title") {
    Issue issue;
    issue.number = 42;
    issue.title  = L"Crash when opening a file: été \"quoted\"";
    CHECK(IssueBranchName(issue) == L"42-crash-when-opening-a-file-t-quoted");
    issue.title = L"A very long title that keeps going well past the limit of forty";
    CHECK(IssueBranchName(issue) == L"42-a-very-long-title-that-keeps-going-well");
    issue.title = L"!!!";
    CHECK(IssueBranchName(issue) == L"issue-42");
}

TEST_CASE("issue references are found under the caret") {
    const std::wstring text = L"Fixes #12, see o/r#7 and (https://g/o/r/pulls/9#c1).";
    CHECK(IssueRefAt(text, 6)->number == 12);
    CHECK(IssueRefAt(text, 9)->number == 12);
    CHECK(IssueRefAt(text, 9)->ownerRepo.empty());
    CHECK_FALSE(IssueRefAt(text, 2));
    const auto other = IssueRefAt(text, 16);
    REQUIRE(other);
    CHECK(other->number == 7);
    CHECK(other->ownerRepo == L"o/r");
    const auto url = IssueRefAt(text, 30);
    REQUIRE(url);
    CHECK(url->number == 9);
    CHECK(url->url == L"https://g/o/r/pulls/9#c1");
    CHECK_FALSE(IssueRefAt(L"#abc", 1));
    CHECK_FALSE(IssueRefAt(L"a/b/c#1", 2));
    CHECK(IssueRefAt(L"https://example.com/page", 3)->number == 0);
    CHECK_FALSE(IssueRefAt(L"", 0));

    const RemoteRepo repo = *ParseRemoteUrl(L"https://g/o/r.git");
    CHECK(IsLocalIssueRef(*IssueRefAt(text, 6), repo));
    CHECK(IsLocalIssueRef(*other, repo));
    CHECK(IsLocalIssueRef(*url, repo));
    CHECK_FALSE(IsLocalIssueRef(*IssueRefAt(L"x/y#3", 0), repo));
    CHECK_FALSE(IsLocalIssueRef(*IssueRefAt(L"https://g/x/r/issues/3", 0), repo));
    CHECK(IssueRefUrl(*IssueRefAt(L"x/y#3", 0), repo) == L"https://g/x/y/issues/3");
    CHECK(IssueRefUrl(*IssueRefAt(L"#3", 0), repo) == L"https://g/o/r/issues/3");
    CHECK(IssueRefUrl(*url, repo) == L"https://g/o/r/pulls/9#c1");
}

TEST_CASE("an issue branch starts from the remote default branch") {
    const TempRepo repo("gittools-tests-issue-branch");
    repo.Write("a.txt", "a\n");
    repo.Commit(L"first");
    repo.Git({L"update-ref", L"refs/remotes/origin/main", L"HEAD"});
    repo.Git({L"symbolic-ref", L"refs/remotes/origin/HEAD", L"refs/remotes/origin/main"});
    repo.Write("b.txt", "b\n");
    repo.Commit(L"local only");
    const ForgeTarget target{ForgeKind::Gitea, *ParseRemoteUrl(L"https://g/o/r.git"),
                             L"origin"};

    const GitResult<std::wstring> made = CreateIssueBranch(&target, L"7-docs",
                                                           repo.Path(), nullptr);
    REQUIRE(made);
    CHECK(*made == L"7-docs");
    CHECK(repo.Output({L"symbolic-ref", L"--short", L"HEAD"}) == L"7-docs");
    CHECK(repo.Output({L"rev-parse", L"HEAD"}) ==
          repo.Output({L"rev-parse", L"origin/main"}));
    CHECK(repo.Output({L"rev-parse", L"--abbrev-ref", L"7-docs@{upstream}"}).empty());

    repo.Git({L"switch", L"-q", L"main"});
    REQUIRE(CreateIssueBranch(&target, L"7-docs", repo.Path(), nullptr));
    CHECK(repo.Output({L"symbolic-ref", L"--short", L"HEAD"}) == L"7-docs");
    CHECK_FALSE(CreateIssueBranch(&target, L"bad..name", repo.Path(), nullptr));
    CHECK_FALSE(CreateIssueBranch(&target, L"-x", repo.Path(), nullptr));

    repo.Git({L"switch", L"-q", L"main"});
    repo.Git({L"remote", L"add", L"origin", L"https://g/o/r.git"});
    const GitResult<std::wstring> plain = CreateIssueBranch(nullptr, L"8-plain",
                                                            repo.Path(), nullptr);
    REQUIRE(plain);
    CHECK(repo.Output({L"rev-parse", L"HEAD"}) ==
          repo.Output({L"rev-parse", L"origin/main"}));
}

TEST_CASE("an issue goes through its whole life on a live gitea server" *
          doctest::skip(EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN").empty())) {
    const std::wstring    url   = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL");
    const std::wstring    token = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN");
    const ForgeCredential credential{{}, token, L"GITEA_TOKEN"};
    const ForgeClient     server(
        {ForgeKind::Gitea, *ParseRemoteUrl(url + L"/x/y"), L"origin"}, credential, {});
    const GitResult<Json> user = server.GetJson(server.ApiUrl(L"/user"), nullptr);
    REQUIRE(user);
    const std::wstring login   = JsonString(*user, "login");
    const std::wstring repoUrl = url + L"/" + login + L"/gittools-issues";
    const ForgeClient  client({ForgeKind::Gitea, *ParseRemoteUrl(repoUrl), L"origin"},
                              credential, {});
    (void)HttpSend(client.Request(L"DELETE", client.RepoApiUrl(L"")));
    Json repo         = Json::object();
    repo["name"]      = "gittools-issues";
    repo["auto_init"] = true;
    REQUIRE(client.SendJson(L"POST", client.ApiUrl(L"/user/repos"), repo, nullptr));
    for (const char* name : {"bug", "docs"}) {
        Json label     = Json::object();
        label["name"]  = name;
        label["color"] = "#ff0000";
        REQUIRE(client.SendJson(L"POST", client.RepoApiUrl(L"/labels"), label, nullptr));
    }
    Json milestone     = Json::object();
    milestone["title"] = "1.0";
    REQUIRE(
        client.SendJson(L"POST", client.RepoApiUrl(L"/milestones"), milestone, nullptr));

    const GitResult<IssueFields> fields = LoadIssueFields(client, nullptr);
    REQUIRE(fields);
    REQUIRE(fields->labels.size() == 2);
    REQUIRE(fields->milestones.size() == 1);
    CHECK(fields->milestones[0].title == L"1.0");

    NewIssue issue;
    issue.title                    = L"Crash on start";
    issue.body                     = L"Steps";
    issue.fields.labels            = {L"bug"};
    issue.fields.assignees         = {login};
    issue.fields.milestone         = fields->milestones[0].id;
    const GitResult<Issue> created = CreateIssue(client, issue, *fields, nullptr);
    REQUIRE(created);
    CHECK(created->labels == std::vector<std::wstring>{L"bug"});
    CHECK(created->assignees == std::vector<std::wstring>{login});
    CHECK(created->milestone == L"1.0");
    const std::int64_t number = created->number;

    GitResult<std::vector<Issue>> open = ListIssues(client, PullFilter::Open, nullptr);
    REQUIRE(open);
    REQUIRE(open->size() == 1);
    CHECK(open->front().number == number);

    REQUIRE(AddPullComment(client, number, L"Me too", nullptr));
    const GitResult<std::vector<PullEvent>> events = LoadIssueConversation(
        client, *created, nullptr);
    REQUIRE(events);
    REQUIRE(events->size() == 2);
    CHECK(events->at(0).body == L"Steps");
    CHECK(events->at(1).body == L"Me too");

    IssueEdit edit;
    edit.labels = {L"docs"};
    REQUIRE(UpdateIssue(client, number, edit, *fields, nullptr));
    GitResult<Issue> loaded = LoadIssue(client, number, nullptr);
    REQUIRE(loaded);
    CHECK(loaded->labels == std::vector<std::wstring>{L"docs"});
    CHECK(loaded->assignees.empty());
    CHECK(loaded->milestone.empty());

    REQUIRE(SetIssueOpen(client, number, false, nullptr));
    CHECK_FALSE(LoadIssue(client, number, nullptr)->open);
    open = ListIssues(client, PullFilter::Open, nullptr);
    REQUIRE(open);
    CHECK(open->empty());
    REQUIRE(SetIssueOpen(client, number, true, nullptr));
    CHECK(LoadIssue(client, number, nullptr)->open);
}
