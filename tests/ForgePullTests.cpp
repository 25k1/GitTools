#include "TempRepo.hpp"
#include "forge/Dates.hpp"
#include "forge/Markdown.hpp"
#include "forge/PullRequests.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <string>
#include <thread>

using namespace git_tools;

namespace {

Json Parsed(const char* text) {
    std::optional<Json> json = ParseJson(text);
    REQUIRE(json);
    return *json;
}

constexpr char kGitHubPull[] = R"({
  "number": 42, "title": "Fix crash", "html_url": "https://github.com/o/r/pull/42",
  "state": "open", "draft": true, "body": "Body <!-- hidden -->text",
  "user": {"login": "alice"},
  "created_at": "2026-12-13T14:05:00Z", "updated_at": "2026-12-14T00:00:00Z",
  "merged_at": null, "maintainer_can_modify": true,
  "head": {"ref": "fix-crash", "sha": "abc",
           "repo": {"full_name": "alice/r", "clone_url": "https://github.com/alice/r.git",
                    "owner": {"login": "Alice"}}},
  "base": {"ref": "main", "repo": {"full_name": "o/r"}}
})";

constexpr char kGiteaPull[] = R"({
  "number": 7, "title": "WIP: speed up", "html_url": "https://g/o/r/pulls/7",
  "state": "closed", "merged": true, "comments": 3, "allow_maintainer_edit": false,
  "user": {"login": "bob"},
  "created_at": "2026-12-13T17:05:00+03:00", "updated_at": "2026-12-14T03:00:00+03:00",
  "head": {"ref": "speed", "sha": "def", "repo": {"full_name": "o/r", "owner": {"login": "o"}}},
  "base": {"ref": "main", "repo": {"full_name": "o/r"}}
})";

}

TEST_CASE("iso times with offsets and fractions are parsed") {
    CHECK(ParseIsoTime(L"1970-01-01T00:00:00Z") == 0);
    CHECK(ParseIsoTime(L"2026-12-13T14:05:00Z") == 1797170700);
    CHECK(ParseIsoTime(L"2026-12-13T17:05:00+03:00") == 1797170700);
    CHECK(ParseIsoTime(L"2026-12-13T09:05:00.123-05:00") == 1797170700);
    CHECK(ParseIsoTime(L"2000-02-29T00:00:00Z") == 951782400);
    CHECK_FALSE(ParseIsoTime(L""));
    CHECK_FALSE(ParseIsoTime(L"2026-13-01T00:00:00Z"));
    CHECK_FALSE(ParseIsoTime(L"2026-12-13"));
    CHECK_FALSE(ParseIsoTime(L"2026-12-13T14:05:00X"));
}

TEST_CASE("relative times round down to the largest unit") {
    const std::int64_t now = 1000000000;
    CHECK(FormatRelativeTime(now, now - 5) == L"just now");
    CHECK(FormatRelativeTime(now, now - 60) == L"1 minute ago");
    CHECK(FormatRelativeTime(now, now - 7200) == L"2 hours ago");
    CHECK(FormatRelativeTime(now, now - 86400 * 3) == L"3 days ago");
    CHECK(FormatRelativeTime(now, now - 86400 * 65) == L"2 months ago");
    CHECK(FormatRelativeTime(now, now - 86400 * 800) == L"2 years ago");
    CHECK(FormatRelativeTime(now, now + 3600) == FormatAbsoluteTime(now + 3600));
    CHECK(FormatAbsoluteTime(now).size() == 16);
}

TEST_CASE("markdown is cleaned into readable text") {
    CHECK(CleanMarkdown(L"Hello <!-- template\nhint -->world") == L"Hello world");
    CHECK(CleanMarkdown(
              L"See [the docs](https://x.io/d \"t\") and [https://a](https://a).") ==
          L"See the docs (https://x.io/d) and https://a.");
    CHECK(CleanMarkdown(L"![shot](s.png) ![](t.png) <img src=\"a\">") ==
          L"[image: shot] [image] [image]");
    CHECK(CleanMarkdown(
              L"<details><summary>More</summary>\r\n\r\n\r\n\r\nInside</details>") ==
          L"More\n\nInside");
    CHECK(CleanMarkdown(L"`[a](b)` and\n```\n[x](y) <b>\n```") ==
          L"`[a](b)` and\n```\n[x](y) <b>\n```");
    CHECK(CleanMarkdown(L"a < b > c") == L"a < b > c");
    CHECK(CleanMarkdown(L"\n\n  \n").empty());
}

