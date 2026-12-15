#include "git/EditorFile.hpp"

#include <doctest/doctest.h>

using namespace git_tools;

TEST_CASE("git editor files are recognised by name") {
    CHECK(KindOfEditorFile(L"C:/repo/.git/COMMIT_EDITMSG") ==
          EditorFileKind::CommitMessage);
    CHECK(KindOfEditorFile(L"/r/.git/rebase-merge/git-rebase-todo") ==
          EditorFileKind::RebaseTodo);
    CHECK(KindOfEditorFile(L"C:\\repo\\.git\\MERGE_MSG") == EditorFileKind::MergeMessage);
    CHECK(KindOfEditorFile(L"/tmp/notes.txt") == EditorFileKind::Other);
}

TEST_CASE("editor messages are split into text and git's comments") {
    const EditorMessage message = SplitEditorMessage(L"\nSubject\n\nBody line\n"
                                                     L"# Please enter the message\n"
                                                     L"#\tmodified: a.txt\n"
                                                     L"# ------------------------ >8 "
                                                     L"------------------------\n"
                                                     L"diff --git a/a.txt b/a.txt\n",
                                                     L'#');
    CHECK(message.text == L"Subject\n\nBody line");
    CHECK(message.notes == L"# Please enter the message\n#\tmodified: a.txt\n"
                           L"# ------------------------ >8 ------------------------\n"
                           L"diff --git a/a.txt b/a.txt");
    CHECK(SplitEditorMessage(L"; note\ntext\n", L';').text == L"text");
}
