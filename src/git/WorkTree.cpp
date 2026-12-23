#include "git/WorkTree.hpp"

#include "git/Parsers.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace git_tools {

namespace {

constexpr wchar_t kEmptyTree[] = L"4b825dc642cb6eb9a060e54bf8d69288fbee4904";
constexpr wchar_t kNoEditor[]  = L"core.editor=true";

std::wstring Wide(std::string_view s) {
    return Utf8ToWide(s);
}

GitResult<> RunWithPaths(std::vector<std::wstring>        args,
                         const std::vector<std::wstring>& paths,
                         const std::wstring&              cwd) {
    std::string input;
    for (const std::wstring& path : paths) {
        input += WideToUtf8(path);
        input += '\0';
    }
    const std::wstring what = L"git " + args.front();
    args.insert(args.begin(), L"--literal-pathspecs");
    args.insert(args.end(), {L"--pathspec-from-file=-", L"--pathspec-file-nul"});
    return Checked(what, RunGit(args, cwd, StdioMode::Capture, nullptr, {}, &input));
}

const wchar_t* ChangeWord(wchar_t c) {
    switch (c) {
        case L'M': return L"modified";
        case L'T': return L"type changed";
        case L'A': return L"added";
        case L'D': return L"deleted";
        case L'R': return L"renamed";
        case L'C': return L"copied";
        default:   return L"changed";
    }
}

std::string ReadGitFile(const std::wstring& gitDir, const wchar_t* name) {
    return ReadFileBytes(gitDir + L"/" + name);
}

int ParseCount(std::string_view text) {
    return static_cast<int>(
        std::min<std::uint64_t>(ParseUnsigned(TrimRight(text)).value_or(0), 1000000));
}

std::wstring LastDoneLine(std::string_view done) {
    std::wstring last;
    ForEachLine(Wide(done), [&](std::wstring_view line) {
        if (!line.empty() && !line.starts_with(L'#')) last = line;
    });
    return last;
}

const wchar_t* OperationVerb(Operation operation) {
    switch (operation) {
        case Operation::Merge:      return L"merge";
        case Operation::Rebase:     return L"rebase";
        case Operation::CherryPick: return L"cherry-pick";
        case Operation::Revert:     return L"revert";
        case Operation::None:       break;
    }
    return L"";
}

GitResult<> RunOperation(Operation operation, const wchar_t* flag,
                         const std::wstring& cwd) {
    if (operation == Operation::None)
        return std::unexpected(GitError{L"Nothing is in progress."});
    const std::wstring verb = OperationVerb(operation);
    return Checked(L"git " + verb + L" " + flag,
                   RunGit({L"-c", kNoEditor, verb, flag}, cwd));
}

}

WorkTreeStatus ParseStatus(std::string_view output) {
    WorkTreeStatus    status;
    FieldReader<char> records(output, '\0');
    while (const std::optional<std::string_view> next = records.Next()) {
        const std::string_view record = *next;
        if (record.size() < 2) continue;
        const char type = record.front();
        if (type == '#') {
            const auto header = SplitFields<3>(record, ' ');
            if (!header) continue;
            const auto& [hash, key, value] = *header;
            if (key == "branch.oid" && value != "(initial)") status.headSha = Wide(value);
            if (key == "branch.head" && value != "(detached)")
                status.branch = Wide(value);
            if (key == "branch.upstream") status.upstream = Wide(value);
            if (key == "branch.ab") {
                const auto counts = SplitFields<2>(value, ' ');
                if (counts) {
                    status.ahead  = ParseCount((*counts)[0].substr(1));
                    status.behind = ParseCount((*counts)[1].substr(1));
                }
            }
            continue;
        }
        if (type == '?') {
            StatusEntry& e = status.entries.emplace_back();
            e.path         = Wide(record.substr(2));
            e.untracked    = true;
            continue;
        }
        std::string_view xy;
        std::string_view path;
        if (type == '1') {
            const auto f = SplitFields<9>(record, ' ');
            if (!f) continue;
            xy   = (*f)[1];
            path = (*f)[8];
        } else if (type == '2') {
            const auto f = SplitFields<10>(record, ' ');
            if (!f) continue;
            xy   = (*f)[1];
            path = (*f)[9];
        } else if (type == 'u') {
            const auto f = SplitFields<11>(record, ' ');
            if (!f) continue;
            xy   = (*f)[1];
            path = (*f)[10];
        } else {
            continue;
        }
        if (xy.size() != 2) continue;
        StatusEntry& e = status.entries.emplace_back();
        e.path         = Wide(path);
        e.staged       = static_cast<wchar_t>(xy[0]);
        e.unstaged     = static_cast<wchar_t>(xy[1]);
        e.conflicted   = type == 'u';
        if (type == '2') e.oldPath = Wide(records.Next().value_or(""));
    }
    return status;
}

