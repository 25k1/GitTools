#include "TempRepo.hpp"
#include "git/WorkTree.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace git_tools;

namespace {

const StatusEntry* Find(const WorkTreeStatus& status, const std::wstring& path) {
    const auto it = std::ranges::find(status.entries, path, &StatusEntry::path);
    return it == status.entries.end() ? nullptr : &*it;
}

}

TEST_CASE("porcelain v2 status is parsed with branch, renames, conflicts and untracked") {
    using namespace std::string_literals;
    const std::string output =
        "# branch.oid 0123456789abcdef0123456789abcdef01234567\0"
        "# branch.head main\0"
        "# branch.upstream origin/main\0"
        "# branch.ab +2 -1\0"
        "1 .M N... 100644 100644 100644 aaaa bbbb file with space.txt\0"
        "2 R. N... 100644 100644 100644 aaaa bbbb R100 new.txt\0old.txt\0"
        "u UU N... 100644 100644 100644 100644 aaaa bbbb cccc both.txt\0"
        "? dir/untracked.txt\0"s;
    const WorkTreeStatus status = ParseStatus(output);
    CHECK(status.branch == L"main");
    CHECK(status.headSha.size() == 40);
    CHECK(status.upstream == L"origin/main");
    CHECK(status.ahead == 2);
    CHECK(status.behind == 1);
    REQUIRE(status.entries.size() == 4);
    CHECK(status.entries[0].path == L"file with space.txt");
    CHECK(status.entries[0].unstaged == L'M');
    CHECK_FALSE(status.entries[0].IsStaged());
    CHECK(status.entries[1].path == L"new.txt");
    CHECK(status.entries[1].oldPath == L"old.txt");
    CHECK(status.entries[1].IsStaged());
    CHECK(status.entries[2].conflicted);
    CHECK(status.entries[3].untracked);
    CHECK(status.entries[3].path == L"dir/untracked.txt");

    CHECK(DescribeState(status.entries[0]) == L"modified");
    CHECK(DescribeState(status.entries[1]) == L"renamed, staged");
    CHECK(DescribeState(status.entries[2]) == L"conflict");
    CHECK(DescribeState(status.entries[3]) == L"untracked");

    const WorkTreeStatus unborn = ParseStatus(
        "# branch.oid (initial)\0# branch.head (detached)\0"s);
    CHECK(unborn.headSha.empty());
    CHECK(unborn.branch.empty());
}

TEST_CASE("ignore patterns are anchored and escaped") {
    CHECK(IgnorePattern(L"build/out.txt") == L"/build/out.txt");
    CHECK(IgnorePattern(L"#notes [1]*.txt") == L"/\\#notes \\[1]\\*.txt");
    CHECK(IgnorePattern(L"trailing ") == L"/trailing\\ ");
}

TEST_CASE("working tree status, staging and selective commits") {
    const TempRepo repo("gittools-tests-worktree");
    repo.Write("a.txt", "one\n");
    repo.Write("b.txt", "one\n");
    repo.Git({L"add", L"."});
    repo.Git({L"commit", L"-q", L"-m", L"base"});

    repo.Write("a.txt", "one\ntwo\nthree\n");
    repo.Write("b.txt", "changed\n");
    repo.Write("new.txt", "fresh\n");

    GitResult<WorkTreeStatus> status = LoadStatus(repo.Path());
    REQUIRE(status);
    CHECK(status->branch == L"main");
    REQUIRE(status->entries.size() == 3);
    const StatusEntry* a = Find(*status, L"a.txt");
    REQUIRE(a);
    CHECK(a->insertions.value == 2);
    CHECK(a->deletions.value == 0);

    REQUIRE(StagePaths({L"b.txt"}, repo.Path()));
    status = LoadStatus(repo.Path());
    REQUIRE(status);
    CHECK(Find(*status, L"b.txt")->IsStaged());
    REQUIRE(UnstagePaths({L"b.txt"}, true, repo.Path()));
    status = LoadStatus(repo.Path());
    REQUIRE(status);
    CHECK_FALSE(Find(*status, L"b.txt")->IsStaged());

    const GitResult<std::wstring> diff = LoadWorkTreeDiff(status->entries, true,
                                                          repo.Path());
    REQUIRE(diff);
    CHECK(diff->find(L"+three") != std::wstring::npos);
    CHECK(diff->find(L"+fresh") != std::wstring::npos);

    REQUIRE(StagePaths({L"b.txt"}, repo.Path()));
    CommitRequest request;
    request.message   = L"add a and new";
    request.paths     = {L"a.txt", L"new.txt"};
    request.untracked = {L"new.txt"};
    REQUIRE(CommitFiles(request, repo.Path()));
    CHECK(repo.Output({L"log", L"-1", L"--format=%s"}) == L"add a and new");
    CHECK(repo.Output({L"show", L"--format=", L"--name-only", L"HEAD"}) ==
          L"a.txt\nnew.txt");
    status = LoadStatus(repo.Path());
    REQUIRE(status);
    REQUIRE(status->entries.size() == 1);
    CHECK(status->entries[0].path == L"b.txt");
    CHECK(status->entries[0].IsStaged());

    CommitRequest amend;
    amend.message = L"reworded";
    amend.amend   = true;
    REQUIRE(CommitFiles(amend, repo.Path()));
    CHECK(LastCommitMessage(repo.Path()) == L"reworded");
    CHECK(repo.Output({L"rev-list", L"--count", L"HEAD"}) == L"2");

    CommitRequest nothing;
    nothing.message = L"empty";
    CHECK_FALSE(CommitFiles(nothing, repo.Path()));

    REQUIRE(RestorePaths({L"b.txt"}, repo.Path()));
    CHECK(repo.Read("b.txt") == "one\n");
    status = LoadStatus(repo.Path());
    REQUIRE(status);
    CHECK(status->entries.empty());
}

