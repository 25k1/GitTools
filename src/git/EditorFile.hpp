#pragma once

#include <string>
#include <string_view>

namespace git_tools {

enum class EditorFileKind {
    Other,
    CommitMessage,
    MergeMessage,
    TagMessage,
    SquashMessage,
    RebaseTodo
};

[[nodiscard]] EditorFileKind KindOfEditorFile(std::wstring_view path);
[[nodiscard]] const wchar_t* EditorFileTitle(EditorFileKind kind);

struct EditorMessage {
    std::wstring text;
    std::wstring notes;
};

[[nodiscard]] EditorMessage SplitEditorMessage(std::wstring_view content,
                                               wchar_t           commentChar);
[[nodiscard]] wchar_t       CommentChar(const std::wstring& cwd);

}