void ApplyNumstat(std::vector<StatusEntry>& entries, std::string_view output) {
    FieldReader<char> records(output, '\0');
    while (const std::optional<std::string_view> next = records.Next()) {
        std::string_view record = *next;
        record.remove_prefix(std::min(record.find_first_not_of('\n'), record.size()));
        const auto fields = SplitFields<3>(record, '\t');
        if (!fields) continue;
        const std::wstring path = Wide((*fields)[2]);
        const auto         it   = std::ranges::find(entries, path, &StatusEntry::path);
        if (it == entries.end()) continue;
        it->insertions = ParseLineCount((*fields)[0]);
        it->deletions  = ParseLineCount((*fields)[1]);
    }
}

std::wstring DescribeState(const StatusEntry& e) {
    if (e.untracked) return L"untracked";
    if (e.conflicted) return L"conflict";
    const bool staged   = e.staged != L'.';
    const bool unstaged = e.unstaged != L'.';
    if (staged && unstaged)
        return std::wstring(ChangeWord(e.staged)) + L", partly staged";
    if (staged) return std::wstring(ChangeWord(e.staged)) + L", staged";
    return ChangeWord(e.unstaged);
}

FileChange ToFileChange(const StatusEntry& e) {
    FileChange fc;
    fc.kindChar   = e.untracked        ? L'A'
                    : e.conflicted     ? L'U'
                    : e.staged != L'.' ? e.staged
                                       : e.unstaged;
    fc.kind       = KindFromChar(fc.kindChar);
    fc.state      = DescribeState(e);
    fc.path       = e.path;
    fc.oldPath    = e.oldPath;
    fc.insertions = e.insertions;
    fc.deletions  = e.deletions;
    return fc;
}

GitResult<WorkTreeStatus> LoadStatus(const std::wstring& cwd, ProcessCanceller* cancel) {
    const ProcessResult r = RunGit({L"--no-optional-locks", L"status", L"--porcelain=v2",
                                    L"-z", L"--branch", L"--untracked-files=all"},
                                   cwd, StdioMode::Capture, cancel);
    if (GitResult<> checked = Checked(L"git status", r); !checked) {
        return std::unexpected(checked.error());
    }
    WorkTreeStatus status = ParseStatus(r.stdoutText);
    if (status.entries.empty()) return status;

    const ProcessResult numstat = RunGit(
        {L"diff-index", L"--numstat", L"-z", L"--no-renames",
         status.headSha.empty() ? kEmptyTree : L"HEAD"},
        cwd, StdioMode::Capture, cancel);
    if (numstat.ok()) ApplyNumstat(status.entries, numstat.stdoutText);
    return status;
}

bool RevisionsIncludeHead(std::wstring_view revParseOutput) {
    const std::vector<std::wstring> lines = SplitLines(revParseOutput);
    if (lines.empty() || lines.front().empty()) return false;
    bool anyPositive = false;
    for (size_t i = 1; i < lines.size(); ++i) {
        if (lines[i].empty() || lines[i].starts_with(L'^')) continue;
        if (lines[i] == lines.front()) return true;
        anyPositive = true;
    }
    return !anyPositive;
}

bool LogShowsWorkTree(const std::vector<std::wstring>& logArgs, const std::wstring& cwd,
                      ProcessCanceller* cancel) {
    const auto dashes = std::ranges::find(logArgs, L"--");
    if (dashes != logArgs.end() && std::next(dashes) != logArgs.end()) return false;
    const std::vector<std::wstring> revisions(logArgs.begin(), dashes);
    const ProcessResult             paths = RunGit(
        Concat({L"rev-parse", L"--no-revs", L"--no-flags"}, revisions), cwd,
        StdioMode::Capture, cancel);
    if (!paths.ok() || !Trim(Utf8ToWide(paths.stdoutText)).empty()) return false;
    const ProcessResult heads = RunGit(
        Concat({L"rev-parse", L"--revs-only", L"--no-flags", L"HEAD"}, revisions), cwd,
        StdioMode::Capture, cancel);
    return heads.ok() && RevisionsIncludeHead(Utf8ToWide(heads.stdoutText));
}