TEST_CASE("reading status and diffs leaves the index file untouched") {
    const TempRepo repo("gittools-tests-nolock");
    repo.Write("a.txt", "one\n");
    repo.Write("b.txt", "one\n");
    repo.Git({L"add", L"."});
    repo.Git({L"commit", L"-q", L"-m", L"base"});
    repo.Write("a.txt", "two\n");
    const std::filesystem::path b = std::filesystem::path(repo.Path()) / "b.txt";
    std::filesystem::last_write_time(
        b, std::filesystem::last_write_time(b) + std::chrono::hours(1));
    const std::string index = repo.Read(".git/index");

    const GitResult<WorkTreeStatus> status = LoadStatus(repo.Path());
    REQUIRE(status);
    REQUIRE(status->entries.size() == 1);
    CHECK(status->entries[0].insertions.value == 1);
    const GitResult<std::wstring> diff = LoadWorkTreeDiff(status->entries, true,
                                                          repo.Path());
    REQUIRE(diff);
    CHECK(diff->find(L"+two") != std::wstring::npos);
    CHECK(diff->find(L"b.txt") == std::wstring::npos);
    REQUIRE(LoadConflictDiff({L"a.txt", L"b.txt"}, repo.Path()));
    CHECK(repo.Read(".git/index") == index);
}

TEST_CASE("stashes can be pushed, listed, applied and dropped") {
    const TempRepo repo("gittools-tests-stash");
    repo.Write("a.txt", "one\n");
    repo.Git({L"add", L"."});
    repo.Git({L"commit", L"-q", L"-m", L"base"});

    repo.Write("a.txt", "two\n");
    repo.Write("u.txt", "untracked\n");
    StashRequest request;
    request.message          = L"my work";
    request.includeUntracked = true;
    REQUIRE(PushStash(request, repo.Path()));
    CHECK(repo.Read("a.txt") == "one\n");

    GitResult<std::vector<StashEntry>> stashes = LoadStashes(repo.Path());
    REQUIRE(stashes);
    REQUIRE(stashes->size() == 1);
    CHECK((*stashes)[0].name == L"stash@{0}");
    CHECK((*stashes)[0].subject == L"On main: my work");
    CHECK((*stashes)[0].sha.size() == 40);

    REQUIRE(ApplyStash(L"stash@{0}", false, repo.Path()));
    CHECK(repo.Read("a.txt") == "two\n");
    CHECK(repo.Read("u.txt") == "untracked\n");
    REQUIRE(DropStash(L"stash@{0}", repo.Path()));
    stashes = LoadStashes(repo.Path());
    REQUIRE(stashes);
    CHECK(stashes->empty());

    StashRequest selected;
    selected.paths = {L"a.txt"};
    REQUIRE(PushStash(selected, repo.Path()));
    CHECK(repo.Read("a.txt") == "one\n");
    CHECK(repo.Read("u.txt") == "untracked\n");
    REQUIRE(ApplyStash(L"stash@{0}", true, repo.Path()));
    CHECK(repo.Read("a.txt") == "two\n");
}

