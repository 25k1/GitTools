#include "git/Git.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <chrono>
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