OperationState LoadOperation(const std::wstring& gitDir) {
    OperationState state;
    if (!ReadGitFile(gitDir, L"rebase-merge/head-name").empty()) {
        state.operation = Operation::Rebase;
        state.step      = ParseCount(ReadGitFile(gitDir, L"rebase-merge/msgnum"));
        state.total     = ParseCount(ReadGitFile(gitDir, L"rebase-merge/end"));
        state.current   = LastDoneLine(ReadGitFile(gitDir, L"rebase-merge/done"));
        return state;
    }
    if (!ReadGitFile(gitDir, L"rebase-apply/head-name").empty()) {
        state.operation = Operation::Rebase;
        state.step      = ParseCount(ReadGitFile(gitDir, L"rebase-apply/next"));
        state.total     = ParseCount(ReadGitFile(gitDir, L"rebase-apply/last"));
        return state;
    }
    if (!ReadGitFile(gitDir, L"MERGE_HEAD").empty()) {
        state.operation = Operation::Merge;
    } else if (!ReadGitFile(gitDir, L"CHERRY_PICK_HEAD").empty()) {
        state.operation = Operation::CherryPick;
    } else if (!ReadGitFile(gitDir, L"REVERT_HEAD").empty()) {
        state.operation = Operation::Revert;
    }
    return state;
}

std::wstring DescribeOperation(const OperationState& state) {
    switch (state.operation) {
        case Operation::None:   return {};
        case Operation::Merge:  return L"Merge in progress";
        case Operation::Rebase: {
            std::wstring text = L"Rebase in progress";
            if (state.total > 0) {
                text += L", step " + std::to_wstring(state.step) + L" of " +
                        std::to_wstring(state.total);
            }
            if (!state.current.empty()) text += L": " + state.current;
            return text;
        }
        case Operation::CherryPick: return L"Cherry-pick in progress";
        case Operation::Revert:     return L"Revert in progress";
    }
    return {};
}

std::wstring OperationCommand(Operation operation) {
    return OperationVerb(operation);
}

GitResult<> ContinueOperation(Operation operation, const std::wstring& cwd) {
    return RunOperation(operation, L"--continue", cwd);
}

GitResult<> SkipOperation(Operation operation, const std::wstring& cwd) {
    if (operation == Operation::Merge) {
        return std::unexpected(GitError{L"A merge cannot skip a commit."});
    }
    return RunOperation(operation, L"--skip", cwd);
}

GitResult<> AbortOperation(Operation operation, const std::wstring& cwd) {
    return RunOperation(operation, L"--abort", cwd);
}

std::vector<std::wstring> EntryPaths(const StatusEntry& entry) {
    std::vector<std::wstring> paths = {entry.path};
    if (!entry.oldPath.empty()) paths.push_back(entry.oldPath);
    return paths;
}

GitResult<> StagePaths(const std::vector<std::wstring>& paths, const std::wstring& cwd) {
    if (paths.empty()) return {};
    return RunWithPaths({L"add", L"-A"}, paths, cwd);
}

GitResult<> UnstagePaths(const std::vector<std::wstring>& paths, bool hasHead,
                         const std::wstring& cwd) {
    if (paths.empty()) return {};
    if (hasHead) return RunWithPaths({L"restore", L"--staged"}, paths, cwd);
    return RunWithPaths({L"rm", L"--cached", L"-r", L"-q"}, paths, cwd);
}

GitResult<> RestorePaths(const std::vector<std::wstring>& paths,
                         const std::wstring&              cwd) {
    if (paths.empty()) return {};
    return RunWithPaths({L"restore", L"--source=HEAD", L"--staged", L"--worktree"}, paths,
                        cwd);
}

