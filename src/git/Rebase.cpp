#include "git/Rebase.hpp"

#include "git/Config.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace git_tools {

namespace {

struct ActionWord {
    TodoAction     action;
    const wchar_t* name;
    const wchar_t* letter;
};

constexpr std::array<ActionWord, 6> kActionWords = {
    {
     {TodoAction::Pick, L"pick", L"p"},
     {TodoAction::Reword, L"reword", L"r"},
     {TodoAction::Edit, L"edit", L"e"},
     {TodoAction::Squash, L"squash", L"s"},
     {TodoAction::Fixup, L"fixup", L"f"},
     {TodoAction::Drop, L"drop", L"d"},
     }
};

constexpr wchar_t kUndoFile[] = L"/gittools-undo";

bool IsHead(TodoAction action) {
    return action == TodoAction::Pick || action == TodoAction::Reword ||
           action == TodoAction::Edit;
}

bool JoinsGroup(TodoAction action) {
    return action == TodoAction::Squash || action == TodoAction::Fixup ||
           action == TodoAction::Drop;
}

size_t GroupEnd(const std::vector<TodoItem>& items, size_t head) {
    size_t end = head + 1;
    while (end < items.size() && JoinsGroup(items[end].action)) ++end;
    return end;
}

bool NeedsAmend(const std::vector<TodoItem>& items, size_t head, size_t end) {
    const TodoItem& h = items[head];
    if (h.action == TodoAction::Reword && h.message != h.original) return true;
    for (size_t i = head + 1; i < end; ++i) {
        if (items[i].action == TodoAction::Squash) return true;
    }
    return false;
}

std::wstring CommandLine(const wchar_t* command, const TodoItem& item) {
    std::wstring line = std::wstring(command) + L" " + item.sha;
    if (!item.subject.empty()) line += L" " + item.subject;
    return line;
}

std::wstring TodoLine(const TodoItem& item) {
    switch (item.action) {
        case TodoAction::Pick:
        case TodoAction::Reword: return CommandLine(L"pick", item);
        case TodoAction::Edit:   return CommandLine(L"edit", item);
        case TodoAction::Squash:
        case TodoAction::Fixup:  return CommandLine(L"fixup", item);
        case TodoAction::Drop:   return CommandLine(L"drop", item);
        case TodoAction::Other:  return item.raw;
    }
    return item.raw;
}

std::wstring_view MessageBody(std::wstring_view message) {
    const size_t end = message.find(L'\n');
    if (end == std::wstring_view::npos) return {};
    message.remove_prefix(end + 1);
    const size_t start = message.find_first_not_of(L"\r\n");
    return start == std::wstring_view::npos ? std::wstring_view() : message.substr(start);
}

std::wstring Describe(const TodoItem& item) {
    return item.sha + (item.subject.empty() ? L"" : L" " + item.subject);
}

}

const wchar_t* ActionName(TodoAction action) {
    for (const ActionWord& word : kActionWords) {
        if (word.action == action) return word.name;
    }
    return L"";
}

std::optional<TodoAction> ActionFromLetter(wchar_t letter) {
    const wchar_t lower = letter >= L'A' && letter <= L'Z'
                              ? static_cast<wchar_t>(letter - L'A' + L'a')
                              : letter;
    for (const ActionWord& word : kActionWords) {
        if (word.letter[0] == lower) return word.action;
    }
    return std::nullopt;
}

bool TakesMessage(TodoAction action) {
    return action == TodoAction::Reword;
}

std::vector<TodoItem> ParseTodo(std::wstring_view text) {
    std::vector<TodoItem> items;
    ForEachLine(text, [&](std::wstring_view line) {
        const size_t start = line.find_first_not_of(L" \t");
        if (start == std::wstring_view::npos) return;
        line.remove_prefix(start);
        if (line.starts_with(L'#')) return;

        const size_t            space   = line.find(L' ');
        const std::wstring_view command = line.substr(0, space);
        if (command == L"noop") return;
        TodoItem item;
        item.raw    = line;
        item.action = TodoAction::Other;
        for (const ActionWord& word : kActionWords) {
            if (command == word.name || command == word.letter) item.action = word.action;
        }
        std::wstring_view rest = space == std::wstring_view::npos
                                     ? std::wstring_view()
                                     : line.substr(space + 1);
        if (item.action == TodoAction::Other || rest.starts_with(L'-') || rest.empty()) {
            item.action  = TodoAction::Other;
            item.subject = rest;
            items.push_back(std::move(item));
            return;
        }
        const size_t gap = rest.find(L' ');
        item.sha         = rest.substr(0, gap);
        if (gap != std::wstring_view::npos) {
            std::wstring_view subject = rest.substr(gap + 1);
            if (subject.starts_with(L"# ")) subject.remove_prefix(2);
            item.subject = subject;
        }
        items.push_back(std::move(item));
    });
    return items;
}