TEST_CASE("github and gitea pull requests are parsed alike") {
    const PullRequest hub = ParsePullRequest(Parsed(kGitHubPull), ForgeKind::GitHub);
    CHECK(hub.number == 42);
    CHECK(hub.title == L"Fix crash");
    CHECK(hub.author == L"alice");
    CHECK(hub.state == PullState::Open);
    CHECK(hub.draft);
    CHECK(std::wstring(PullStateText(hub)) == L"draft");
    CHECK(hub.headRef == L"fix-crash");
    CHECK(hub.headOwner == L"Alice");
    CHECK(hub.headCloneUrl == L"https://github.com/alice/r.git");
    CHECK(hub.baseRef == L"main");
    CHECK(hub.fromFork);
    CHECK(hub.maintainerCanModify);
    CHECK(hub.created == 1797170700);
    CHECK(hub.comments == -1);

    const PullRequest tea = ParsePullRequest(Parsed(kGiteaPull), ForgeKind::Gitea);
    CHECK(tea.state == PullState::Merged);
    CHECK(tea.draft);
    CHECK(std::wstring(PullStateText(tea)) == L"merged");
    CHECK_FALSE(tea.fromFork);
    CHECK_FALSE(tea.maintainerCanModify);
    CHECK(tea.created == 1797170700);
    CHECK(tea.comments == 3);

    const PullRequest empty = ParsePullRequest(Json::array(), ForgeKind::GitHub);
    CHECK(empty.number == 0);
    CHECK(empty.fromFork);
}

TEST_CASE("comments, reviews and files are parsed") {
    const std::vector<PullEvent> comments = ParseComments(Parsed(
        R"([{"user":{"login":"a"},"body":"hi","created_at":"2026-12-13T14:05:00Z"}])"));
    REQUIRE(comments.size() == 1);
    CHECK(comments[0].action == L"commented");

    const std::vector<PullEvent> reviews = ParseReviews(Parsed(R"([
        {"user":{"login":"a"},"state":"APPROVED","submitted_at":"2026-12-13T14:06:00Z"},
        {"user":{"login":"b"},"state":"PENDING"},
        {"user":{"login":"c"},"state":"REQUEST_CHANGES","body":"no"},
        {"user":{"login":"d"},"state":"CHANGES_REQUESTED"}])"));
    REQUIRE(reviews.size() == 3);
    CHECK(reviews[0].action == L"approved");
    CHECK(reviews[1].action == L"requested changes");
    CHECK(reviews[2].author == L"d");

    const std::vector<FileChange> files = ParsePullFiles(Parsed(R"([
        {"filename":"a.txt","status":"added","additions":3,"deletions":0},
        {"filename":"b.txt","previous_filename":"old.txt","status":"renamed"},
        {"filename":"c.txt","status":"removed","additions":0,"deletions":2},
        {"filename":"d.txt","status":"changed"}])"));
    REQUIRE(files.size() == 4);
    CHECK(files[0].kind == FileChangeKind::Added);
    CHECK(files[0].insertions == LineCount::Of(3));
    CHECK(files[1].kind == FileChangeKind::Renamed);
    CHECK(files[1].oldPath == L"old.txt");
    CHECK_FALSE(files[1].insertions.Known());
    CHECK(files[2].kind == FileChangeKind::Deleted);
    CHECK(files[3].kind == FileChangeKind::Modified);
}

