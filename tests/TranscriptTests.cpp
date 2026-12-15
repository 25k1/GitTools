#include "git/Git.hpp"
#include "git/Transcript.hpp"

#include <doctest/doctest.h>

using namespace git_tools;

TEST_CASE("git runs are appended to the transcript and set its status") {
    unsigned long long cursor = 0;
    TranscriptSince(cursor);

    REQUIRE(RunGit({L"--version"}).ok());
    const TranscriptChunk chunk = TranscriptSince(cursor);
    CHECK(chunk.text.find(L"> git --version\r\n") != std::wstring::npos);
    CHECK(chunk.text.find(L"git version") != std::wstring::npos);
    CHECK(TranscriptStatus() == L"git --version - success");

    CHECK(TranscriptSince(cursor).text.empty());

    RunGit({L"no-such-command-for-gittools-tests"});
    CHECK(TranscriptStatus() == L"git no-such-command-for-gittools-tests - failed");
}
