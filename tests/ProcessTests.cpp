#include "git/Git.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <thread>

#ifdef _WIN32
#include "platform/win/CommandLine.hpp"
#endif

using namespace git_tools;

TEST_CASE("FindOnPath resolves programs to absolute paths") {
#ifdef _WIN32
    const std::wstring git = FindOnPath(L"git.exe");
    CHECK(git.size() > 2);
    CHECK(git[1] == L':');
#else
    const std::wstring git = FindOnPath(L"git");
    CHECK(git.starts_with(L"/"));
#endif
    CHECK(FindOnPath(L"no-such-program-for-gittools-tests").empty());
}

TEST_CASE("git can be run and its output captured") {
    const ProcessResult r = RunGit({L"--version"});
    REQUIRE(r.started);
    CHECK(r.ok());
    CHECK(r.stdoutText.starts_with("git version"));
}

TEST_CASE("a failing git command reports its exit code and stderr") {
    const ProcessResult r = RunGit({L"no-such-command-for-gittools-tests"});
    REQUIRE(r.started);
    CHECK_FALSE(r.ok());
    CHECK(r.exitCode != 0);
    CHECK_FALSE(r.stderrText.empty());
}

#ifdef _WIN32
TEST_CASE("command line arguments are quoted for CreateProcess") {
    CHECK(BuildCommandLine(L"git", {L"log", L"a b", L""}) == L"git log \"a b\" \"\"");
    CHECK(BuildCommandLine(L"git", {L"say \"hi\""}) == L"git \"say \\\"hi\\\"\"");
    CHECK(BuildCommandLine(L"git", {L"dir\\ with\\"}) == L"git \"dir\\ with\\\\\"");
    CHECK(BuildCommandLine(L"git", {L"C:\\path\\"}) == L"git C:\\path\\");
}
#endif

#ifndef _WIN32
TEST_CASE("cancelling kills the child's own children too") {
    ProcessCanceller    cancel;
    std::thread         canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel.Cancel();
    });
    const auto          start = std::chrono::steady_clock::now();
    const ProcessResult r = RunProcess(L"/bin/sh", {L"-c", L"sleep 30 & sleep 30"}, L"",
                                       StdioMode::Capture, &cancel);
    canceller.join();
    CHECK(r.started);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
}
#endif

TEST_CASE("standard input is passed to the child") {
    const std::string   input = "hello\n";
    const ProcessResult r = RunGit({L"hash-object", L"--stdin"}, L"", StdioMode::Capture,
                                   nullptr, {}, &input);
    REQUIRE(r.ok());
    CHECK(r.stdoutText == "ce013625030ba8dba906f756967f9e9ca394464a\n");
}

TEST_CASE("the stdout sink receives output instead of the result") {
    std::string         streamed;
    const ProcessResult r = RunGit(
        {L"--version"}, L"", StdioMode::Capture, nullptr,
        [&](std::string_view bytes) { streamed.append(bytes); });
    REQUIRE(r.ok());
    CHECK(streamed.starts_with("git version"));
    CHECK(r.stdoutText.empty());
}

TEST_CASE("a missing executable is reported as not started") {
    const ProcessResult r = RunProcess(L"no-such-program-for-gittools-tests", {}, L"");
    CHECK_FALSE(r.started);
    CHECK_FALSE(r.errorMessage.empty());
}

#ifndef _WIN32
TEST_CASE("the child runs in the requested directory") {
    const ProcessResult r = RunProcess(L"/bin/sh", {L"-c", L"pwd -P"}, L"/");
    REQUIRE(r.ok());
    CHECK(r.stdoutText == "/\n");
}

TEST_CASE("a missing working directory is reported as not started") {
    const ProcessResult r = RunProcess(L"/bin/sh", {L"-c", L"true"},
                                       L"/no-such-dir-for-gittools-tests");
    CHECK_FALSE(r.started);
    CHECK_FALSE(r.errorMessage.empty());
}

TEST_CASE("large stdout and stderr are drained together") {
    const ProcessResult r = RunProcess(
        L"/bin/sh",
        {L"-c", L"head -c 3000000 /dev/zero >&2; head -c 3000000 /dev/zero; echo x >&2"},
        L"");
    REQUIRE(r.ok());
    CHECK(r.stdoutText.size() == 3000000);
    CHECK(r.stderrText.size() == 3000002);
}

TEST_CASE("large input and output do not deadlock") {
    const std::string   input(4000000, 'a');
    const ProcessResult r = RunProcess(L"/bin/cat", {}, L"", StdioMode::Capture, nullptr,
                                       {}, &input);
    REQUIRE(r.ok());
    CHECK(r.stdoutText == input);
}

TEST_CASE("a child killed by a signal exits with 128 + signal") {
    const ProcessResult r = RunProcess(L"/bin/sh", {L"-c", L"kill -TERM $$"}, L"");
    REQUIRE(r.started);
    CHECK(r.exitCode == 128 + 15);
}

TEST_CASE("children get the default SIGPIPE action") {
    const ProcessResult r = RunProcess(L"/bin/sh", {L"-c", L"yes | head -c 1 >/dev/null"},
                                       L"");
    REQUIRE(r.ok());
    CHECK(r.stderrText.empty());
}

TEST_CASE("inherited stdio still reports the exit code") {
    const ProcessResult r = RunProcess(L"/bin/sh", {L"-c", L"exit 3"}, L"",
                                       StdioMode::Inherit);
    REQUIRE(r.started);
    CHECK(r.exitCode == 3);
    CHECK(r.stdoutText.empty());
}

TEST_CASE("a child without input reads end of file") {
    const ProcessResult r = RunProcess(L"/bin/cat", {}, L"");
    REQUIRE(r.ok());
    CHECK(r.stdoutText.empty());
}
#endif

TEST_CASE("OpenRepo finds the work tree, or the git dir when outside it") {
    namespace fs        = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "gittools-tests-open-repo";
    fs::remove_all(base);
    fs::create_directories(base);
    REQUIRE(RunGit({L"init", L"-q", base.wstring()}).ok());
    const fs::path previous = fs::current_path();

    fs::current_path(base);
    const RepoContext top = OpenRepo();
    CHECK(top.ok());
    CHECK(fs::equivalent(top.root, base));
    CHECK(fs::equivalent(top.workTree, base));

    fs::current_path(base / ".git");
    const RepoContext inside = OpenRepo();
    CHECK(inside.ok());
    CHECK(inside.workTree.empty());
    CHECK(fs::equivalent(inside.root, base / ".git"));

    fs::current_path(previous);
    fs::remove_all(base);
}