TEST_CASE("the conversation starts with the description and follows time") {
    PullRequest pr;
    pr.author                           = L"alice";
    pr.created                          = 10;
    pr.body                             = L"Please <!-- x -->review";
    const std::vector<PullEvent> events = Conversation(
        pr,
        {
            {L"bob",   L"commented", 30, L"Later"},
            {L"carol", L"commented", 20, L""     }
    },
        {{L"dave", L"approved", 25, L""}});
    REQUIRE(events.size() == 4);
    CHECK(events[0].action == L"opened this");
    CHECK(events[1].author == L"carol");
    CHECK(events[2].author == L"dave");
    CHECK(events[3].author == L"bob");

    std::vector<size_t> starts;
    const std::wstring  text = FormatConversation(
        {
            {L"alice", L"opened this", 0, L"Line one\nLine two"},
            {L"",      L"approved",    0, L""                  },
            {L"bob",   L"commented",   0, L"Ok"                }
    },
        &starts);
    CHECK(text == L"alice opened this:\nLine one\nLine two\n\nSomeone approved.\n\nbob "
                  L"commented:\nOk");
    CHECK(starts == std::vector<size_t>{0, 38, 57});
}

TEST_CASE("request bodies differ per forge") {
    NewPullRequest pr{L"Title", L"Body", L"topic", L"main", true, {}};
    CHECK(DumpJson(NewPullRequestBody(pr, ForgeKind::GitHub)) ==
          R"({"base":"main","body":"Body","draft":true,"head":"topic","title":"Title"})");
    CHECK(DumpJson(NewPullRequestBody(pr, ForgeKind::Gitea)) ==
          R"({"base":"main","body":"Body","head":"topic","title":"WIP: Title"})");
    CHECK(DumpJson(MergeBody(MergeMethod::Squash, ForgeKind::GitHub)) ==
          R"({"merge_method":"squash"})");
    CHECK(DumpJson(MergeBody(MergeMethod::Rebase, ForgeKind::Gitea)) ==
          R"({"Do":"rebase"})");

    CHECK(
        ParseMergeMethods(Parsed(R"({"allow_merge_commit":false})"), ForgeKind::GitHub) ==
        std::vector<MergeMethod>{MergeMethod::Squash, MergeMethod::Rebase});
    CHECK(ParseMergeMethods(
              Parsed(R"({"allow_merge_commits":false,"allow_squash_merge":false,
                                       "allow_rebase":false})"),
              ForgeKind::Gitea)
              .size() == 3);
}

TEST_CASE("pull requests are checked out into tracking or fetched branches") {
    const TempRepo server("gittools-tests-pull-server");
    server.Commit(L"base");
    server.Git({L"switch", L"-q", L"-c", L"topic"});
    server.Commit(L"topic work");
    server.Git({L"update-ref", L"refs/pull/5/head", L"HEAD"});
    server.Git({L"switch", L"-q", L"main"});

    const TempRepo local("gittools-tests-pull-local");
    local.Git({L"remote", L"add", L"origin", server.Path()});
    local.Git({L"fetch", L"-q", L"origin"});
    local.Git({L"switch", L"-q", L"-c", L"main", L"--track", L"origin/main"});

    ForgeTarget target;
    target.remote = L"origin";
    PullRequest pr;
    pr.number  = 5;
    pr.headRef = L"topic";

    GitResult<std::wstring> branch = CheckoutPullRequest(target, pr, local.Path());
    REQUIRE(branch);
    CHECK(*branch == L"topic");
    CHECK(local.Output({L"rev-parse", L"--abbrev-ref", L"topic@{upstream}"}) ==
          L"origin/topic");
    CHECK(local.Output({L"log", L"-1", L"--format=%s"}) == L"topic work");

    local.Git({L"switch", L"-q", L"main"});
    branch = CheckoutPullRequest(target, pr, local.Path());
    REQUIRE(branch);
    CHECK(*branch == L"topic");

    pr.fromFork = true;
    branch      = CheckoutPullRequest(target, pr, local.Path());
    REQUIRE(branch);
    CHECK(*branch == L"pr-5-topic");
    CHECK(local.Output({L"log", L"-1", L"--format=%s"}) == L"topic work");
    CHECK(local.Output({L"rev-parse", L"--abbrev-ref", L"HEAD"}) == L"pr-5-topic");
}

