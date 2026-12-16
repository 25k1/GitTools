#include "TempRepo.hpp"
#include "forge/Http.hpp"
#include "forge/PullRequests.hpp"
#include "forge/Reviews.hpp"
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

constexpr char kGitHubThreads[] = R"json({
  "pageInfo": {"hasNextPage": false, "endCursor": "abc"},
  "nodes": [
    {"id": "PRRT_1", "isResolved": false, "isOutdated": false, "path": "src/a.cpp",
     "line": 12, "originalLine": 10, "startLine": null, "originalStartLine": null,
     "diffSide": "RIGHT", "viewerCanResolve": true, "viewerCanUnresolve": false,
     "comments": {"nodes": [
       {"databaseId": 501, "author": {"login": "alice"}, "body": "Why?",
        "createdAt": "2026-12-01T10:00:00Z", "state": "SUBMITTED"},
       {"databaseId": 502, "author": {"login": "bob"}, "body": "Because.",
        "createdAt": "2026-12-01T11:00:00Z", "state": "PENDING"}]}},
    {"id": "PRRT_2", "isResolved": true, "isOutdated": true, "path": "b.txt",
     "line": null, "originalLine": 4, "startLine": null, "originalStartLine": 3,
     "diffSide": "LEFT", "viewerCanResolve": false, "viewerCanUnresolve": true,
     "comments": {"nodes": [
       {"databaseId": 600, "author": null, "body": "old", "createdAt": "2026-11-01T00:00:00Z",
        "state": "SUBMITTED"}]}},
    {"id": "PRRT_3", "path": "c.txt", "line": 1, "comments": {"nodes": []}}
  ]
})json";

constexpr char kGiteaComments[] = R"json([
  {"id": 7, "body": "second", "user": {"login": "bob"}, "resolver": null,
   "path": "a.txt", "position": 3, "original_position": 0,
   "created_at": "2026-12-02T00:00:00Z"},
  {"id": 5, "body": "first", "user": {"login": "alice"}, "resolver": {"login": "carol"},
   "path": "a.txt", "position": 3, "original_position": 0,
   "created_at": "2026-12-01T00:00:00Z"},
  {"id": 9, "body": "removed line", "user": {"login": "alice"}, "resolver": null,
   "path": "a.txt", "position": 0, "original_position": 3,
   "created_at": "2026-12-03T00:00:00Z"}
])json";

}

TEST_CASE("github review threads parse with their side, lines and state") {
    const std::vector<ReviewThread> threads = ParseGitHubThreads(Parsed(kGitHubThreads));
    REQUIRE(threads.size() == 2);
    const ReviewThread& first = threads[0];
    CHECK(first.id == L"PRRT_1");
    CHECK(first.path == L"src/a.cpp");
    CHECK(first.side == DiffSide::New);
    CHECK(first.line == 12);
    CHECK(first.startLine == 0);
    CHECK_FALSE(first.outdated);
    CHECK_FALSE(first.resolved);
    CHECK(first.canResolve);
    REQUIRE(first.comments.size() == 2);
    CHECK(first.comments[0].id == 501);
    CHECK(first.comments[0].author == L"alice");
    CHECK_FALSE(first.comments[0].pending);
    CHECK(first.comments[1].pending);
    const ReviewThread& second = threads[1];
    CHECK(second.side == DiffSide::Old);
    CHECK(second.line == 4);
    CHECK(second.startLine == 3);
    CHECK(second.outdated);
    CHECK(second.resolved);
    CHECK(second.canResolve);
    CHECK(second.comments[0].author.empty());
}

TEST_CASE("gitea review comments group into threads by file, side and line") {
    const Json                      json = Parsed(kGiteaComments);
    const std::vector<Json>         items(json.begin(), json.end());
    const std::vector<ReviewThread> threads = ParseGiteaComments(items,
                                                                 {false, false, true});
    REQUIRE(threads.size() == 2);
    CHECK(threads[0].id == L"5");
    CHECK(threads[0].side == DiffSide::New);
    CHECK(threads[0].line == 3);
    CHECK(threads[0].resolved);
    REQUIRE(threads[0].comments.size() == 2);
    CHECK(threads[0].comments[0].body == L"first");
    CHECK(threads[1].side == DiffSide::Old);
    CHECK(threads[1].line == 3);
    CHECK(threads[1].comments[0].pending);
}

