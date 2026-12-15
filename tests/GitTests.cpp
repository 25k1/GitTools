#include "git/Git.hpp"
#include "git/Transcript.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>

using namespace git_tools;
namespace fs = std::filesystem;

namespace {

class TempRepo {
public:
    TempRepo() : path_(fs::temp_directory_path() / "gittools-tests-repo") {
        fs::remove_all(path_);
        fs::create_directories(path_);
        Git({L"init", L"-q", L"-b", L"main"});
    }

    ~TempRepo() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    TempRepo(const TempRepo&)            = delete;
    TempRepo& operator=(const TempRepo&) = delete;

    std::wstring Path() const { return path_.wstring(); }

    void Git(std::vector<std::wstring> args) const {
        REQUIRE(RunGit(Concat({L"-c", L"user.name=Test User", L"-c",
                               L"user.email=test@example.com"},
                              args),
                       Path())
                    .ok());
    }

    void Commit(const std::wstring& subject) const {
        Git({L"commit", L"-q", L"--allow-empty", L"-m", subject});
    }

private:
    fs::path path_;
};

}

TEST_CASE("OpenRepo finds the work tree, or the git dir when outside it") {
    const TempRepo repo;
    const fs::path previous = fs::current_path();

    fs::current_path(repo.Path());
    const GitResult<RepoContext> top = OpenRepo();
    REQUIRE(top);
    CHECK(fs::equivalent(top->root, repo.Path()));
    CHECK(fs::equivalent(top->workTree, repo.Path()));

    fs::current_path(fs::path(repo.Path()) / ".git");
    const GitResult<RepoContext> inside = OpenRepo();
    REQUIRE(inside);
    CHECK(inside->workTree.empty());
    CHECK(fs::equivalent(inside->root, fs::path(repo.Path()) / ".git"));

    fs::current_path(previous);
}

TEST_CASE("the commit log reads every field of each commit") {
    const TempRepo repo;
    repo.Commit(L"first");
    repo.Commit(L"second with | and \u00E9");

    const GitResult<CommitList> log = StartCommitLog({}, repo.Path());
    REQUIRE(log);
    REQUIRE(log->count == 2);
    const Commit newest = log->loader->At(0);
    CHECK(newest.subject == L"second with | and \u00E9");
    CHECK(newest.author == L"Test User");
    CHECK(newest.authorEmail == L"test@example.com");
    CHECK(newest.fullSha.size() == 40);
    CHECK(newest.fullSha.starts_with(newest.shortSha));
    CHECK(newest.date.size() == 19);
    CHECK(log->loader->At(1).subject == L"first");
    CHECK(log->loader->IndexOf(newest.fullSha) == 0);
}

TEST_CASE("the branch list marks the current branch and skips HEAD aliases") {
    const TempRepo repo;
    repo.Commit(L"base");
    repo.Git({L"branch", L"feature"});

    const GitResult<std::vector<Branch>> list = LoadBranchList(repo.Path());
    REQUIRE(list);
    REQUIRE((*list).size() == 2);
    CHECK((*list)[0].name == L"feature");
    CHECK_FALSE((*list)[0].isCurrent);
    CHECK((*list)[1].name == L"main");
    CHECK((*list)[1].isCurrent);
    CHECK((*list)[1].subject == L"base");
    CHECK_FALSE((*list)[1].isRemote);
}

TEST_CASE("the commit details loader delivers the requested commit") {
    const TempRepo repo;
    repo.Commit(L"details");
    const std::wstring head = GitOutput({L"rev-parse", L"HEAD"}, repo.Path());

    std::mutex                     mu;
    std::condition_variable        done;
    std::shared_ptr<CommitDetails> result;
    int                            resultToken = -1;
    {
        CommitDetailsLoader loader(
            repo.Path(), [&](int token, std::shared_ptr<CommitDetails> details) {
            std::lock_guard lock(mu);
            resultToken = token;
            result      = std::move(details);
            done.notify_all();
        });
        loader.Invalidate();
        loader.Load(head);
        std::unique_lock lock(mu);
        REQUIRE(done.wait_for(lock, std::chrono::seconds(30),
                              [&] { return result != nullptr; }));
        CHECK(loader.IsCurrent(resultToken));
    }
    CHECK(result->sha == head);
    CHECK(result->message == L"details");
}