TEST_CASE("a pull request goes through its whole life on a live gitea server" *
          doctest::skip(EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN").empty())) {
    const std::wstring    url   = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL");
    const std::wstring    token = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN");
    const ForgeCredential credential{{}, token, L"GITEA_TOKEN"};
    const ForgeClient     server(
        {ForgeKind::Gitea, *ParseRemoteUrl(url + L"/x/y"), L"origin"}, credential, {});
    const GitResult<Json> user = server.GetJson(server.ApiUrl(L"/user"), nullptr);
    REQUIRE(user);
    const std::wstring login = JsonString(*user, "login");

    const std::wstring repoUrl = url + L"/" + login + L"/gittools-pulls";
    const ForgeClient  client({ForgeKind::Gitea, *ParseRemoteUrl(repoUrl), L"origin"},
                              credential, {});
    (void)HttpSend(client.Request(L"DELETE", client.RepoApiUrl(L"")));
    Json repo         = Json::object();
    repo["name"]      = "gittools-pulls";
    repo["auto_init"] = true;
    REQUIRE(client.SendJson(L"POST", client.ApiUrl(L"/user/repos"), repo, nullptr));
    Json file          = Json::object();
    file["content"]    = Base64("hello\n");
    file["message"]    = "Add feature";
    file["branch"]     = "main";
    file["new_branch"] = "feature";
    REQUIRE(client.SendJson(L"POST", client.RepoApiUrl(L"/contents/feature.txt"), file,
                            nullptr));

    const GitResult<PullRequest> created = CreatePullRequest(
        client, {L"Add feature", L"Please *review*", L"feature", L"main", false, {}},
        nullptr);
    REQUIRE(created);
    const std::int64_t number = created->number;
    CHECK(number > 0);
    CHECK(created->state == PullState::Open);
    CHECK(created->headRef == L"feature");
    CHECK_FALSE(created->fromFork);

    const GitResult<std::vector<PullRequest>> open = ListPullRequests(
        client, PullFilter::Open, nullptr);
    REQUIRE(open);
    REQUIRE(open->size() == 1);
    CHECK(open->front().title == L"Add feature");
    const GitResult<std::optional<PullRequest>> found = FindOpenPullForBranch(
        client, L"feature", nullptr);
    REQUIRE(found);
    REQUIRE(found->has_value());
    CHECK((*found)->number == number);

    REQUIRE(AddPullComment(client, number, L"Looks good", nullptr));
    const GitResult<std::vector<PullEvent>> events = LoadConversation(client, *created,
                                                                      nullptr);
    REQUIRE(events);
    REQUIRE(events->size() == 2);
    CHECK(events->at(0).body == L"Please *review*");
    CHECK(events->at(1).action == L"commented");
    CHECK(events->at(1).body == L"Looks good");

    const GitResult<std::vector<FileChange>> files = LoadPullFiles(client, number,
                                                                   nullptr);
    REQUIRE(files);
    REQUIRE(files->size() == 1);
    CHECK(files->front().path == L"feature.txt");
    CHECK(files->front().kind == FileChangeKind::Added);
    const GitResult<std::wstring> diff = LoadPullDiff(client, number, nullptr);
    REQUIRE(diff);
    CHECK(diff->find(L"+hello") != std::wstring::npos);
    const GitResult<std::vector<MergeMethod>> methods = LoadMergeMethods(client, nullptr);
    REQUIRE(methods);
    CHECK_FALSE(methods->empty());

    const TempRepo local("gittools-tests-pull-live");
    const size_t   scheme = repoUrl.find(L"://") + 3;
    local.Git({L"remote", L"add", L"origin",
               repoUrl.substr(0, scheme) + login + L":" + token + L"@" +
                   repoUrl.substr(scheme) + L".git"});
    ForgeTarget                   target = client.Target();
    const GitResult<std::wstring> branch = CheckoutPullRequest(target, *created,
                                                               local.Path());
    REQUIRE(branch);
    CHECK(*branch == L"feature");
    CHECK(local.Read("feature.txt") == "hello\n");

    REQUIRE(SetPullRequestOpen(client, number, false, nullptr));
    CHECK(LoadPullRequest(client, number, nullptr)->state == PullState::Closed);
    REQUIRE(SetPullRequestOpen(client, number, true, nullptr));
    CHECK(LoadPullRequest(client, number, nullptr)->state == PullState::Open);
    bool merged = false;
    for (int attempt = 0; attempt < 20 && !merged; ++attempt) {
        merged =
            MergePullRequest(client, number, MergeMethod::Squash, nullptr).has_value();
        if (!merged) std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    REQUIRE(merged);
    CHECK(LoadPullRequest(client, number, nullptr)->state == PullState::Merged);
}
