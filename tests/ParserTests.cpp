#include "git/Parsers.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;
using namespace std::string_literals;

TEST_CASE("ParseLineCount reads numstat fields") {
    CHECK(ParseLineCount("12") == LineCount::Of(12));
    CHECK(ParseLineCount("-") == LineCount::Binary());
    CHECK(ParseLineCount("") == LineCount());
    CHECK(ParseLineCount("x") == LineCount());
    CHECK(ParseLineCount("99999999999") == LineCount::Of(kMaxLineCount));
}

TEST_CASE("ParseShortStat reads every combination git prints") {
    const CommitStat both = ParseShortStat(
        " 2 files changed, 39 insertions(+), 15 deletions(-)");
    CHECK(both.insertions == 39);
    CHECK(both.deletions == 15);

    const CommitStat added = ParseShortStat(" 1 file changed, 1 insertion(+)");
    CHECK(added.insertions == 1);
    CHECK(added.deletions == 0);

    const CommitStat removed = ParseShortStat(" 1 file changed, 3 deletions(-)");
    CHECK(removed.insertions == 0);
    CHECK(removed.deletions == 3);
}

TEST_CASE("ParseCommitDetails reads -z raw and numstat output") {
    const std::string output =
        "second\n\nbody line\n\0\0\n"
        ":000000 100644 0000000 bdc955b A\0bin.dat\0"
        ":100644 100644 de98044 a7bc997 R050\0caf\xC3\xA9.txt\0new name.txt\0"
        ":100644 100644 587be6b b77b4eb M\0plain.txt\0"
        "-\t-\tbin.dat\0"
        "2\t1\t\0caf\xC3\xA9.txt\0new name.txt\0"
        "1\t0\tplain.txt\0"s;
    const CommitDetails details = ParseCommitDetails(output);

    CHECK(details.message == L"second\n\nbody line");
    REQUIRE(details.changes.size() == 3);

    CHECK(details.changes[0].kind == FileChangeKind::Added);
    CHECK(details.changes[0].path == L"bin.dat");
    CHECK(details.changes[0].insertions == LineCount::Binary());

    CHECK(details.changes[1].kind == FileChangeKind::Renamed);
    CHECK(details.changes[1].kindChar == L'R');
    CHECK(details.changes[1].oldPath == L"caf\u00E9.txt");
    CHECK(details.changes[1].path == L"new name.txt");
    CHECK(details.changes[1].insertions == LineCount::Of(2));
    CHECK(details.changes[1].deletions == LineCount::Of(1));

    CHECK(details.changes[2].kind == FileChangeKind::Modified);
    CHECK(details.changes[2].path == L"plain.txt");
    CHECK(details.changes[2].insertions == LineCount::Of(1));
    CHECK(details.changes[2].deletions == LineCount::Of(0));
}

TEST_CASE("ParseCommitDetails keeps quotes and tabs in paths") {
    const std::string   output  = "msg\n\0\0\n"
                                  ":000000 100644 0000000 b680253 A\0a \"q\"\tb.txt\0"
                                  "1\t0\ta \"q\"\tb.txt\0"s;
    const CommitDetails details = ParseCommitDetails(output);
    REQUIRE(details.changes.size() == 1);
    CHECK(details.changes[0].path == L"a \"q\"\tb.txt");
    CHECK(details.changes[0].insertions == LineCount::Of(1));
}

TEST_CASE("ParseCommitDetails handles commits without changes") {
    const CommitDetails details = ParseCommitDetails("empty\n\0\0"s);
    CHECK(details.message == L"empty");
    CHECK(details.changes.empty());
}

TEST_CASE("ParseConfigSection reads -z records of one section") {
    using namespace std::string_view_literals;
    const auto entries = ParseConfigSection(
        "gittools.Editor\ncode --wait\0gittools.debug\0other.key\nx\0"
        "gittools.msg\nline one\nline two \0gittools.editor\nvim\0gittools.\nbad\0"sv,
        L"gittools.");
    CHECK(entries.size() == 3);
    CHECK(entries.at(L"editor") == L"vim");
    CHECK(entries.at(L"debug").empty());
    CHECK(entries.at(L"msg") == L"line one\nline two ");
    CHECK_FALSE(entries.contains(L"key"));
}

TEST_CASE("ParseRepoPaths splits git dir and work tree") {
    const RepoPaths both = ParseRepoPaths("/r/.git\n/r\n");
    CHECK(both.gitDir == L"/r/.git");
    CHECK(both.workTree == L"/r");
    const RepoPaths bare = ParseRepoPaths("/r.git\n");
    CHECK(bare.gitDir == L"/r.git");
    CHECK(bare.workTree.empty());
    const RepoPaths windows = ParseRepoPaths("C:/r/.git\r\nC:/r\r\n");
    CHECK(windows.gitDir == L"C:/r/.git");
    CHECK(windows.workTree == L"C:/r");
    CHECK(ParseRepoPaths("").gitDir.empty());
}