TEST_CASE("merge and rebase conflicts are reported as operations in progress") {
    const TempRepo repo("gittools-tests-conflict");
    const auto     gitDir = repo.Path() + L"/.git";
    repo.Write("f.txt", "base\n");
    repo.Git({L"add", L"."});
    repo.Git({L"commit", L"-q", L"-m", L"base"});
    repo.Git({L"switch", L"-q", L"-c", L"side"});
    repo.Write("f.txt", "side\n");
    repo.Git({L"commit", L"-q", L"-am", L"side change"});
    repo.Git({L"switch", L"-q", L"main"});
    repo.Write("f.txt", "main\n");
    repo.Git({L"commit", L"-q", L"-am", L"main change"});

    CHECK(LoadOperation(gitDir).operation == Operation::None);
    CHECK_FALSE(RunGit({L"merge", L"side"}, repo.Path()).ok());
    CHECK(LoadOperation(gitDir).operation == Operation::Merge);
    GitResult<WorkTreeStatus> status = LoadStatus(repo.Path());
    REQUIRE(status);
    REQUIRE(status->entries.size() == 1);
    CHECK(status->entries[0].conflicted);
    CHECK_FALSE(SkipOperation(Operation::Merge, repo.Path()));
    REQUIRE(AbortOperation(Operation::Merge, repo.Path()));
    CHECK(LoadOperation(gitDir).operation == Operation::None);

    CHECK_FALSE(RunGit({L"rebase", L"side"}, repo.Path()).ok());
    const OperationState rebase = LoadOperation(gitDir);
    CHECK(rebase.operation == Operation::Rebase);
    CHECK(rebase.step == 1);
    CHECK(rebase.total == 1);
    CHECK(rebase.current.find(L"main change") != std::wstring::npos);
    CHECK(DescribeOperation(rebase).starts_with(L"Rebase in progress, step 1 of 1: "));

    repo.Write("f.txt", "resolved\n");
    REQUIRE(StagePaths({L"f.txt"}, repo.Path()));
    REQUIRE(ContinueOperation(Operation::Rebase, repo.Path()));
    CHECK(LoadOperation(gitDir).operation == Operation::None);
    CHECK(repo.Output({L"log", L"-1", L"--format=%s"}) == L"main change");
    CHECK(repo.Read("f.txt") == "resolved\n");
}

TEST_CASE("the working tree row follows logs that include HEAD") {
    CHECK(RevisionsIncludeHead(L"aaa\n"));
    CHECK(RevisionsIncludeHead(L"aaa\nbbb\naaa\n"));
    CHECK(RevisionsIncludeHead(L"aaa\n^bbb\n"));
    CHECK_FALSE(RevisionsIncludeHead(L"aaa\nbbb\n"));
    CHECK_FALSE(RevisionsIncludeHead(L""));

    const TempRepo repo("gittools-tests-showshead");
    repo.Write("f.txt", "a\n");
    repo.Git({L"add", L"f.txt"});
    repo.Commit(L"first");
    repo.Git({L"branch", L"other"});
    repo.Commit(L"second");
    CHECK(LogShowsWorkTree({}, repo.Path()));
    CHECK(LogShowsWorkTree({L"--author=x", L"--"}, repo.Path()));
    CHECK(LogShowsWorkTree({L"main"}, repo.Path()));
    CHECK(LogShowsWorkTree({L"other..main"}, repo.Path()));
    CHECK(LogShowsWorkTree({L"--all"}, repo.Path()));
    CHECK_FALSE(LogShowsWorkTree({L"other"}, repo.Path()));
    CHECK_FALSE(LogShowsWorkTree({L"f.txt"}, repo.Path()));
    CHECK_FALSE(LogShowsWorkTree({L"--", L"f.txt"}, repo.Path()));
}

TEST_CASE("paths are appended to .gitignore") {
    const TempRepo repo("gittools-tests-ignore");
    repo.Write(".gitignore", "*.log");
    repo.Write("keep.tmp", "x");
    REQUIRE(IgnorePaths({L"keep.tmp"}, repo.Path()));
    CHECK(repo.Read(".gitignore") == "*.log\n/keep.tmp\n");
    const GitResult<WorkTreeStatus> status = LoadStatus(repo.Path());
    REQUIRE(status);
    REQUIRE(status->entries.size() == 1);
    CHECK(status->entries[0].path == L".gitignore");
}

TEST_CASE("push targets the upstream or the only remote") {
    const TempRepo remote("gittools-tests-push-remote");
    remote.Git({L"config", L"receive.denyCurrentBranch", L"ignore"});
    const TempRepo repo("gittools-tests-push");
    repo.Commit(L"base");
    repo.Git({L"remote", L"add", L"origin", remote.Path()});

    GitResult<PushPlan> plan = LoadPushPlan(repo.Path());
    REQUIRE(plan);
    CHECK_FALSE(plan->hasUpstream);
    CHECK(plan->remote == L"origin");
    REQUIRE(Push(*plan, plan->remote, repo.Path()));
    plan = LoadPushPlan(repo.Path());
    REQUIRE(plan);
    CHECK(plan->hasUpstream);
    repo.Commit(L"second");
    REQUIRE(Push(*plan, L"", repo.Path()));
    CHECK(remote.Output({L"log", L"-1", L"--format=%s", L"main"}) == L"second");
}
