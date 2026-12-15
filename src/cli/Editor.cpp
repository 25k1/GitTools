#include "cli/Editor.hpp"

#include "cli/Rebase.hpp"
#include "git/Config.hpp"
#include "git/EditorFile.hpp"
#include "git/Rebase.hpp"
#include "ui/MessageEditor.hpp"
#include "util/System.hpp"

#include <string>

namespace git_tools {

namespace {

constexpr wchar_t kEditorCommand[]     = L"editor";
constexpr wchar_t kCoreEditorKey[]     = L"core.editor";
constexpr wchar_t kPreviousEditorKey[] = L"gittools.previouseditor";

#ifdef _WIN32
constexpr wchar_t kDefaultEditor[] = L"notepad";
#else
constexpr wchar_t kDefaultEditor[] = L"vi";
#endif

int PassToPreviousEditor(const std::wstring& path) {
    std::wstring editor = GlobalConfigGet(kPreviousEditorKey);
    if (editor.empty()) editor = kDefaultEditor;
    const ProcessResult r = RunGit({L"-c", std::wstring(kCoreEditorKey) + L"=" + editor,
                                    L"config", L"--edit", L"--file", path},
                                   CurrentDirectory(), StdioMode::Inherit);
    return r.started ? r.exitCode : 1;
}

}

int RunTodoCapture(int argc, wchar_t** argv) {
    if (argc < 4) return 1;
    const std::string todo = ReadFileBytes(argv[3]);
    if (!WriteFileBytes(argv[2], todo)) return 1;
    return WriteFileBytes(argv[3], {}) ? 0 : 1;
}

int RunWriteTodo(int argc, wchar_t** argv) {
    if (argc < 4) return 1;
    const std::string todo = ReadFileBytes(argv[2]);
    RemoveFile(argv[2]);
    if (todo.empty()) return 1;
    return WriteFileBytes(argv[3], todo) ? 0 : 1;
}

int RunEditor(int argc, wchar_t** argv) {
    if (argc < 3) {
        WriteErr(L"gittools editor is git's editor: gittools install-editor sets it up.");
        return 1;
    }
    const std::wstring path = argv[argc - 1];
    switch (KindOfEditorFile(path)) {
        case EditorFileKind::CommitMessage:
        case EditorFileKind::MergeMessage:
        case EditorFileKind::TagMessage:
        case EditorFileKind::SquashMessage: return EditMessageFile(path);
        case EditorFileKind::RebaseTodo:    return EditRebaseTodo(path);
        case EditorFileKind::Other:         break;
    }
    return PassToPreviousEditor(path);
}

int RunInstallEditor() {
    const std::wstring command = SelfCommand(kEditorCommand);
    if (command.empty()) {
        WriteErr(kNoExecutablePath);
        return 1;
    }
    const std::wstring current = GlobalConfigGet(kCoreEditorKey);
    if (!IsSelfCommand(current, kEditorCommand)) {
        if (const auto saved = GlobalConfigSet(kPreviousEditorKey, current);
            !current.empty() && !saved) {
            WriteErr(saved.error().message);
            return 1;
        }
    }
    if (const auto set = GlobalConfigSet(kCoreEditorKey, command); !set) {
        WriteErr(set.error().message);
        return 1;
    }
    WriteOut(L"git now opens commit, merge and tag messages and rebase lists in gittools "
             L"(core.editor, --global).");
    WriteOut(L"Other files still open in the previous editor.");
    WriteOut(L"Remove with:  gittools uninstall-editor");
    return 0;
}

int RunUninstallEditor() {
    if (!IsSelfCommand(GlobalConfigGet(kCoreEditorKey), kEditorCommand)) {
        WriteOut(L"gittools is not git's editor.");
        return 0;
    }
    const std::wstring previous = GlobalConfigGet(kPreviousEditorKey);
    const bool         restored = previous.empty()
                                      ? GlobalConfigUnset(kCoreEditorKey)
                                      : GlobalConfigSet(kCoreEditorKey, previous).has_value();
    if (!restored) {
        WriteErr(L"Failed to restore core.editor in the global git config.");
        return 1;
    }
    GlobalConfigUnset(kPreviousEditorKey);
    WriteOut(previous.empty() ? std::wstring(L"core.editor is unset again.")
                              : L"core.editor is " + previous + L" again.");
    return 0;
}

}
