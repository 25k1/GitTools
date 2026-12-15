#include "git/Git.hpp"

#include "git/Config.hpp"
#include "git/Transcript.hpp"
#include "util/System.hpp"

#include <algorithm>
#include <utility>

namespace git_tools {

namespace {

#ifdef _WIN32
constexpr wchar_t kGitExecutable[] = L"git.exe";
#else
constexpr wchar_t kGitExecutable[] = L"git";
#endif

const std::wstring& GitExecutable() {
    static const std::wstring path = FindOnPath(kGitExecutable);
    return path;
}

}

ProcessResult RunGit(const std::vector<std::wstring>& args, const std::wstring& cwd,
                     StdioMode stdio, ProcessCanceller* cancel,
                     const OutputSink& onStdout, const std::string* input) {
    NoteGitStart(args);
    ProcessResult r;
    if (const std::wstring& git = GitExecutable(); !git.empty()) {
        r = RunProcess(git, args, cwd, stdio, cancel, onStdout, input);
    } else {
        r.errorMessage = std::wstring(kGitExecutable) + L" was not found on PATH";
    }
    if (cancel && cancel->Cancelled())
        RecordGitCancelled(args);
    else
        RecordGitRun(args, r);
    return r;
}

std::wstring GitFailure(const std::wstring& what, const ProcessResult& r) {
    if (!r.started) return L"Failed to launch git:\n\n" + r.errorMessage;
    if (r.exitCode == 0) return {};
    return what + L" failed (exit " + std::to_wstring(r.exitCode) + L"):\n" +
           Utf8ToWide(TrimRight(r.stderrText));
}

GitResult<> Checked(const std::wstring& what, const ProcessResult& r) {
    if (r.ok()) return {};
    return std::unexpected(GitError{GitFailure(what, r)});
}

GitResult<RepoContext> OpenRepo() {
    RepoContext repo;
    repo.cwd = CurrentDirectory();

    const ProcessResult r = RunGit(
        {L"rev-parse", L"--absolute-git-dir", L"--show-toplevel"}, repo.cwd);
    if (!r.started) return std::unexpected(GitError{GitFailure(L"git rev-parse", r)});
    RepoPaths paths = ParseRepoPaths(r.stdoutText);
    if (paths.gitDir.empty()) {
        return std::unexpected(GitError{L"Not inside a git repository:\n\n" +
                                        Utf8ToWide(TrimRight(r.stderrText))});
    }
    repo.workTree = std::move(paths.workTree);
    repo.root     = repo.workTree.empty() ? std::move(paths.gitDir) : repo.workTree;
    return repo;
}

namespace {

constexpr wchar_t                   kDiffMerges[]  = L"--diff-merges=first-parent";
constexpr wchar_t                   kLogDate[]     = L"--date=format:%Y-%m-%d %H:%M:%S";
constexpr size_t                    kResidentPages = 8;
constexpr wchar_t                   kStatFormat[]  = L"--format=%x01%H";
constexpr char                      kStatMarker    = '\x01';
constexpr size_t                    kStatWaitRows  = 100;
constexpr size_t                    kHashKeyDigits = 16;
constexpr std::chrono::milliseconds kCancelPoll{50};

template <typename C>
std::optional<uint64_t> HashKey(std::basic_string_view<C> hex) {
    if (hex.size() < kHashKeyDigits) return std::nullopt;
    uint64_t key = 0;
    for (const C c : hex.substr(0, kHashKeyDigits)) {
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        if (digit < 0) return std::nullopt;
        key = (key << 4) | static_cast<uint64_t>(digit);
    }
    return key;
}

constexpr std::wstring_view kFormatFlags[]  = {L"--oneline", L"--pretty"};
constexpr std::wstring_view kFormatPrefix[] = {L"--pretty=", L"--format="};
constexpr std::wstring_view kDisplayFlags[] = {
    L"--relative-date", L"--mailmap",        L"--no-mailmap",
    L"--use-mailmap",   L"--no-use-mailmap",
};
constexpr std::wstring_view kDisplayPrefix[] = {L"--date=", L"--encoding="};

constexpr std::array<std::wstring_view, 5> kBranchFields = {
    L"%(HEAD)", L"%(refname)", L"%(refname:short)", L"%(upstream:short)", L"%(subject)",
};

const std::wstring& LogFormat() {
    static const std::wstring format = L"--pretty=format:" +
                                       JoinFormat(kCommitFields, L"%x1f");
    return format;
}

std::wstring CurrentBranchLabel(const std::wstring& cwd) {
    std::wstring branch = GitOutput({L"symbolic-ref", L"--short", L"-q", L"HEAD"}, cwd);
    if (!branch.empty()) return branch;

    std::wstring sha = GitOutput({L"rev-parse", L"--short", L"HEAD"}, cwd);
    return sha.empty() ? std::wstring() : L"detached at " + sha;
}

bool IsRefName(const std::wstring& name, const std::wstring& cwd) {
    ProcessResult r = RunGit(
        {L"rev-parse", L"--symbolic-full-name", L"--verify", L"-q", name}, cwd);
    return r.ok() && TrimRight(r.stdoutText).starts_with("refs/");
}

std::vector<std::wstring> StripFormatArgs(const std::vector<std::wstring>& args) {
    std::vector<std::wstring> out;
    bool                      pathspecs = false;
    for (const std::wstring& a : args) {
        pathspecs = pathspecs || a == L"--";
        if (pathspecs || !(IsOneOf(a, kFormatFlags) || StartsWithAny(a, kFormatPrefix))) {
            out.push_back(a);
        }
    }
    return out;
}

std::vector<std::wstring> DisplayArgs(const std::vector<std::wstring>& args) {
    std::vector<std::wstring> out;
    for (size_t i = 0; i < args.size() && args[i] != L"--"; ++i) {
        if (args[i] == L"--date" && i + 1 < args.size()) {
            out.push_back(args[i]);
            out.push_back(args[++i]);
        } else if (IsOneOf(args[i], kDisplayFlags) ||
                   StartsWithAny(args[i], kDisplayPrefix)) {
            out.push_back(args[i]);
        }
    }
    return out;
}

}

RecordStream::RecordStream(Sink sink) : sink_(std::move(sink)) {}

void RecordStream::Start(std::vector<std::wstring> args, std::wstring cwd) {
    worker_.Start(
        [this, args = std::move(args), cwd = std::move(cwd)] { Run(args, cwd); });
}

void RecordStream::Post() {
    if (!notify_ || posted_ || sink_.count() <= acked_) return;
    posted_ = true;
    notify_();
}

void RecordStream::Notify(std::function<void()> onRecords) {
    std::lock_guard lock(worker_.mutex);
    notify_ = std::move(onRecords);
    Post();
}

void RecordStream::Request(size_t count) {
    const bool raised = Locked([&] {
        if (count <= wanted_) return false;
        wanted_ = count;
        return true;
    });
    if (raised) worker_.wake.notify_all();
}

bool RecordStream::Reached(size_t count) const {
    return worker_.stopping || finished_ || sink_.count() >= count;
}

void RecordStream::WaitFor(size_t count) {
    Request(count);
    std::unique_lock lock(worker_.mutex);
    worker_.wake.wait(lock, [&] { return Reached(count); });
}

bool RecordStream::WaitFor(size_t count, std::chrono::milliseconds timeout) {
    Request(count);
    std::unique_lock lock(worker_.mutex);
    return worker_.wake.wait_for(lock, timeout, [&] { return Reached(count); });
}

size_t RecordStream::Acknowledge() {
    return Locked([this] {
        posted_ = false;
        acked_  = sink_.count();
        return acked_;
    });
}

void RecordStream::Run(const std::vector<std::wstring>& args, const std::wstring& cwd) {
    const ProcessResult r = RunGit(args, cwd, StdioMode::Capture, &worker_.canceller,
                                   [this](std::string_view bytes) { Consume(bytes); });
    {
        std::lock_guard lock(worker_.mutex);
        if (worker_.stopping) return;
        if (!pending_.empty()) sink_.append(pending_);
        if (sink_.finish) sink_.finish(r);
        finished_ = true;
        Post();
    }
    worker_.wake.notify_all();
    if (sink_.background) sink_.background();
    std::string().swap(pending_);
}

void RecordStream::Consume(std::string_view bytes) {
    pending_.append(bytes);
    const std::string_view buffered = pending_;
    {
        std::lock_guard lock(worker_.mutex);
        if (worker_.stopping) return;
        const size_t before = sink_.count();
        size_t       start  = 0;
        for (size_t end = buffered.find(sink_.delimiter); end != buffered.npos;
             end        = buffered.find(sink_.delimiter, start)) {
            sink_.append(buffered.substr(start, end - start));
            start = end + 1;
        }
        pending_.erase(0, start);

        if (sink_.count() != before) {
            worker_.wake.notify_all();
            Post();
        }
    }
    if (sink_.background) sink_.background();

    std::unique_lock lock(worker_.mutex);
    worker_.wake.wait(lock,
                      [this] { return worker_.stopping || sink_.count() < wanted_; });
}

CommitLoader::CommitLoader(const std::vector<std::wstring>& logArgs,
                           const std::wstring&              cwd)
    : cwd_(cwd),
      restoreArgs_(Concat(
          {L"log", L"--no-walk=unsorted", L"--stdin", L"-z", LogFormat(), kLogDate},
          DisplayArgs(logArgs))),
      stream_({.delimiter = '\0', .append = [this](std::string_view record) {
                   store_.Append(record);
               }, .count = [this] {
                   return store_.size();
               }, .finish = [this](const ProcessResult& r) {
                   error_ = GitFailure(L"git log", r);
               }, .background = [this] { SealPages(); }}) {
    store_.DeferSealing();
    stream_.Start(
        Concat({L"log", L"-z", LogFormat(), kLogDate}, StripFormatArgs(logArgs)), cwd);
    restorer_.Start([this] { RestoreLoop(); });
}

std::wstring CommitLoader::ErrorMessage() {
    return stream_.Locked([this] { return error_; });
}

Commit CommitLoader::At(size_t i) {
    Commit c = stream_.Locked([&] { return store_.At(i); });
    if (c.loading) QueueRestore(i);
    return c;
}

std::wstring CommitLoader::Sha(size_t i) {
    return stream_.Locked([&] { return store_.Sha(i); });
}

size_t CommitLoader::IndexOf(std::wstring_view sha) {
    return stream_.Locked([&] { return store_.IndexOf(sha); });
}

void CommitLoader::SetUnloadFar(bool on) {
    stream_.Locked([&] { store_.SetResidentLimit(on ? kResidentPages : 0); });
}

void CommitLoader::SealPages() {
    while (const std::optional<CommitStore::SealJob> job = stream_.Locked(
               [this] { return store_.NextSeal(); })) {
        std::optional<std::string> packed = packer_.Pack(job->text);
        stream_.Locked([&] { store_.FinishSeal(job->page, std::move(packed)); });
    }
}

void CommitLoader::WhenRestored(std::function<void()> fn) {
    std::lock_guard lock(restorer_.mutex);
    restored_ = std::move(fn);
}

void CommitLoader::QueueRestore(size_t i) {
    const size_t page = i / CommitStore::kPageRows;
    {
        std::lock_guard lock(restorer_.mutex);
        if (std::ranges::find(restorePages_, page) != restorePages_.end()) return;
        restorePages_.push_back(page);
    }
    restorer_.wake.notify_one();
}

void CommitLoader::RestoreLoop() {
    for (;;) {
        size_t page = 0;
        {
            std::unique_lock lock(restorer_.mutex);
            restorer_.wake.wait(
                lock, [this] { return restorer_.stopping || !restorePages_.empty(); });
            if (restorer_.stopping) return;
            page = restorePages_.back();
        }
        Restore(page * CommitStore::kPageRows);
        std::lock_guard lock(restorer_.mutex);
        if (restorer_.stopping) return;
        std::erase(restorePages_, page);
        if (restored_) restored_();
    }
}

void CommitLoader::Restore(size_t i) {
    std::string revisions;
    const bool  needed = stream_.Locked([&] {
        if (!store_.NeedsRestore(i)) return false;
        revisions = store_.Revisions(i);
        return true;
    });
    if (!needed) return;

    const ProcessResult r = RunGit(restoreArgs_, cwd_, StdioMode::Capture,
                                   &restorer_.canceller, {}, &revisions);
    if (restorer_.canceller.Cancelled()) return;
    const std::string_view output = r.ok() ? std::string_view(r.stdoutText)
                                           : std::string_view();
    stream_.Locked([&] {
        if (store_.NeedsRestore(i)) store_.Restore(i, output);
    });
}

GitResult<CommitList> StartCommitLog(const std::vector<std::wstring>& logArgs,
                                     const std::wstring& cwd, size_t first,
                                     ProcessCanceller* cancel) {
    CommitList list;
    list.loader = std::make_unique<CommitLoader>(logArgs, cwd);
    list.loader->SetUnloadFar(ConfigGetBool(kUnloadFarCommitsKey, false));
    if (cancel) {
        while (!list.loader->WaitFor(first, kCancelPoll)) {
            if (cancel->Cancelled()) break;
        }
        if (cancel->Cancelled()) return std::unexpected(GitError{L"Cancelled"});
    } else {
        list.loader->WaitFor(first);
    }
    list.count = list.loader->AcknowledgeCount();
    if (std::wstring error = list.loader->ErrorMessage(); !error.empty()) {
        return std::unexpected(GitError{std::move(error)});
    }
    return list;
}

CommitStatsLoader::CommitStatsLoader(const std::vector<std::wstring>& logArgs,
                                     const std::wstring&              cwd,
                                     std::chrono::milliseconds        waitLimit)
    : waitLimit_(waitLimit),
      stream_({.delimiter  = '\n',
               .append     = [this](std::string_view line) { ParseLine(line); },
               .count      = [this] { return counted_; },
               .finish     = [this](const ProcessResult&) { counted_ = stats_.size(); },
               .background = {}}) {
    stream_.Start(
        Concat({L"log", kStatFormat, L"--shortstat", kDiffMerges, L"--full-diff"},
               StripFormatArgs(logArgs)),
        cwd);
}

bool CommitStatsLoader::Has(size_t i) {
    return stream_.Locked([&] { return i < counted_; });
}

std::optional<CommitStat> CommitStatsLoader::At(size_t i, std::wstring_view sha,
                                                bool wait) {
    if (wait && waitLimit_.count() > 0 &&
        stream_.Locked([&] { return i < counted_ + kStatWaitRows; })) {
        stream_.WaitFor(i + 1, waitLimit_);
    }
    const std::optional<uint64_t> key = HashKey(sha);
    return stream_.Locked([&]() -> std::optional<CommitStat> {
        if (i >= counted_ || !key || stats_[i].key != *key) return std::nullopt;
        return stats_[i].stat;
    });
}

void CommitStatsLoader::ParseLine(std::string_view line) {
    if (line.starts_with(kStatMarker)) {
        counted_ = stats_.size();
        stats_.push_back({HashKey(line.substr(1)).value_or(0), {}});
    } else if (line.starts_with(' ') && !stats_.empty()) {
        stats_.back().stat = ParseShortStat(line);
        counted_           = stats_.size();
    }
}

std::wstring QueryBranchLabel(const std::vector<std::wstring>& logArgs,
                              const std::wstring&              cwd) {
    std::vector<std::wstring> refs;
    for (const std::wstring& a : logArgs) {
        if (a == L"--") break;
        if (!a.empty() && a[0] != L'-' && IsRefName(a, cwd)) refs.push_back(a);
    }
    return refs.size() == 1 ? refs.front() : CurrentBranchLabel(cwd);
}

std::vector<std::wstring> WithDateRange(std::vector<std::wstring> logArgs,
                                        const DateRange&          range) {
    std::vector<std::wstring> dates;
    if (!range.since.empty()) dates.push_back(L"--since=" + range.since + L" 00:00:00");
    if (!range.until.empty()) dates.push_back(L"--until=" + range.until + L" 23:59:59");
    logArgs.insert(std::ranges::find(logArgs, L"--"), dates.begin(), dates.end());
    return logArgs;
}

GitResult<std::wstring> LoadFilesDiff(const std::wstring&              sha,
                                      const std::vector<std::wstring>& paths,
                                      const std::wstring& cwd, ProcessCanceller* cancel) {
    if (paths.empty()) return std::wstring();
    const ProcessResult r = RunGit(Concat({L"--literal-pathspecs", L"show", L"--format=",
                                           L"--no-color", kDiffMerges, sha, L"--"},
                                          paths),
                                   cwd, StdioMode::Capture, cancel);
    return Checked(L"git show", r).transform([&] { return Utf8ToWide(r.stdoutText); });
}

GitResult<std::vector<Branch>> LoadBranchList(const std::wstring& cwd) {
    std::vector<Branch> branches;
    ProcessResult       r = RunGit(
        {L"for-each-ref", L"--format=" + JoinFormat(kBranchFields, L"%1f"), L"refs/heads",
               L"refs/remotes"},
        cwd);
    if (auto checked = Checked(L"git for-each-ref", r); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    ForEachLine(Utf8ToWide(r.stdoutText), [&](std::wstring_view line) {
        const auto fields = SplitFields<kBranchFields.size()>(
            line, static_cast<wchar_t>(kFieldSeparator));
        if (!fields) return;
        const auto& [head, ref, name, upstream, subject] = *fields;
        Branch b;
        b.isCurrent = head.starts_with(L'*');
        b.isRemote  = ref.starts_with(L"refs/remotes/");
        b.name      = name;
        b.upstream  = upstream;
        b.subject   = subject;
        if (b.name != L"HEAD" && !b.name.ends_with(L"/HEAD")) {
            branches.push_back(std::move(b));
        }
    });
    return branches;
}

GitResult<> CheckoutBranch(const std::wstring& name, const std::wstring& cwd) {
    return Checked(L"git checkout " + name, RunGit({L"checkout", name}, cwd));
}

GitResult<CommitDetails> LoadCommitDetails(const std::wstring& sha,
                                           const std::wstring& cwd,
                                           ProcessCanceller*   cancel) {
    const ProcessResult r = RunGit(
        {L"show", L"-z", L"--format=%B%x00", kDiffMerges, L"--raw", L"--numstat", sha},
        cwd, StdioMode::Capture, cancel);
    return Checked(L"git show", r).transform([&] {
        CommitDetails details = ParseCommitDetails(r.stdoutText);
        details.sha           = sha;
        return details;
    });
}

CommitDetailsLoader::CommitDetailsLoader(std::wstring cwd, Done done)
    : cwd_(std::move(cwd)), done_(std::move(done)) {
    worker_.Start([this] { Run(); });
}

void CommitDetailsLoader::Invalidate() {
    std::lock_guard lock(worker_.mutex);
    ++token_;
    worker_.canceller.Cancel();
}

void CommitDetailsLoader::Load(const std::wstring& sha) {
    {
        std::lock_guard lock(worker_.mutex);
        pendingTok_ = token_.load();
        pendingSha_ = sha;
    }
    worker_.wake.notify_one();
}

void CommitDetailsLoader::Stop() {
    worker_.Stop();
}

void CommitDetailsLoader::Run() {
    for (;;) {
        int          token;
        std::wstring sha;
        {
            std::unique_lock lock(worker_.mutex);
            worker_.wake.wait(lock,
                              [this] { return worker_.stopping || pendingTok_ >= 0; });
            if (worker_.stopping) return;
            token = std::exchange(pendingTok_, -1);
            if (token != token_.load()) continue;
            sha = pendingSha_;
            worker_.canceller.Reset();
        }

        auto details = std::make_shared<CommitDetails>(
            LoadCommitDetails(sha, cwd_, &worker_.canceller)
                .value_or(CommitDetails{.sha = sha, .message = {}, .changes = {}}));
        std::lock_guard lock(worker_.mutex);
        if (worker_.stopping) return;
        done_(token, std::move(details));
    }
}

std::wstring LoadCommitMessage(const std::wstring& sha, const std::wstring& cwd) {
    return GitOutput({L"show", L"-s", L"--format=%B", sha}, cwd);
}

}