TEST_CASE("a commit details loader can be destroyed while idle or loading") {
    const TempRepo repo;
    repo.Commit(L"x");
    for (int i = 0; i < 20; ++i) {
        CommitDetailsLoader loader(repo.Path(),
                                   [](int, std::shared_ptr<CommitDetails>) {});
        if (i % 2) loader.Load(L"HEAD");
    }
}

TEST_CASE("git failures come back as errors with git's message") {
    const TempRepo    repo;
    const GitResult<> checkout = CheckoutBranch(L"no-such-branch", repo.Path());
    REQUIRE_FALSE(checkout);
    CHECK(checkout.error().message.starts_with(
        L"git checkout no-such-branch failed (exit "));

    const GitResult<CommitList> log = StartCommitLog({L"no-such-revision"}, repo.Path());
    REQUIRE_FALSE(log);
    CHECK(log.error().message.find(L"git log failed") != std::wstring::npos);
}

TEST_CASE("large git output is truncated in the transcript") {
    const TempRepo      repo;
    const std::string   blob(100000, 'a');
    const ProcessResult stored = RunGit({L"hash-object", L"-w", L"--stdin"}, repo.Path(),
                                        StdioMode::Capture, nullptr, {}, &blob);
    REQUIRE(stored.ok());

    unsigned long long cursor = 0;
    TranscriptSince(cursor);
    REQUIRE(RunGit({L"cat-file", L"-p", Utf8ToWide(TrimRight(stored.stdoutText))},
                   repo.Path())
                .ok());
    const std::wstring text = TranscriptSince(cursor).text;
    CHECK(text.find(L"... (output truncated)") != std::wstring::npos);
    CHECK(text.size() < 10000);
}

TEST_CASE("commit stats are matched to their commit by hash") {
    const TempRepo repo;
    { std::ofstream(fs::path(repo.Path()) / "a.txt") << "one\ntwo\nthree\n"; }
    repo.Git({L"add", L"a.txt"});
    repo.Commit(L"add a");
    { std::ofstream(fs::path(repo.Path()) / "a.txt") << "one\n"; }
    repo.Git({L"commit", L"-q", L"-a", L"-m", L"remove lines"});

    const GitResult<CommitList> log = StartCommitLog({}, repo.Path());
    REQUIRE(log);
    REQUIRE(log->count == 2);
    const std::wstring newest = log->loader->Sha(0);
    const std::wstring oldest = log->loader->Sha(1);

    CommitStatsLoader stats({}, repo.Path(), std::chrono::milliseconds(5000));
    const std::optional<CommitStat> removed = stats.At(0, newest, true);
    REQUIRE(removed);
    CHECK(removed->insertions == 0);
    CHECK(removed->deletions == 2);
    const std::optional<CommitStat> added = stats.At(1, oldest, true);
    REQUIRE(added);
    CHECK(added->insertions == 3);
    CHECK(stats.Has(1));
    CHECK_FALSE(stats.At(0, oldest, false));
    CHECK_FALSE(stats.At(5, newest, false));
}

TEST_CASE("a cancelled commit log start reports an error") {
    const TempRepo repo;
    repo.Commit(L"only");
    ProcessCanceller cancel;
    cancel.Cancel();
    const GitResult<CommitList> log = StartCommitLog({}, repo.Path(), 1000000, &cancel);
    CHECK_FALSE(log);

    ProcessCanceller idle;
    const GitResult<CommitList> full = StartCommitLog({}, repo.Path(), 1000000, &idle);
    REQUIRE(full);
    CHECK(full->count == 1);
}
