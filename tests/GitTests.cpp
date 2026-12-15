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

TEST_CASE("the ref list orders the current branch, branches, remotes and tags") {
    const TempRepo repo;
    repo.Commit(L"base");
    repo.Git({L"branch", L"feature"});
    repo.Git({L"branch", L"zeta"});
    repo.Git({L"remote", L"add", L"origin", repo.Path()});
    repo.Git({L"update-ref", L"refs/remotes/origin/main", L"HEAD"});
    repo.Git({L"symbolic-ref", L"refs/remotes/origin/HEAD", L"refs/remotes/origin/main"});
    repo.Git({L"tag", L"v1"});
    repo.Git({L"switch", L"-q", L"zeta"});
    repo.Git({L"branch", L"--set-upstream-to=main"});
    repo.Commit(L"ahead");

    const GitResult<RefList> list = LoadRefList(repo.Path());
    REQUIRE(list);
    const std::vector<RefInfo>& refs = list->refs;
    REQUIRE(refs.size() == 5);
    CHECK(refs[0].name == L"zeta");
    CHECK(refs[0].isCurrent);
    CHECK(refs[0].upstream == L"main");
    CHECK(refs[0].tracking == L"1 ahead");
    CHECK(refs[0].subject == L"ahead");
    CHECK(refs[1].name == L"feature");
    CHECK(refs[1].tracking.empty());
    CHECK(refs[2].name == L"main");
    CHECK(refs[2].kind == RefKind::Local);
    CHECK(refs[3].name == L"origin/main");
    CHECK(refs[3].kind == RefKind::Remote);
    CHECK(RemoteOf(refs[3]) == L"origin");
    CHECK(RemoteBranchOf(refs[3]) == L"main");
    CHECK(refs[4].name == L"v1");
    CHECK(refs[4].ref == L"refs/tags/v1");
    CHECK(refs[4].kind == RefKind::Tag);
    CHECK(refs[4].date > 0);
    CHECK(list->remotes == std::vector<std::wstring>{L"origin"});
    CHECK(DefaultPushRemote(*list) == L"origin");
}

TEST_CASE("tracking state is described in words") {
    CHECK(DescribeTracking(L"", L"", L"") == L"");
    CHECK(DescribeTracking(L"origin/main", L"", L"=") == L"up to date");
    CHECK(DescribeTracking(L"origin/main", L"[gone]", L"") == L"gone");
    CHECK(DescribeTracking(L"origin/main", L"[ahead 2]", L">") == L"2 ahead");
    CHECK(DescribeTracking(L"origin/main", L"[behind 13]", L"<") == L"13 behind");
    CHECK(DescribeTracking(L"origin/main", L"[ahead 2, behind 1]", L"<>") ==
          L"2 ahead, 1 behind");
    CHECK(DescribeTracking(L"origin/main", L"[vor 4]", L">") == L"4 ahead");
}

TEST_CASE("tags sort newest first after branches") {
    const auto make = [](RefKind kind, const wchar_t* name, long long date = 0) {
        RefInfo r;
        r.kind = kind;
        r.name = name;
        r.date = date;
        return r;
    };
    std::vector<RefInfo> refs = {
        make(RefKind::Tag, L"old", 1), make(RefKind::Remote, L"origin/b"),
        make(RefKind::Tag, L"new", 5), make(RefKind::Local, L"b"),
        make(RefKind::Local, L"z"),    make(RefKind::Local, L"a"),
    };
    refs[4].isCurrent = true;
    SortRefs(refs);
    std::vector<std::wstring> names;
    for (const RefInfo& r : refs) names.push_back(r.name);
    CHECK(names ==
          std::vector<std::wstring>{L"z", L"a", L"b", L"origin/b", L"new", L"old"});
}

TEST_CASE("branches and tags can be created and deleted") {
    const TempRepo repo;
    const auto     head = [&] {
        return GitOutput({L"symbolic-ref", L"--short", L"-q", L"HEAD"}, repo.Path());
    };
    repo.Commit(L"base");
    REQUIRE(CreateBranch(L"topic", L"HEAD", true, repo.Path()));
    CHECK(head() == L"topic");
    repo.Commit(L"unmerged");
    REQUIRE(CheckoutBranch(L"main", repo.Path()));
    CHECK_FALSE(DeleteBranch(L"topic", false, repo.Path()));
    CHECK(DeleteBranch(L"topic", true, repo.Path()));
    REQUIRE(CreateBranch(L"other", L"main", false, repo.Path()));
    CHECK(head() == L"main");
    CHECK(DeleteBranch(L"other", false, repo.Path()));

    REQUIRE(CreateTag(L"light", L"HEAD", L"", repo.Path()));
    REQUIRE(CreateTag(L"annotated", L"HEAD", L"Release notes", repo.Path()));
    CHECK(GitOutput({L"cat-file", L"-t", L"annotated"}, repo.Path()) == L"tag");
    CHECK(GitOutput({L"cat-file", L"-t", L"light"}, repo.Path()) == L"commit");
    RefInfo tag;
    tag.kind = RefKind::Tag;
    tag.ref  = L"refs/tags/light";
    tag.name = L"light";
    REQUIRE(DetachAt(tag, repo.Path()));
    CHECK(head().empty());
    CHECK(DeleteTag(L"light", repo.Path()));
    CHECK_FALSE(DeleteTag(L"light", repo.Path()));

    REQUIRE(CheckoutBranch(L"main", repo.Path()));
    repo.Git({L"remote", L"add", L"origin", repo.Path()});
    repo.Git({L"update-ref", L"refs/remotes/origin/feat", L"HEAD"});
    RefInfo remote;
    remote.kind = RefKind::Remote;
    remote.ref  = L"refs/remotes/origin/feat";
    remote.name = L"origin/feat";
    REQUIRE(TrackRemoteBranch(remote, repo.Path()));
    CHECK(head() == L"feat");
    CHECK(GitOutput({L"rev-parse", L"--abbrev-ref", L"feat@{upstream}"}, repo.Path()) ==
          L"origin/feat");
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

    ProcessCanceller            idle;
    const GitResult<CommitList> full = StartCommitLog({}, repo.Path(), 1000000, &idle);
    REQUIRE(full);
    CHECK(full->count == 1);
}