std::wstring CheckTodo(const std::vector<TodoItem>& items) {
    if (std::ranges::none_of(items, &TodoItem::IsCommit))
        return L"The list has no commits.";
    bool haveHead = false;
    for (const TodoItem& item : items) {
        if (IsHead(item.action)) haveHead = true;
        if (item.action == TodoAction::Other) haveHead = false;
        if ((item.action == TodoAction::Squash || item.action == TodoAction::Fixup) &&
            !haveHead) {
            return std::wstring(ActionName(item.action)) + L" " + Describe(item) +
                   L": there is no earlier commit to combine it with.";
        }
    }
    return {};
}

std::wstring SquashMessage(std::wstring_view target, std::wstring_view squashed) {
    const std::wstring message = TrimRight(target);
    const std::wstring body    = TrimRight(MessageBody(squashed));
    if (squashed.starts_with(L"fixup! ")) return message;
    if (squashed.starts_with(L"amend! ")) return body.empty() ? message : body;
    const std::wstring part = squashed.starts_with(L"squash! ") ? body
                                                                : TrimRight(squashed);
    if (part.empty()) return message;
    if (message.empty()) return part;
    return message + L"\n\n" + part;
}

std::wstring GroupMessage(const std::vector<TodoItem>& items, size_t head) {
    if (head >= items.size()) return {};
    const TodoItem& h = items[head];
    if (h.combined) return TrimRight(std::wstring_view(*h.combined));
    std::wstring message = TrimRight(
        std::wstring_view(h.action == TodoAction::Reword ? h.message : h.original));
    const size_t end = GroupEnd(items, head);
    for (size_t i = head + 1; i < end; ++i) {
        if (items[i].action == TodoAction::Squash)
            message = SquashMessage(message, items[i].message);
    }
    return message;
}

std::vector<size_t> SquashHeads(const std::vector<TodoItem>& items) {
    std::vector<size_t> heads;
    for (size_t i = 0; i < items.size(); ++i) {
        if (!IsHead(items[i].action)) continue;
        const size_t end = GroupEnd(items, i);
        for (size_t j = i + 1; j < end; ++j) {
            if (items[j].action == TodoAction::Squash) {
                heads.push_back(i);
                break;
            }
        }
    }
    return heads;
}

std::wstring FormatTodo(const std::vector<TodoItem>& items, const MessageStore& store) {
    std::wstring out;
    for (size_t i = 0; i < items.size();) {
        if (!IsHead(items[i].action)) {
            out += TodoLine(items[i]) + L"\n";
            ++i;
            continue;
        }
        const size_t end = GroupEnd(items, i);
        for (size_t j = i; j < end; ++j) out += TodoLine(items[j]) + L"\n";
        if (NeedsAmend(items, i, end)) {
            const std::wstring file = ShellQuote(store(GroupMessage(items, i)));
            out += L"exec git commit --amend --allow-empty -q -F " + file +
                   L" && rm -f " + file + L"\n";
        }
        i = end;
    }
    return out;
}

std::wstring ShellQuote(std::wstring_view text) {
    std::wstring out = L"'";
    for (wchar_t c : text) {
        if (c == L'\'')
            out += L"'\\''";
        else if (c == L'\\')
            out += L'/';
        else
            out += c;
    }
    return out + L"'";
}

std::vector<std::wstring> RebaseArgs(const RebaseOptions& options,
                                     const std::wstring&  sequenceEditor) {
    std::vector<std::wstring> args = {L"-c",     L"sequence.editor=" + sequenceEditor,
                                      L"-c",     L"core.editor=true",
                                      L"rebase", L"-i"};
    args.push_back(options.autosquash ? L"--autosquash" : L"--no-autosquash");
    if (options.autostash) args.push_back(L"--autostash");
    if (options.updateRefs) args.push_back(L"--update-refs");
    if (options.keepBase) args.push_back(L"--keep-base");
    if (!options.onto.empty()) args.insert(args.end(), {L"--onto", options.onto});
    if (options.root) {
        args.push_back(L"--root");
    } else {
        args.insert(args.end(), {L"--end-of-options", options.upstream});
    }
    return args;
}