GitResult<> UntrackPaths(const std::vector<std::wstring>& paths,
                         const std::wstring&              cwd) {
    if (paths.empty()) return {};
    return RunWithPaths({L"rm", L"--cached", L"-r", L"-q", L"--ignore-unmatch"}, paths,
                        cwd);
}

std::wstring IgnorePattern(std::wstring_view path) {
    std::wstring pattern = L"/";
    for (wchar_t c : path) {
        if (c == L'*' || c == L'?' || c == L'[' || c == L'\\' || c == L'!' || c == L'#') {
            pattern += L'\\';
        }
        pattern += c;
    }
    if (pattern.ends_with(L' ')) pattern.insert(pattern.size() - 1, 1, L'\\');
    return pattern;
}

GitResult<> IgnorePaths(const std::vector<std::wstring>& paths,
                        const std::wstring&              workTree) {
    if (paths.empty()) return {};
    const std::wstring file = workTree + L"/.gitignore";
    std::string        text = ReadFileBytes(file);
    if (!text.empty() && !text.ends_with('\n')) text += '\n';
    for (const std::wstring& path : paths) text += WideToUtf8(IgnorePattern(path)) + "\n";
    if (!WriteFileBytes(file, text)) {
        return std::unexpected(
            GitError{L"Failed to write " + file + L" (" + LastSystemError() + L")."});
    }
    return {};
}

GitResult<std::wstring> LoadWorkTreeDiff(const std::vector<StatusEntry>& entries,
                                         bool hasHead, const std::wstring& cwd,
                                         ProcessCanceller* cancel) {
    std::vector<std::wstring> tracked;
    std::vector<std::wstring> untracked;
    for (const StatusEntry& e : entries) {
        if (e.untracked) {
            untracked.push_back(e.path);
        } else {
            const std::vector<std::wstring> paths = EntryPaths(e);
            tracked.insert(tracked.end(), paths.begin(), paths.end());
        }
    }
    std::string text;
    if (!tracked.empty()) {
        const ProcessResult r = RunGit(
            Concat({L"--literal-pathspecs", L"diff-index", L"-p", L"-M", L"--no-color",
                    hasHead ? L"HEAD" : kEmptyTree, L"--"},
                   tracked),
            cwd, StdioMode::Capture, cancel);
        if (GitResult<> checked = Checked(L"git diff", r); !checked) {
            return std::unexpected(checked.error());
        }
        text += r.stdoutText;
    }
    for (const std::wstring& path : untracked) {
        const ProcessResult r = RunGit({L"diff", L"--no-color", L"--no-ext-diff",
                                        L"--no-index", L"--", L"/dev/null", path},
                                       cwd, StdioMode::Capture, cancel);
        if (!r.started || (r.exitCode != 0 && r.exitCode != 1)) {
            return std::unexpected(GitError{GitFailure(L"git diff --no-index", r)});
        }
        text += r.stdoutText;
    }
    return Wide(text);
}

GitResult<std::wstring> LoadConflictDiff(const std::vector<std::wstring>& paths,
                                         const std::wstring&              cwd,
                                         ProcessCanceller*                cancel) {
    const ProcessResult r = RunGit(
        Concat({L"--literal-pathspecs", L"diff-files", L"-p", L"--no-color", L"--"},
               paths),
        cwd, StdioMode::Capture, cancel);
    return Checked(L"git diff", r).transform([&] { return Wide(r.stdoutText); });
}

std::vector<StashEntry> ParseStashList(std::string_view output) {
    std::vector<StashEntry> stashes;
    FieldReader<char>       records(output, '\0');
    while (const std::optional<std::string_view> next = records.Next()) {
        std::string_view record = *next;
        record.remove_prefix(std::min(record.find_first_not_of('\n'), record.size()));
        const auto fields = SplitFields<4>(record, '\x1f');
        if (!fields) continue;
        const auto& [sha, name, date, subject] = *fields;
        stashes.push_back(
            {Wide(sha), Wide(name), Wide(subject), Wide(date.substr(0, 19))});
    }
    return stashes;
}

GitResult<std::vector<StashEntry>> LoadStashes(const std::wstring& cwd,
                                               ProcessCanceller*   cancel) {
    const ProcessResult r = RunGit(
        {L"stash", L"list", L"-z", L"--format=%H%x1f%gd%x1f%ci%x1f%gs"}, cwd,
        StdioMode::Capture, cancel);
    if (GitResult<> checked = Checked(L"git stash list", r); !checked) {
        return std::unexpected(checked.error());
    }
    return ParseStashList(r.stdoutText);
}

