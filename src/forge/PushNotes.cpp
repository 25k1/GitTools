#include "forge/PushNotes.hpp"

#include "forge/Forge.hpp"
#include "git/Config.hpp"
#include "git/Git.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cwctype>

namespace git_tools {

namespace {

constexpr size_t kMaxCommits = 200;
constexpr size_t kMaxIssues  = 20;

bool WordChar(wchar_t c) {
    return std::iswalnum(c) || c == L'_';
}

}

std::vector<std::int64_t> IssueNumbersIn(std::wstring_view text) {
    std::vector<std::int64_t> numbers;
    for (size_t at = text.find(L'#'); at != text.npos; at = text.find(L'#', at + 1)) {
        if (at > 0 && (WordChar(text[at - 1]) || text[at - 1] == L'/' ||
                       text[at - 1] == L'&' || text[at - 1] == L'#')) {
            continue;
        }
        size_t end = at + 1;
        while (end < text.size() && std::iswdigit(text[end])) ++end;
        if (end == at + 1 || end - at - 1 > 12 ||
            (end < text.size() && WordChar(text[end])))
            continue;
        std::int64_t number = 0;
        for (size_t i = at + 1; i < end; ++i) number = number * 10 + (text[i] - L'0');
        if (number > 0 && std::ranges::find(numbers, number) == numbers.end()) {
            numbers.push_back(number);
        }
    }
    return numbers;
}

std::vector<PushedCommit> ParsePushedCommits(std::wstring_view log) {
    std::vector<PushedCommit> commits;
    for (std::wstring_view record : Split(log, L'\x1e')) {
        while (!record.empty() && std::iswspace(record.front())) record.remove_prefix(1);
        const size_t first  = record.find(L'\x1f');
        const size_t second = first == record.npos ? record.npos
                                                   : record.find(L'\x1f', first + 1);
        if (second == record.npos) continue;
        PushedCommit commit;
        commit.sha     = std::wstring(record.substr(0, first));
        commit.subject = std::wstring(record.substr(first + 1, second - first - 1));
        commit.issues  = IssueNumbersIn(record.substr(second + 1));
        if (!commit.issues.empty()) commits.push_back(std::move(commit));
    }
    std::ranges::reverse(commits);
    return commits;
}

std::wstring PushNoteText(const PushNotes& notes, std::int64_t issue,
                          const std::wstring& lead) {
    std::wstring text = Trim(lead);
    if (!text.empty()) text += L"\n\n";
    for (const PushedCommit& commit : notes.commits) {
        if (std::ranges::find(commit.issues, issue) == commit.issues.end()) continue;
        text += L"* " + commit.sha.substr(0, 10) + L" " + commit.subject;
        if (!notes.commitBase.empty()) text += L" - " + notes.commitBase + commit.sha;
        text += L"\n";
    }
    while (text.ends_with(L'\n')) text.pop_back();
    return text;
}

std::optional<PushNotes> PlanPushNotes(const std::wstring& branch, bool hasUpstream,
                                       const std::wstring& remote,
                                       const std::wstring& cwd) {
    if (!ConfigGetBool(kPushNoteKey, true)) return std::nullopt;
    const std::wstring               source = IssueSource(cwd);
    const std::optional<RedmineLink> link   = LoadRedmineLink(cwd);
    if (!link || !(source == L"redmine" || source.empty())) return std::nullopt;
    std::vector<std::wstring> args = {L"log", L"--format=%H%x1f%s%x1f%B%x1e",
                                      L"--max-count=" + std::to_wstring(kMaxCommits)};
    if (hasUpstream) {
        args.push_back(L"@{upstream}..HEAD");
    } else {
        args.insert(args.end(), {L"HEAD", L"--not", L"--remotes=" + remote});
    }
    PushNotes notes;
    notes.commits = ParsePushedCommits(GitOutput(args, cwd));
    if (notes.commits.empty()) return std::nullopt;
    notes.branch  = branch;
    notes.tracker = std::make_shared<const RedmineTracker>(
        RedmineClient::For(link->url, cwd), link->project);
    const std::wstring pushRemote = hasUpstream
                                        ? GitOutput({L"config", L"--get",
                                                     L"branch." + branch + L".remote"},
                                                    cwd)
                                        : remote;
    if (GitResult<RemoteRepo> repo = RemoteRepoOf(pushRemote, cwd)) {
        notes.commitBase = repo->WebUrl() + L"/commit/";
    }
    return notes;
}

void LoadPushNoteDetails(PushNotes& notes, ProcessCanceller* cancel) {
    std::vector<std::int64_t> numbers;
    for (const PushedCommit& commit : notes.commits) {
        for (std::int64_t number : commit.issues) {
            if (std::ranges::find(numbers, number) == numbers.end())
                numbers.push_back(number);
        }
    }
    if (numbers.size() > kMaxIssues) numbers.resize(kMaxIssues);
    for (std::int64_t number : numbers) {
        if (GitResult<Issue> issue = notes.tracker->LoadIssue(number, cancel)) {
            notes.issues.push_back(std::move(*issue));
        }
    }
    if (notes.issues.empty()) return;
    if (GitResult<std::vector<FieldChoice>> statuses = notes.tracker->Statuses(cancel)) {
        notes.statuses = std::move(*statuses);
    }
}

GitResult<> SendPushNotes(const PushNotes& notes, const PushNoteUpdate& update,
                          ProcessCanceller* cancel) {
    std::wstring failed;
    for (std::int64_t number : update.issues) {
        GitResult<> sent = notes.tracker->Note(
            number, PushNoteText(notes, number, update.lead), update.status, cancel);
        if (!sent) {
            failed += L"#" + std::to_wstring(number) + L": " + sent.error().message +
                      L"\n";
        }
    }
    if (!failed.empty()) {
        failed.pop_back();
        return std::unexpected(GitError{failed});
    }
    return {};
}

}