TEST_CASE("log arguments the list cannot show are dropped before pathspecs") {
    const std::vector<std::wstring> args = {
        L"--graph", L"-p",   L"--stat=80", L"-U5",     L"--format=%s", L"--author=x",
        L"-5",      L"main", L"--",        L"--graph", L"-p",
    };
    CHECK(StripUnsupportedLogArgs(args) == std::vector<std::wstring>{L"--author=x", L"-5",
                                                                     L"main", L"--",
                                                                     L"--graph", L"-p"});
    CHECK(StripUnsupportedLogArgs({L"-U", L"-Ux"}) ==
          std::vector<std::wstring>{L"-U", L"-Ux"});
}

TEST_CASE("the log filter adds its options before pathspecs") {
    CHECK(WithFilter({L"main", L"--", L"src"}, {}) ==
          std::vector<std::wstring>{L"main", L"--", L"src"});
    CHECK(WithFilter({L"main", L"--", L"src"}, {L"fix", L"ann", L"2024-01-02", L""}) ==
          std::vector<std::wstring>{L"main", L"--regexp-ignore-case", L"--fixed-strings",
                                    L"--grep=fix", L"--author=ann",
                                    L"--since=2024-01-02 00:00:00", L"--", L"src"});
    CHECK(WithFilter({}, {L"", L"", L"", L"2024-03-04"}) ==
          std::vector<std::wstring>{L"--until=2024-03-04 23:59:59"});
}

TEST_CASE("message and author filters match plain text ignoring case") {
    const TempRepo repo;
    repo.Commit(L"Fix the [parser]");
    repo.Commit(L"other");
    const GitResult<CommitList> log = StartCommitLog(
        WithFilter({}, {L"fix THE [PARSER]", L"test USER", L"", L""}), repo.Path());
    REQUIRE(log);
    CHECK(log->count == 1);
}

TEST_CASE("a commit search loads more of the log until it finds a match") {
    const TempRepo repo;
    for (const wchar_t* subject :
         {L"alpha one", L"beta", L"Alpha two", L"gamma", L"delta"}) {
        repo.Commit(subject);
    }
    const GitResult<CommitList> log = StartCommitLog({}, repo.Path(), 1);
    REQUIRE(log);
    CommitLoader&    loader = *log->loader;
    ProcessCanceller cancel;
    const auto       find = [&](std::optional<size_t> from, bool forward, bool wrap,
                          std::wstring text, bool matchCase) {
        return SearchCommits(loader,
                                   {from, forward, wrap,
                              [&, text](size_t i) {
            return CommitMatches(loader.Fetch(i, cancel), text, matchCase);
        }},
                                   cancel);
    };

    CHECK(find(0, true, false, L"alpha", false) == 2);
    CHECK(loader.Loaded() >= 3);
    CHECK(find(2, true, false, L"alpha", false) == 4);
    CHECK(find(4, true, false, L"alpha", false) == std::nullopt);
    CHECK(find(4, true, true, L"alpha", false) == 2);
    CHECK(find(4, false, false, L"alpha", false) == 2);
    CHECK(find(2, false, true, L"alpha", false) == 4);
    CHECK(find(std::nullopt, true, false, L"Alpha", true) == 2);
    CHECK(find(std::nullopt, true, false, L"test user", false) == 0);

    const std::wstring sha = loader.Sha(3);
    CHECK(find(std::nullopt, true, false, sha.substr(0, 7), false) == 3);
    CHECK(find(std::nullopt, true, false, sha.substr(1, 7), false) == std::nullopt);

    const GitResult<std::wstring> resolved = ResolveCommit(L"HEAD~3", repo.Path());
    REQUIRE(resolved);
    CHECK(*resolved == sha);
    CHECK_FALSE(ResolveCommit(L"missing", repo.Path()));
    CHECK_FALSE(ResolveCommit(L"--all", repo.Path()));

    cancel.Cancel();
    CHECK(find(0, true, true, L"alpha", false) == std::nullopt);
}