TEST_CASE("review bodies differ per forge") {
    const std::vector<DraftComment> drafts = {
        {L"a.txt", DiffSide::New, 3, L"new side"},
        {L"a.txt", DiffSide::Old, 2, L"old side"},
    };
    const Json github = ReviewBody(ReviewEvent::Approve, L"ok", drafts, L"abc",
                                   ForgeKind::GitHub);
    CHECK(
        DumpJson(github) ==
        R"({"body":"ok","comments":[{"body":"new side","line":3,"path":"a.txt","side":"RIGHT"},)"
        R"({"body":"old side","line":2,"path":"a.txt","side":"LEFT"}],"commit_id":"abc","event":"APPROVE"})");
    const Json gitea = ReviewBody(ReviewEvent::RequestChanges, L"no", drafts, L"abc",
                                  ForgeKind::Gitea);
    CHECK(
        DumpJson(gitea) ==
        R"({"body":"no","comments":[{"body":"new side","new_position":3,"old_position":0,"path":"a.txt"},)"
        R"({"body":"old side","new_position":0,"old_position":2,"path":"a.txt"}],"commit_id":"abc","event":"REQUEST_CHANGES"})");
    CHECK(JsonString(ReviewBody(ReviewEvent::Approve, {}, {}, {}, ForgeKind::Gitea),
                     "event") == L"APPROVED");
    CHECK(
        DumpJson(LineCommentBody(drafts[1], L"abc")) ==
        R"({"body":"old side","commit_id":"abc","line":2,"path":"a.txt","side":"LEFT"})");
}

TEST_CASE("suggestions are written and found in comment bodies") {
    const std::wstring body = SuggestionBody(L" Use a constant. ",
                                             L"const int x = 1;\r\n");
    CHECK(body == L"Use a constant.\n\n```suggestion\nconst int x = 1;\n```");
    CHECK(FindSuggestion(body) == L"const int x = 1;");
    CHECK(SuggestionBody({}, {}) == L"```suggestion\n```");
    CHECK(FindSuggestion(L"```suggestion\r\na\r\nb\r\n```\r\n") == L"a\nb");
    CHECK(FindSuggestion(L"```suggestion\r\n```") == L"");
    CHECK_FALSE(FindSuggestion(L"```cpp\nx\n```"));
    CHECK_FALSE(FindSuggestion(L"```suggestion\nnever closed"));
}

TEST_CASE("suggested lines replace the matching lines of a file") {
    const std::string head = "one\ntwo\nthree\n";
    CHECK(ReplaceLines(head, 2, 2, head, "TWO") == std::string("one\nTWO\nthree\n"));
    CHECK(ReplaceLines(head, 2, 3, head, "a\nb\nc") == std::string("one\na\nb\nc\n"));
    CHECK(ReplaceLines(head, 2, 2, head, "") == std::string("one\nthree\n"));
    CHECK(ReplaceLines("one\r\ntwo\r\n", 1, 1, head, "1") == std::string("1\r\ntwo\r\n"));
    CHECK(ReplaceLines("one\ntwo", 2, 2, "one\ntwo", "2") == std::string("one\n2"));
    CHECK_FALSE(ReplaceLines("one\nTWO\n", 2, 2, head, "x"));
    CHECK_FALSE(ReplaceLines(head, 3, 5, head, "x"));
    CHECK_FALSE(ReplaceLines(head, 0, 1, head, "x"));
}

TEST_CASE("draft comments round trip through json") {
    const std::vector<DraftComment> drafts = {
        {L"a b.txt", DiffSide::Old, 4, L"café"},
        {L"c.txt",   DiffSide::New, 1, L"x"    },
    };
    CHECK(ParseDrafts(DraftsJson(drafts)) == drafts);
    CHECK(ParseDrafts(Parsed(R"([{"path":"","line":1},{"path":"a","line":0}])")).empty());
}