GitResult<> LoadTodoMessages(std::vector<TodoItem>& items, const std::wstring& cwd) {
    std::string input;
    for (const TodoItem& item : items) {
        if (item.IsCommit()) input += WideToUtf8(item.sha) + "\n";
    }
    if (input.empty()) return {};
    const ProcessResult r = RunGit(
        {L"log", L"--no-walk=unsorted", L"--stdin", L"-z", L"--format=%H%x1f%B"}, cwd,
        StdioMode::Capture, nullptr, {}, &input);
    if (GitResult<> checked = Checked(L"git log", r); !checked) return checked;

    FieldReader<char> records(r.stdoutText, '\0');
    for (TodoItem& item : items) {
        if (!item.IsCommit()) continue;
        std::string_view record = records.Next().value_or("");
        record.remove_prefix(std::min(record.find_first_not_of('\n'), record.size()));
        const size_t       split = record.find('\x1f');
        const std::wstring sha   = Utf8ToWide(record.substr(0, split));
        if (split == std::string_view::npos || !sha.starts_with(item.sha)) {
            return std::unexpected(
                GitError{L"Could not read the message of " + item.sha});
        }
        item.fullSha  = sha;
        item.original = TrimRight(Utf8ToWide(record.substr(split + 1)));
        item.message  = item.original;
    }
    return {};
}

GitResult<std::vector<TodoItem>> ProbeTodo(const RebaseOptions& options,
                                           const EditorCommand& capture,
                                           const std::wstring&  cwd) {
    const std::wstring dest = WriteTempFile({});
    if (dest.empty()) {
        return std::unexpected(
            GitError{L"Failed to write a temporary file (" + LastSystemError() + L")."});
    }
    const ProcessResult r    = RunGit(RebaseArgs(options, capture(dest)), cwd);
    const std::string   text = ReadFileBytes(dest);
    RemoveFile(dest);
    if (text.empty()) {
        if (r.ok()) return std::vector<TodoItem>();
        return std::unexpected(GitError{GitFailure(L"git rebase", r)});
    }
    std::vector<TodoItem> items = ParseTodo(Utf8ToWide(text));
    if (GitResult<> loaded = LoadTodoMessages(items, cwd); !loaded) {
        return std::unexpected(loaded.error());
    }
    return items;
}

GitResult<> StartRebase(const RebaseOptions& options, const std::vector<TodoItem>& items,
                        const EditorCommand& write, const std::wstring& cwd) {
    if (const std::wstring problem = CheckTodo(items); !problem.empty()) {
        return std::unexpected(GitError{problem});
    }
    const std::wstring todo = WriteTempFile(
        WideToUtf8(FormatTodo(items, TempMessageStore)));
    if (todo.empty()) {
        return std::unexpected(
            GitError{L"Failed to write a temporary file (" + LastSystemError() + L")."});
    }
    const ProcessResult r = RunGit(RebaseArgs(options, write(todo)), cwd);
    RemoveFile(todo);
    return Checked(L"git rebase", r);
}

std::wstring SelfEditor(const wchar_t* subcommand, const std::wstring& file) {
    return SelfCommand(subcommand) + L" " + ShellQuote(file);
}

std::wstring CaptureTodoEditor(const std::wstring& file) {
    return SelfEditor(L"todo-capture", file);
}

std::wstring WriteTodoEditor(const std::wstring& file) {
    return SelfEditor(L"write-todo", file);
}

std::wstring TempMessageStore(const std::wstring& message) {
    return WriteTempFile(WideToUtf8(message + L"\n"));
}

namespace {

GitResult<> CommitFixup(const std::wstring& sha, const std::wstring& cwd) {
    const ProcessResult staged = RunGit({L"diff", L"--cached", L"--quiet"}, cwd);
    if (staged.ok()) {
        return std::unexpected(GitError{
            L"Nothing is staged. Stage the changes to fold into the commit first."});
    }
    return Checked(
        L"git commit",
        RunGit({L"-c", L"core.editor=true", L"commit", L"-q", L"--fixup=" + sha}, cwd));
}

}

const wchar_t* RewriteName(RewriteKind kind) {
    switch (kind) {
        case RewriteKind::Reword: return L"reword";
        case RewriteKind::Squash: return L"squash";
        case RewriteKind::Drop:   return L"drop";
        case RewriteKind::Fixup:  return L"fixup";
    }
    return L"rewrite";
}

