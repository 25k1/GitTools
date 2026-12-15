#include "git/Config.hpp"

#include <doctest/doctest.h>

using namespace git_tools;

TEST_CASE("IsSelfCommand recognizes gittools commands only") {
    CHECK(IsSelfCommand(L"\"/usr/bin/gittools\" log", L"log"));
    CHECK(IsSelfCommand(L"\"C:/Tools/GitTools.EXE\" diff-view", L"diff-view"));
    CHECK(IsSelfCommand(L"\"C:\\Tools\\gittools.exe\" branch", L"branch"));
    CHECK(IsSelfCommand(L"\"gittools\" log", L"log"));
    CHECK_FALSE(IsSelfCommand(L"\"/usr/bin/gittools\" log", L"pull-log"));
    CHECK_FALSE(IsSelfCommand(L"\"/usr/bin/gittools\" log --all", L"log"));
    CHECK_FALSE(IsSelfCommand(L"\"/usr/bin/other\" log", L"log"));
    CHECK_FALSE(IsSelfCommand(L"\"/opt/mygittools\" log", L"log"));
    CHECK_FALSE(IsSelfCommand(L"/usr/bin/gittools log", L"log"));
    CHECK_FALSE(IsSelfCommand(L"log --oneline --graph", L"log"));
    CHECK_FALSE(IsSelfCommand(L"\"/usr/bin/gittools", L"log"));
    CHECK_FALSE(IsSelfCommand(L"", L"log"));
}