TEST_CASE("a suggestion is applied to the working tree when the lines still match") {
    const TempRepo repo("gittools-tests-suggestion");
    repo.Write("a.txt", "one\ntwo\nthree\n");
    repo.Git({L"add", L"a.txt"});
    repo.Commit(L"first");
    const std::wstring head = repo.Output({L"rev-parse", L"HEAD"});
    ReviewThread       thread;
    thread.path     = L"a.txt";
    thread.line     = 2;
    thread.comments = {
        {1, L"alice", L"```suggestion\nTWO\n```", 0, false},
        {2, L"bob",   L"ok",                      0, false}
    };
    REQUIRE(ApplySuggestion(thread, head, repo.Path()));
    CHECK(repo.Read("a.txt") == "one\nTWO\nthree\n");
    CHECK_FALSE(ApplySuggestion(thread, head, repo.Path()));
    CHECK_FALSE(ApplySuggestion(thread, L"0123456789012345678901234567890123456789",
                                repo.Path()));
    thread.side = DiffSide::Old;
    CHECK_FALSE(ApplySuggestion(thread, head, repo.Path()));
}

TEST_CASE("a review goes through a live gitea server" *
          doctest::skip(EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN").empty())) {
    const std::wstring    url   = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_URL");
    const std::wstring    token = EnvironmentVariable(L"GITTOOLS_TEST_GITEA_TOKEN");
    const ForgeCredential credential{{}, token, L"GITEA_TOKEN"};
    const ForgeClient     server(
        {ForgeKind::Gitea, *ParseRemoteUrl(url + L"/x/y"), L"origin"}, credential, {});
    const GitResult<Json> user = server.GetJson(server.ApiUrl(L"/user"), nullptr);
    REQUIRE(user);
    const std::wstring login = JsonString(*user, "login");

    const std::wstring repoUrl = url + L"/" + login + L"/gittools-reviews";
    const ForgeClient  client({ForgeKind::Gitea, *ParseRemoteUrl(repoUrl), L"origin"},
                              credential, {});
    (void)HttpSend(client.Request(L"DELETE", client.RepoApiUrl(L"")));
    Json repo         = Json::object();
    repo["name"]      = "gittools-reviews";
    repo["auto_init"] = true;
    REQUIRE(client.SendJson(L"POST", client.ApiUrl(L"/user/repos"), repo, nullptr));
    Json file          = Json::object();
    file["content"]    = Base64("one\ntwo\nthree\n");
    file["message"]    = "Add lines";
    file["branch"]     = "main";
    file["new_branch"] = "feature";
    REQUIRE(client.SendJson(L"POST", client.RepoApiUrl(L"/contents/lines.txt"), file,
                            nullptr));
    const GitResult<PullRequest> pr = CreatePullRequest(
        client, {L"Lines", {}, L"feature", L"main", false, {}}, nullptr);
    REQUIRE(pr);

    GitResult<std::vector<ReviewThread>> none = LoadReviewThreads(client, pr->number,
                                                                  nullptr);
    REQUIRE(none);
    CHECK(none->empty());

    REQUIRE(SubmitReview(client, pr->number, pr->headSha, ReviewEvent::Comment, L"Notes",
                         {
                             {L"lines.txt", DiffSide::New, 2, L"Second line?"}
    },
                         nullptr));
    REQUIRE(CommentOnLine(client, pr->number, pr->headSha,
                          {L"lines.txt", DiffSide::New, 3, L"Third"}, nullptr));
    GitResult<std::vector<ReviewThread>> threads = LoadReviewThreads(client, pr->number,
                                                                     nullptr);
    REQUIRE(threads);
    REQUIRE(threads->size() == 2);
    const auto at = [&](int line) {
        return std::ranges::find(*threads, line, &ReviewThread::line);
    };
    REQUIRE(at(2) != threads->end());
    CHECK(at(2)->path == L"lines.txt");
    CHECK(at(2)->side == DiffSide::New);
    CHECK(at(2)->comments.front().body == L"Second line?");
    CHECK(at(2)->comments.front().author == login);

    REQUIRE(ReplyToThread(client, pr->number, pr->headSha, *at(2), L"Yes", nullptr));
    threads = LoadReviewThreads(client, pr->number, nullptr);
    REQUIRE(threads);
    REQUIRE(threads->size() == 2);
    REQUIRE(at(2) != threads->end());
    REQUIRE(at(2)->comments.size() == 2);
    CHECK(at(2)->comments[1].body == L"Yes");
    CHECK_FALSE(SetThreadResolved(client, *at(2), true, nullptr));

    (void)HttpSend(client.Request(L"DELETE", client.RepoApiUrl(L"")));
}
