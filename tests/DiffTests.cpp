#include "git/Diff.hpp"
#include "util/Text.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace git_tools;

namespace {

constexpr wchar_t kTwoFiles[] = L"diff --git a/src/a.cpp b/src/a.cpp\n"
                                L"index 1111111..2222222 100644\n"
                                L"--- a/src/a.cpp\n"
                                L"+++ b/src/a.cpp\n"
                                L"@@ -1,3 +1,4 @@\n"
                                L" first\n"
                                L"-second\n"
                                L"+second changed\n"
                                L"+inserted\n"
                                L" third\n"
                                L"diff --git a/new.txt b/new.txt\n"
                                L"new file mode 100644\n"
                                L"--- /dev/null\n"
                                L"+++ b/new.txt\n"
                                L"@@ -0,0 +1 @@\n"
                                L"+hello\n";

}

TEST_CASE("SplitFileDiffs finds each file with its counts and kind") {
    const std::vector<FileDiff> files = SplitFileDiffs(kTwoFiles);
    REQUIRE(files.size() == 2);

    CHECK(files[0].change.path == L"src/a.cpp");
    CHECK(files[0].change.oldPath.empty());
    CHECK(files[0].change.kind == FileChangeKind::Modified);
    CHECK(files[0].change.insertions == LineCount::Of(2));
    CHECK(files[0].change.deletions == LineCount::Of(1));
    CHECK(files[0].line == 0);
    CHECK(files[0].offset == 0);

    CHECK(files[1].change.path == L"new.txt");
    CHECK(files[1].change.kind == FileChangeKind::Added);
    CHECK(files[1].change.insertions == LineCount::Of(1));
    CHECK(files[1].change.deletions == LineCount::Of(0));
    CHECK(files[1].line == 10);
    CHECK(files[0].offset + files[0].length == files[1].offset);
}

TEST_CASE("SplitFileDiffs reads renames and binary files") {
    const std::vector<FileDiff> files = SplitFileDiffs(
        L"diff --git a/old name.txt b/new name.txt\n"
        L"similarity index 90%\n"
        L"rename from old name.txt\n"
        L"rename to new name.txt\n"
        L"diff --git a/logo.png b/logo.png\n"
        L"Binary files a/logo.png and b/logo.png differ\n");
    REQUIRE(files.size() == 2);
    CHECK(files[0].change.kind == FileChangeKind::Renamed);
    CHECK(files[0].change.oldPath == L"old name.txt");
    CHECK(files[0].change.path == L"new name.txt");
    CHECK(files[1].change.insertions == LineCount::Binary());
    CHECK(files[1].change.deletions == LineCount::Binary());
}

TEST_CASE("SplitFileDiffs unquotes octal-escaped paths") {
    const std::vector<FileDiff> files = SplitFileDiffs(
        L"diff --git \"a/caf\\303\\251.txt\" \"b/caf\\303\\251.txt\"\n");
    REQUIRE(files.size() == 1);
    CHECK(files[0].change.path == L"caf\u00E9.txt");
}

TEST_CASE("SeparateFileDiffs puts blank lines between files") {
    const std::wstring separated = SeparateFileDiffs(kTwoFiles);
    CHECK(separated.find(L" third\n\n\ndiff --git a/new.txt") != std::wstring::npos);
    CHECK(separated.starts_with(L"diff --git a/src/a.cpp"));
}

TEST_CASE("LocateInDiff maps a diff line to the new file line") {
    const std::wstring          text  = kTwoFiles;
    const std::vector<FileDiff> files = SplitFileDiffs(text);

    const DiffLocation inserted = LocateInDiff(text, files, 8);
    CHECK(inserted.path == L"src/a.cpp");
    CHECK(inserted.line == 3);
    CHECK(inserted.content == L"inserted");

    const DiffLocation header = LocateInDiff(text, files, 1);
    CHECK(header.path == L"src/a.cpp");
    CHECK(header.line == 0);

    const DiffLocation added = LocateInDiff(text, files, 15);
    CHECK(added.path == L"new.txt");
    CHECK(added.line == 1);
    CHECK(added.content == L"hello");
}

TEST_CASE("MarkerWidths covers only hunk body lines") {
    const std::vector<std::wstring> lines = {
        L"diff --git a/x b/x",
        L"--- a/x",
        L"+++ b/x",
        L"@@ -1 +1 @@",
        L"-old",
        L"+new",
        L" same",
    };
    CHECK(MarkerWidths(lines) == std::vector<size_t>{0, 0, 0, 0, 1, 1, 1});
}

TEST_CASE("diff landmarks mark files, hunks and the start of each change block") {
    const std::vector<std::wstring> lines = {
        L"diff --git a/x b/x",
        L"--- a/x",
        L"+++ b/x",
        L"@@ -1,4 +1,4 @@",
        L" same",
        L"-old",
        L"+new",
        L" same",
        L"+added",
        L"@@ -9 +9 @@",
        L"-gone",
        L"diff --git a/y b/y",
        L"+++ b/y",
        L"@@ -0,0 +1 @@",
        L"+first",
    };
    const DiffLandmarks marks = FindLandmarks(lines);
    CHECK(marks.files == std::vector<size_t>{0, 11});
    CHECK(marks.hunks == std::vector<size_t>{3, 9, 13});
    CHECK(marks.changes == std::vector<size_t>{5, 8, 10, 14});
}

TEST_CASE("NextLandmark moves forward and back and wraps only when asked") {
    const std::vector<size_t> marks = {3, 9, 13};
    CHECK(NextLandmark(marks, 0, true, false) == 3);
    CHECK(NextLandmark(marks, 3, true, false) == 9);
    CHECK(NextLandmark(marks, 13, true, false) == std::nullopt);
    CHECK(NextLandmark(marks, 13, true, true) == 3);
    CHECK(NextLandmark(marks, 9, false, false) == 3);
    CHECK(NextLandmark(marks, 10, false, false) == 9);
    CHECK(NextLandmark(marks, 3, false, false) == std::nullopt);
    CHECK(NextLandmark(marks, 3, false, true) == 13);
    CHECK(NextLandmark({}, 3, true, true) == std::nullopt);
}

TEST_CASE("NumberDiffLines gives each body line its old and new line") {
    std::vector<std::wstring> lines;
    for (std::wstring_view line : Split(SeparateFileDiffs(kTwoFiles), L'\n')) {
        lines.emplace_back(line);
    }
    const std::vector<DiffLineNumber> numbers = NumberDiffLines(lines);
    REQUIRE(numbers.size() == lines.size());
    CHECK(numbers[0].file == 0);
    CHECK(numbers[4].newLine == 0);
    CHECK((numbers[5].oldLine == 1 && numbers[5].newLine == 1));
    CHECK((numbers[6].oldLine == 2 && numbers[6].newLine == 0));
    CHECK((numbers[7].oldLine == 0 && numbers[7].newLine == 2));
    CHECK((numbers[8].oldLine == 0 && numbers[8].newLine == 3));
    CHECK((numbers[9].oldLine == 3 && numbers[9].newLine == 4));
    CHECK((numbers[10].oldLine == 0 && numbers[10].newLine == 0));
    CHECK(numbers[12].file == 1);
    CHECK(
        (numbers[17].file == 1 && numbers[17].newLine == 1 && numbers[17].oldLine == 0));
}
