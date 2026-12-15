#include "git/Git.hpp"

#include <doctest/doctest.h>

#ifdef _WIN32
#include "platform/win/CommandLine.hpp"
#endif

using namespace git_tools;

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
