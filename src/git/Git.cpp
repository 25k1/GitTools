#include "git/Git.hpp"

#include "git/Config.hpp"
#include "git/Transcript.hpp"
#include "util/System.hpp"
#include "util/TextSearch.hpp"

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

ProcessResult RunGitUnlogged(const std::vector<std::wstring>& args,
                             const std::wstring& cwd, const std::string* input,
                             const ProcessEnv* env) {
    ProcessResult r;
    if (const std::wstring& git = GitExecutable(); !git.empty()) {
        return RunProcess(git, args, cwd, StdioMode::Capture, nullptr, {}, input, env);
    }
    r.errorMessage = std::wstring(kGitExecutable) + L" was not found on PATH";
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
    repo.gitDir   = paths.gitDir;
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

constexpr std::wstring_view kUnsupportedFlags[] = {
    L"--oneline",
    L"--pretty",
    L"--graph",
    L"-p",
    L"-u",
    L"--patch",
    L"--numstat",
    L"--shortstat",
    L"--name-only",
    L"--name-status",
    L"--raw",
    L"--summary",
    L"--cc",
    L"--patch-with-stat",
    L"--patch-with-raw",
    L"--show-signature",
    L"--compact-summary",
};
constexpr std::wstring_view kUnsupportedPrefix[] = {
    L"--pretty=", L"--format=", L"--stat", L"--dirstat", L"--unified=",
};

bool IsContextLinesArg(std::wstring_view arg) {
    return arg.size() > 2 && arg.starts_with(L"-U") && ParseUnsigned(arg.substr(2));
}
constexpr std::wstring_view kDisplayFlags[] = {
    L"--relative-date", L"--mailmap",        L"--no-mailmap",
    L"--use-mailmap",   L"--no-use-mailmap",
};
constexpr std::wstring_view kDisplayPrefix[] = {L"--date=", L"--encoding="};

constexpr std::array<std::wstring_view, 9> kRefFields = {
    L"%(HEAD)",           L"%(refname)",          L"%(refname:short)",
    L"%(upstream:short)", L"%(upstream:track)",   L"%(upstream:trackshort)",
    L"%(subject)",        L"%(creatordate:unix)", L"%(objectname)",
};

std::vector<std::wstring> Numbers(std::wstring_view text) {
    std::vector<std::wstring> numbers;
    for (size_t i = text.find_first_of(L"0123456789"); i != std::wstring_view::npos;) {
        const size_t end = text.find_first_not_of(L"0123456789", i);
        numbers.emplace_back(text.substr(i, end - i));
        i = text.find_first_of(L"0123456789", end);
    }
    return numbers;
}

RefKind KindOf(std::wstring_view ref) {
    if (ref.starts_with(L"refs/remotes/")) return RefKind::Remote;
    if (ref.starts_with(L"refs/tags/")) return RefKind::Tag;
    return RefKind::Local;
}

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

std::vector<std::wstring> StripUnsupportedLogArgs(const std::vector<std::wstring>& args) {
    std::vector<std::wstring> out;
    bool                      pathspecs = false;
    for (const std::wstring& a : args) {
        pathspecs = pathspecs || a == L"--";
        if (pathspecs ||
            !(IsOneOf(a, kUnsupportedFlags) || StartsWithAny(a, kUnsupportedPrefix) ||
              IsContextLinesArg(a))) {
            out.push_back(a);
        }
    }
    return out;
}

RecordStream::RecordStream(Sink sink) : sink_(std::move(sink)) {}

void RecordStream::Start(std::vector<std::wstring> args, std::wstring cwd) {
    worker_.Start(
        [this, args = std::move(args), cwd = std::move(cwd)] { Run(args, cwd); });
}

void RecordStream::Post() {
    if (!notify_ || posted_ || (sink_.count() <= acked_ && !finished_)) return;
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

bool RecordStream::Finished() {
    return Locked([this] { return finished_; });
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
        Concat({L"log", L"-z", LogFormat(), kLogDate}, StripUnsupportedLogArgs(logArgs)),
        cwd);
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

Commit CommitLoader::Fetch(size_t i, ProcessCanceller& cancel) {
    Commit c = stream_.Locked([&] { return store_.At(i); });
    if (!c.loading) return c;
    Restore(i, cancel);
    return stream_.Locked([&] { return store_.At(i); });
}

size_t CommitLoader::Loaded() {
    return stream_.Locked([&] { return store_.size(); });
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
        Restore(page * CommitStore::kPageRows, restorer_.canceller);
        std::lock_guard lock(restorer_.mutex);
        if (restorer_.stopping) return;
        std::erase(restorePages_, page);
        if (restored_) restored_();
    }
}

void CommitLoader::Restore(size_t i, ProcessCanceller& cancel) {
    std::string revisions;
    const bool  needed = stream_.Locked([&] {
        if (!store_.NeedsRestore(i)) return false;
        revisions = store_.Revisions(i);
        return true;
    });
    if (!needed) return;

    const ProcessResult r = RunGit(restoreArgs_, cwd_, StdioMode::Capture, &cancel, {},
                                   &revisions);
    if (cancel.Cancelled()) return;
    const std::string_view output = r.ok() ? std::string_view(r.stdoutText)
                                           : std::string_view();
    stream_.Locked([&] {
        if (store_.NeedsRestore(i)) store_.Restore(i, output);
    });
}

bool CommitMatches(const Commit& c, std::wstring_view text, bool matchCase) {
    constexpr size_t npos = std::wstring_view::npos;
    return FindText(c.subject, text, 0, true, matchCase) != npos ||
           FindText(c.author, text, 0, true, matchCase) != npos ||
           (!text.empty() && text.size() <= c.fullSha.size() &&
            FindText(std::wstring_view(c.fullSha).substr(0, text.size()), text, 0, true,
                     false) == 0);
}

namespace {

bool LoadThrough(CommitLoader& loader, size_t row, ProcessCanceller& cancel) {
    if (loader.Loaded() > row) return true;
    loader.Request(row + kCommitPage);
    while (!loader.WaitFor(row + 1, kCancelPoll)) {
        if (cancel.Cancelled()) return false;
    }
    return loader.Loaded() > row;
}

}

GitResult<std::wstring> ResolveCommit(const std::wstring& revision,
                                      const std::wstring& cwd, ProcessCanceller* cancel) {
    const std::wstring unknown = L"Unknown revision: " + revision;
    if (revision.empty() || revision.starts_with(L'-')) {
        return std::unexpected(GitError{unknown});
    }
    const ProcessResult r = RunGit(
        {L"rev-parse", L"--verify", L"-q", revision + L"^{commit}"}, cwd,
        StdioMode::Capture, cancel);
    if (!r.ok())
        return std::unexpected(
            GitError{r.started ? unknown : GitFailure(L"git rev-parse", r)});
    return Utf8ToWide(TrimRight(r.stdoutText));
}

std::optional<size_t> SearchCommits(CommitLoader& loader, const CommitSearch& search,
                                    ProcessCanceller& cancel) {
    const auto test = [&](size_t i) { return !cancel.Cancelled() && search.match(i); };
    if (search.forward) {
        for (size_t i = search.from ? *search.from + 1 : 0;
             LoadThrough(loader, i, cancel); ++i) {
            if (test(i)) return i;
        }
        if (!search.wrap || !search.from || cancel.Cancelled()) return std::nullopt;
        for (size_t i = 0; i <= *search.from && i < loader.Loaded(); ++i) {
            if (test(i)) return i;
        }
        return std::nullopt;
    }
    const size_t loaded = loader.Loaded();
    const size_t start  = search.from ? std::min(*search.from, loaded) : loaded;
    for (size_t i = start; i-- > 0;) {
        if (test(i)) return i;
    }
    if (!search.wrap || cancel.Cancelled()) return std::nullopt;
    for (size_t i = loaded; i-- > start;) {
        if (test(i)) return i;
    }
    return std::nullopt;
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
               StripUnsupportedLogArgs(logArgs)),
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

std::vector<std::wstring> WithFilter(std::vector<std::wstring> logArgs,
                                     const LogFilter&          filter) {
    std::vector<std::wstring> extra;
    if (!filter.message.empty() || !filter.author.empty()) {
        extra.insert(extra.end(), {L"--regexp-ignore-case", L"--fixed-strings"});
    }
    if (!filter.message.empty()) extra.push_back(L"--grep=" + filter.message);
    if (!filter.author.empty()) extra.push_back(L"--author=" + filter.author);
    if (!filter.since.empty()) extra.push_back(L"--since=" + filter.since + L" 00:00:00");
    if (!filter.until.empty()) extra.push_back(L"--until=" + filter.until + L" 23:59:59");
    logArgs.insert(std::ranges::find(logArgs, L"--"), extra.begin(), extra.end());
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

std::wstring DescribeTracking(std::wstring_view upstream, std::wstring_view track,
                              std::wstring_view state) {
    if (upstream.empty()) return {};
    if (state == L"=") return L"up to date";
    if (state.empty()) return track.empty() ? std::wstring() : L"gone";
    const std::vector<std::wstring> numbers = Numbers(track);
    const auto                      at      = [&](size_t i) {
        return i < numbers.size() ? numbers[i] : std::wstring(L"?");
    };
    if (state == L">") return at(0) + L" ahead";
    if (state == L"<") return at(0) + L" behind";
    return at(0) + L" ahead, " + at(1) + L" behind";
}

void SortRefs(std::vector<RefInfo>& refs) {
    const auto rank = [](const RefInfo& r) {
        if (r.isCurrent) return 0;
        switch (r.kind) {
            case RefKind::Local:  return 1;
            case RefKind::Remote: return 2;
            case RefKind::Tag:    return 3;
        }
        return 3;
    };
    std::ranges::stable_sort(refs, [&](const RefInfo& a, const RefInfo& b) {
        const int ra = rank(a);
        const int rb = rank(b);
        if (ra != rb) return ra < rb;
        if (a.kind == RefKind::Tag && a.date != b.date) return a.date > b.date;
        return a.name < b.name;
    });
}

std::wstring RemoteOf(const RefInfo& ref) {
    if (ref.kind != RefKind::Remote) return {};
    return ref.name.substr(0, ref.name.find(L'/'));
}

std::wstring RemoteBranchOf(const RefInfo& ref) {
    const size_t slash = ref.name.find(L'/');
    if (ref.kind != RefKind::Remote || slash == std::wstring::npos) return ref.name;
    return ref.name.substr(slash + 1);
}

std::wstring DefaultPushRemote(const RefList& list) {
    const auto has = [&](const std::wstring& remote) {
        return std::ranges::find(list.remotes, remote) != list.remotes.end();
    };
    for (const RefInfo& r : list.refs) {
        if (!r.isCurrent || r.upstream.empty()) continue;
        const std::wstring remote = r.upstream.substr(0, r.upstream.find(L'/'));
        if (has(remote)) return remote;
    }
    if (has(L"origin")) return L"origin";
    return list.remotes.empty() ? std::wstring() : list.remotes.front();
}

GitResult<RefList> LoadRefList(const std::wstring& cwd) {
    RefList       list;
    ProcessResult r = RunGit(
        {L"for-each-ref", L"--format=" + JoinFormat(kRefFields, L"%1f"), L"refs/heads",
         L"refs/remotes", L"refs/tags"},
        cwd);
    if (auto checked = Checked(L"git for-each-ref", r); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    ForEachLine(Utf8ToWide(r.stdoutText), [&](std::wstring_view line) {
        const auto fields = SplitFields<kRefFields.size()>(
            line, static_cast<wchar_t>(kFieldSeparator));
        if (!fields) return;
        const auto& [head, ref, name, upstream, track, state, subject, date,
                     sha] = *fields;
        RefInfo item;
        item.kind      = KindOf(ref);
        item.isCurrent = head.starts_with(L'*');
        item.ref       = ref;
        item.name      = name;
        item.upstream  = upstream;
        item.tracking  = DescribeTracking(upstream, track, state);
        item.subject   = subject;
        item.date      = static_cast<long long>(ParseUnsigned(date).value_or(0));
        item.sha       = sha;
        if (item.kind == RefKind::Remote && ref.ends_with(L"/HEAD")) return;
        list.refs.push_back(std::move(item));
    });
    SortRefs(list.refs);

    ProcessResult remotes = RunGit({L"remote"}, cwd);
    if (auto checked = Checked(L"git remote", remotes); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    ForEachLine(Utf8ToWide(remotes.stdoutText), [&](std::wstring_view line) {
        if (!line.empty()) list.remotes.emplace_back(line);
    });
    return list;
}

GitResult<> CheckoutBranch(const std::wstring& name, const std::wstring& cwd) {
    return Checked(L"git checkout " + name, RunGit({L"checkout", name}, cwd));
}

GitResult<> TrackRemoteBranch(const RefInfo& remote, const std::wstring& cwd) {
    return Checked(
        L"git switch",
        RunGit({L"switch", L"-c", RemoteBranchOf(remote), L"--track", remote.name}, cwd));
}

GitResult<> DetachAt(const RefInfo& ref, const std::wstring& cwd) {
    return Checked(L"git switch", RunGit({L"switch", L"--detach", ref.ref}, cwd));
}

GitResult<> CreateBranch(const std::wstring& name, const std::wstring& start,
                         bool switchTo, const std::wstring& cwd) {
    if (switchTo) {
        return Checked(L"git switch", RunGit({L"switch", L"-c", name, start}, cwd));
    }
    return Checked(L"git branch", RunGit({L"branch", name, start}, cwd));
}

GitResult<> DeleteBranch(const std::wstring& name, bool force, const std::wstring& cwd) {
    return Checked(L"git branch",
                   RunGit({L"branch", force ? L"-D" : L"-d", L"--", name}, cwd));
}

GitResult<> DeleteTag(const std::wstring& name, const std::wstring& cwd) {
    return Checked(L"git tag", RunGit({L"tag", L"-d", L"--", name}, cwd));
}

GitResult<> DeleteRemoteBranch(const RefInfo& remote, const std::wstring& cwd) {
    return Checked(L"git push", RunGit({L"push", RemoteOf(remote), L"--delete",
                                        L"refs/heads/" + RemoteBranchOf(remote)},
                                       cwd));
}

GitResult<> CreateTag(const std::wstring& name, const std::wstring& target,
                      const std::wstring& message, const std::wstring& cwd) {
    std::vector<std::wstring> args = {L"tag"};
    if (!message.empty()) args.insert(args.end(), {L"-a", L"-m", message});
    args.insert(args.end(), {name, target});
    return Checked(L"git tag", RunGit(args, cwd));
}

GitResult<> PushTag(const std::wstring& remote, const std::wstring& name,
                    const std::wstring& cwd) {
    return Checked(L"git push", RunGit({L"push", remote, L"refs/tags/" + name}, cwd));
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

GitResult<std::wstring> LoadCommitDiff(const std::wstring& sha, const std::wstring& cwd,
                                       ProcessCanceller* cancel) {
    const ProcessResult r = RunGit(
        {L"show", L"--format=", L"--no-color", kDiffMerges, sha}, cwd, StdioMode::Capture,
        cancel);
    return Checked(L"git show", r).transform([&] { return Utf8ToWide(r.stdoutText); });
}

std::wstring LoadCommitMessage(const std::wstring& sha, const std::wstring& cwd) {
    return GitOutput({L"show", L"-s", L"--format=%B", sha}, cwd);
}

}
