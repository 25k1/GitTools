#include "git/EditorFile.hpp"

#include "git/Git.hpp"
#include "util/Text.hpp"

namespace git_tools {

EditorFileKind KindOfEditorFile(std::wstring_view path) {
    const size_t            slash = path.find_last_of(L"/\\");
    const std::wstring_view name  = slash == std::wstring_view::npos
                                        ? path
                                        : path.substr(slash + 1);
    if (name == L"COMMIT_EDITMSG") return EditorFileKind::CommitMessage;
    if (name == L"MERGE_MSG") return EditorFileKind::MergeMessage;
    if (name == L"TAG_EDITMSG") return EditorFileKind::TagMessage;
    if (name == L"SQUASH_MSG") return EditorFileKind::SquashMessage;
    if (name == L"git-rebase-todo") return EditorFileKind::RebaseTodo;
    return EditorFileKind::Other;
}

const wchar_t* EditorFileTitle(EditorFileKind kind) {
    switch (kind) {
        case EditorFileKind::CommitMessage: return L"Commit message";
        case EditorFileKind::MergeMessage:  return L"Merge message";
        case EditorFileKind::TagMessage:    return L"Tag message";
        case EditorFileKind::SquashMessage: return L"Squash message";
        case EditorFileKind::RebaseTodo:    return L"Rebase";
        case EditorFileKind::Other:         break;
    }
    return L"";
}

EditorMessage SplitEditorMessage(std::wstring_view content, wchar_t commentChar) {
    EditorMessage      message;
    bool               scissors = false;
    const std::wstring cut      = std::wstring(1, commentChar) +
                             L" ------------------------ >8 ------------------------";
    ForEachLine(content, [&](std::wstring_view line) {
        if (line == cut) scissors = true;
        std::wstring& target = scissors || line.starts_with(commentChar) ? message.notes
                                                                         : message.text;
        target += line;
        target += L'\n';
    });
    message.text  = TrimRight(std::wstring_view(message.text));
    message.notes = TrimRight(std::wstring_view(message.notes));
    while (message.text.starts_with(L'\n')) message.text.erase(0, 1);
    return message;
}

wchar_t CommentChar(const std::wstring& cwd) {
    const std::wstring value = GitOutput({L"config", L"core.commentChar"}, cwd);
    return value.size() == 1 ? value.front() : L'#';
}

}
