#pragma once

#include "git/Git.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

enum class TodoAction { Pick, Reword, Edit, Squash, Fixup, Drop, Other };

struct TodoItem {
    TodoAction                  action = TodoAction::Pick;
    std::wstring                sha;
    std::wstring                fullSha;
    std::wstring                subject;
    std::wstring                message;
    std::wstring                original;
    std::wstring                raw;
    std::optional<std::wstring> combined;

    [[nodiscard]] bool IsCommit() const { return action != TodoAction::Other; }
};

[[nodiscard]] const wchar_t*            ActionName(TodoAction action);
[[nodiscard]] std::optional<TodoAction> ActionFromLetter(wchar_t letter);
[[nodiscard]] bool                      TakesMessage(TodoAction action);

[[nodiscard]] std::vector<TodoItem> ParseTodo(std::wstring_view text);
[[nodiscard]] std::wstring          CheckTodo(const std::vector<TodoItem>& items);
[[nodiscard]] std::wstring          SquashMessage(std::wstring_view target,
                                                  std::wstring_view squashed);
[[nodiscard]] std::wstring GroupMessage(const std::vector<TodoItem>& items, size_t head);
[[nodiscard]] std::vector<size_t> SquashHeads(const std::vector<TodoItem>& items);

using MessageStore = std::function<std::wstring(const std::wstring& message)>;

[[nodiscard]] std::wstring FormatTodo(const std::vector<TodoItem>& items,
                                      const MessageStore&          store);

[[nodiscard]] std::wstring ShellQuote(std::wstring_view text);

struct RebaseOptions {
    std::wstring upstream;
    std::wstring onto;
    bool         root       = false;
    bool         autosquash = false;
    bool         autostash  = false;
    bool         updateRefs = false;
    bool         keepBase   = false;
};

[[nodiscard]] std::vector<std::wstring> RebaseArgs(const RebaseOptions& options,
                                                   const std::wstring&  sequenceEditor);

using EditorCommand = std::function<std::wstring(const std::wstring& file)>;

[[nodiscard]] GitResult<> LoadTodoMessages(std::vector<TodoItem>& items,
                                           const std::wstring&    cwd);

[[nodiscard]] GitResult<std::vector<TodoItem>> ProbeTodo(const RebaseOptions& options,
                                                         const EditorCommand& capture,
                                                         const std::wstring&  cwd);

[[nodiscard]] GitResult<> StartRebase(const RebaseOptions&         options,
                                      const std::vector<TodoItem>& items,
                                      const EditorCommand&         write,
                                      const std::wstring&          cwd);

[[nodiscard]] std::wstring SelfEditor(const wchar_t*      subcommand,
                                      const std::wstring& file);
[[nodiscard]] std::wstring CaptureTodoEditor(const std::wstring& file);
[[nodiscard]] std::wstring WriteTodoEditor(const std::wstring& file);

[[nodiscard]] std::wstring TempMessageStore(const std::wstring& message);

enum class RewriteKind { Reword, Squash, Drop, Fixup };

struct RewritePlan {
    RewriteKind           kind = RewriteKind::Reword;
    RebaseOptions         options;
    std::vector<TodoItem> items;
    size_t                target = 0;
    std::wstring          message;
};

[[nodiscard]] const wchar_t*         RewriteName(RewriteKind kind);
[[nodiscard]] GitResult<RewritePlan> PlanRewrite(RewriteKind          kind,
                                                 const std::wstring&  sha,
                                                 const EditorCommand& capture,
                                                 const std::wstring&  cwd);
[[nodiscard]] GitResult<> ApplyRewrite(RewritePlan plan, const std::wstring& message,
                                       const EditorCommand& write,
                                       const std::wstring&  cwd);

struct UndoRecord {
    std::wstring branch;
    std::wstring before;
    std::wstring action;
};

[[nodiscard]] std::optional<UndoRecord> LoadUndo(const std::wstring& gitDir);
void SaveUndo(const std::wstring& gitDir, const UndoRecord& record);
void ClearUndo(const std::wstring& gitDir);
[[nodiscard]] GitResult<UndoRecord> RecordHead(const std::wstring& action,
                                               const std::wstring& cwd);
[[nodiscard]] GitResult<> UndoRewrite(const UndoRecord& record, const std::wstring& cwd);

}