GitResult<RewritePlan> PlanRewrite(RewriteKind kind, const std::wstring& sha,
                                   const EditorCommand& capture,
                                   const std::wstring&  cwd) {
    const auto resolve = [&](const std::wstring& revision) {
        return GitOutput({L"rev-parse", L"--verify", L"-q", revision + L"^{commit}"},
                         cwd);
    };
    const std::wstring full = resolve(sha);
    if (full.empty()) return std::unexpected(GitError{L"Unknown commit: " + sha});
    if (!RunGit({L"merge-base", L"--is-ancestor", full, L"HEAD"}, cwd).ok()) {
        return std::unexpected(GitError{L"The commit is not on the current branch."});
    }
    const std::wstring parent = resolve(full + L"^");
    if (kind == RewriteKind::Squash && parent.empty()) {
        return std::unexpected(GitError{L"The first commit has nothing to squash into."});
    }
    RewritePlan plan;
    plan.kind                 = kind;
    const std::wstring base   = kind == RewriteKind::Squash ? resolve(parent + L"^")
                                                            : parent;
    plan.options.upstream     = base;
    plan.options.root         = base.empty();
    plan.options.autostash    = true;
    plan.options.autosquash   = kind == RewriteKind::Fixup;
    const std::wstring merges = GitOutput(
        {L"rev-list", L"--count", L"--merges",
         base.empty() ? std::wstring(L"HEAD") : base + L"..HEAD"},
        cwd);
    if (merges != L"0") {
        return std::unexpected(GitError{L"The commits after this one include merges, "
                                        L"which a rewrite would flatten."});
    }
    if (kind == RewriteKind::Fixup) {
        if (GitResult<> fixup = CommitFixup(full, cwd); !fixup) {
            return std::unexpected(fixup.error());
        }
    }
    const auto failed = [&](GitError error) -> GitResult<RewritePlan> {
        if (kind == RewriteKind::Fixup)
            (void)RunGit({L"reset", L"-q", L"--soft", L"HEAD^"}, cwd);
        return std::unexpected(std::move(error));
    };
    GitResult<std::vector<TodoItem>> items = ProbeTodo(plan.options, capture, cwd);
    if (!items) return failed(items.error());
    plan.items      = std::move(*items);
    const auto item = std::ranges::find(plan.items, full, &TodoItem::fullSha);
    if (item == plan.items.end()) {
        return failed(GitError{L"The commit is not in the rebase list."});
    }
    plan.target = static_cast<size_t>(item - plan.items.begin());
    if (kind == RewriteKind::Squash) {
        if (plan.target == 0 || plan.items[plan.target - 1].fullSha != parent) {
            return std::unexpected(
                GitError{L"The parent commit is not in the rebase list."});
        }
        plan.message = SquashMessage(plan.items[plan.target - 1].original,
                                     item->original);
    } else {
        plan.message = TrimRight(std::wstring_view(item->original));
    }
    return plan;
}

GitResult<> ApplyRewrite(RewritePlan plan, const std::wstring& message,
                         const EditorCommand& write, const std::wstring& cwd) {
    TodoItem& target = plan.items[plan.target];
    switch (plan.kind) {
        case RewriteKind::Reword:
            target.action  = TodoAction::Reword;
            target.message = message;
            break;
        case RewriteKind::Squash: {
            TodoItem& parent = plan.items[plan.target - 1];
            parent.action    = TodoAction::Reword;
            parent.message   = message;
            target.action    = TodoAction::Fixup;
            break;
        }
        case RewriteKind::Drop:  target.action = TodoAction::Drop; break;
        case RewriteKind::Fixup: break;
    }
    return StartRebase(plan.options, plan.items, write, cwd);
}

std::optional<UndoRecord> LoadUndo(const std::wstring& gitDir) {
    const std::vector<std::wstring> lines = SplitLines(
        Utf8ToWide(ReadFileBytes(gitDir + kUndoFile)));
    if (lines.size() < 3 || lines[1].empty()) return std::nullopt;
    return UndoRecord{lines[0], lines[1], lines[2]};
}

void SaveUndo(const std::wstring& gitDir, const UndoRecord& record) {
    (void)WriteFileBytes(gitDir + kUndoFile,
                         WideToUtf8(record.branch + L"\n" + record.before + L"\n" +
                                    record.action + L"\n"));
}

void ClearUndo(const std::wstring& gitDir) {
    RemoveFile(gitDir + kUndoFile);
}

GitResult<UndoRecord> RecordHead(const std::wstring& action, const std::wstring& cwd) {
    UndoRecord record;
    record.action = action;
    record.branch = GitOutput({L"symbolic-ref", L"--short", L"-q", L"HEAD"}, cwd);
    record.before = GitOutput({L"rev-parse", L"--verify", L"-q", L"HEAD"}, cwd);
    if (record.before.empty())
        return std::unexpected(GitError{L"HEAD has no commit yet."});
    return record;
}

GitResult<> UndoRewrite(const UndoRecord& record, const std::wstring& cwd) {
    const std::wstring branch = GitOutput({L"symbolic-ref", L"--short", L"-q", L"HEAD"},
                                          cwd);
    if (branch != record.branch) {
        return std::unexpected(GitError{
            L"The last rewrite was made on " +
            (record.branch.empty() ? std::wstring(L"a detached HEAD") : record.branch) +
            L", but " +
            (branch.empty() ? std::wstring(L"HEAD is detached")
                            : branch + L" is checked out") +
            L"."});
    }
    return Checked(L"git reset", RunGit({L"reset", L"--keep", record.before}, cwd));
}

}