GitResult<> PushStash(const StashRequest& request, const std::wstring& cwd) {
    std::vector<std::wstring> args = {L"stash", L"push"};
    if (request.includeUntracked) args.push_back(L"--include-untracked");
    if (request.keepIndex) args.push_back(L"--keep-index");
    if (!request.message.empty()) args.insert(args.end(), {L"-m", request.message});
    if (!request.paths.empty()) return RunWithPaths(args, request.paths, cwd);
    return Checked(L"git stash push", RunGit(args, cwd));
}

GitResult<> ApplyStash(const std::wstring& name, bool pop, const std::wstring& cwd) {
    const wchar_t* verb = pop ? L"pop" : L"apply";
    return Checked(std::wstring(L"git stash ") + verb,
                   RunGit({L"stash", verb, name}, cwd));
}

GitResult<> DropStash(const std::wstring& name, const std::wstring& cwd) {
    return Checked(L"git stash drop", RunGit({L"stash", L"drop", name}, cwd));
}

GitResult<> CommitFiles(const CommitRequest& request, const std::wstring& cwd) {
    if (request.paths.empty() && !request.amend) {
        return std::unexpected(GitError{L"No files are selected."});
    }
    const std::wstring messageFile = WriteTempFile(WideToUtf8(request.message));
    if (messageFile.empty()) {
        return std::unexpected(
            GitError{L"Failed to write a temporary file (" + LastSystemError() + L")."});
    }
    std::vector<std::wstring> args = {L"commit", L"-F", messageFile};
    if (request.amend) args.push_back(L"--amend");
    if (request.signoff) args.push_back(L"--signoff");

    GitResult<> result;
    if (request.merging) {
        result = StagePaths(request.paths, cwd);
        if (result) result = Checked(L"git commit", RunGit(args, cwd));
    } else {
        result = request.untracked.empty()
                     ? GitResult<>{}
                     : RunWithPaths({L"add", L"--intent-to-add"}, request.untracked, cwd);
        if (result) {
            args.push_back(L"--only");
            result = request.paths.empty() ? Checked(L"git commit", RunGit(args, cwd))
                                           : RunWithPaths(args, request.paths, cwd);
            if (!result && !request.untracked.empty()) {
                (void)UntrackPaths(request.untracked, cwd);
            }
        }
    }
    RemoveFile(messageFile);
    return result;
}

std::wstring LastCommitMessage(const std::wstring& cwd) {
    return GitOutput({L"log", L"-1", L"--format=%B"}, cwd);
}

GitResult<PushPlan> LoadPushPlan(const std::wstring& cwd) {
    PushPlan plan;
    plan.branch = GitOutput({L"symbolic-ref", L"--short", L"-q", L"HEAD"}, cwd);
    if (plan.branch.empty()) {
        return std::unexpected(
            GitError{L"HEAD is detached; there is no branch to push."});
    }
    plan.hasUpstream = !GitOutput({L"rev-parse", L"--abbrev-ref", L"-q",
                                   plan.branch + L"@{upstream}"},
                                  cwd)
                            .empty();
    if (plan.hasUpstream) return plan;

    ForEachLine(GitOutput({L"remote"}, cwd), [&](std::wstring_view line) {
        if (!line.empty()) plan.remotes.emplace_back(line);
    });
    plan.remote = GitOutput({L"config", L"branch." + plan.branch + L".pushRemote"}, cwd);
    if (plan.remote.empty())
        plan.remote = GitOutput({L"config", L"remote.pushDefault"}, cwd);
    if (plan.remote.empty() && plan.remotes.size() == 1)
        plan.remote = plan.remotes.front();
    if (plan.remotes.empty()) {
        return std::unexpected(GitError{L"This repository has no remote to push to."});
    }
    return plan;
}

GitResult<> Push(const PushPlan& plan, const std::wstring& remote,
                 const std::wstring& cwd) {
    if (plan.hasUpstream) return Checked(L"git push", RunGit({L"push"}, cwd));
    return Checked(L"git push", RunGit({L"push", L"-u", remote, plan.branch}, cwd));
}

}
