#pragma once

#include "git/CommitStore.hpp"
#include "git/GitError.hpp"
#include "git/Parsers.hpp"
#include "git/Process.hpp"
#include "git/Types.hpp"
#include "git/Worker.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace git_tools {

ProcessResult RunGit(const std::vector<std::wstring>& args, const std::wstring& cwd = L"",
                     StdioMode         stdio  = StdioMode::Capture,
                     ProcessCanceller* cancel = nullptr, const OutputSink& onStdout = {},
                     const std::string* input = nullptr);

ProcessResult RunGitUnlogged(const std::vector<std::wstring>& args,
                             const std::wstring& cwd, const std::string* input,
                             const ProcessEnv* env);

inline std::wstring TrimmedOutput(const ProcessResult& r) {
    return r.ok() ? Utf8ToWide(TrimRight(r.stdoutText)) : std::wstring();
}

inline std::wstring GitOutput(const std::vector<std::wstring>& args,
                              const std::wstring&              cwd = L"") {
    return TrimmedOutput(RunGit(args, cwd));
}

std::wstring GitFailure(const std::wstring& what, const ProcessResult& r);

[[nodiscard]] GitResult<> Checked(const std::wstring& what, const ProcessResult& r);

struct RepoContext {
    std::wstring cwd;
    std::wstring root;
    std::wstring workTree;
    std::wstring gitDir;
};

[[nodiscard]] GitResult<RepoContext> OpenRepo();

inline constexpr size_t kCommitPage = 500;

[[nodiscard]] std::vector<std::wstring> StripUnsupportedLogArgs(
    const std::vector<std::wstring>& args);

class RecordStream {
public:
    struct Sink {
        char                                      delimiter = '\0';
        std::function<void(std::string_view)>     append;
        std::function<size_t()>                   count;
        std::function<void(const ProcessResult&)> finish;
        std::function<void()>                     background;
    };

    explicit RecordStream(Sink sink);

    RecordStream(const RecordStream&)            = delete;
    RecordStream& operator=(const RecordStream&) = delete;

    void   Start(std::vector<std::wstring> args, std::wstring cwd);
    void   Notify(std::function<void()> onRecords);
    void   Request(size_t count);
    void   WaitFor(size_t count);
    bool   WaitFor(size_t count, std::chrono::milliseconds timeout);
    size_t Acknowledge();
    bool   Finished();

    template <typename F>
    auto Locked(F&& f) {
        std::lock_guard lock(worker_.mutex);
        return f();
    }

private:
    void Run(const std::vector<std::wstring>& args, const std::wstring& cwd);
    void Consume(std::string_view bytes);
    bool Reached(size_t count) const;
    void Post();

    Sink                  sink_;
    std::string           pending_;
    size_t                acked_    = 0;
    size_t                wanted_   = kCommitPage;
    bool                  finished_ = false;
    bool                  posted_   = false;
    std::function<void()> notify_;
    Worker                worker_;
};

class CommitLoader {
public:
    CommitLoader(const std::vector<std::wstring>& logArgs, const std::wstring& cwd);

    void Notify(std::function<void()> onCommits) { stream_.Notify(std::move(onCommits)); }
    void Request(size_t count) { stream_.Request(count); }
    void WaitFor(size_t count) { stream_.WaitFor(count); }
    bool WaitFor(size_t count, std::chrono::milliseconds timeout) {
        return stream_.WaitFor(count, timeout);
    }
    size_t       AcknowledgeCount() { return stream_.Acknowledge(); }
    bool         Finished() { return stream_.Finished(); }
    std::wstring ErrorMessage();

    Commit       At(size_t i);
    Commit       Fetch(size_t i, ProcessCanceller& cancel);
    size_t       Loaded();
    std::wstring Sha(size_t i);
    size_t       IndexOf(std::wstring_view sha);

    void SetUnloadFar(bool on);
    void WhenRestored(std::function<void()> fn);

private:
    void QueueRestore(size_t i);
    void RestoreLoop();
    void Restore(size_t i, ProcessCanceller& cancel);
    void SealPages();

    CommitStore               store_;
    TextCodec                 packer_;
    std::wstring              error_;
    std::wstring              cwd_;
    std::vector<std::wstring> restoreArgs_;
    RecordStream              stream_;
    std::vector<size_t>       restorePages_;
    std::function<void()>     restored_;
    Worker                    restorer_;
};

[[nodiscard]] bool CommitMatches(const Commit& c, std::wstring_view text, bool matchCase);

struct CommitSearch {
    std::optional<size_t>       from;
    bool                        forward = true;
    bool                        wrap    = false;
    std::function<bool(size_t)> match;
};

[[nodiscard]] GitResult<std::wstring> ResolveCommit(const std::wstring& revision,
                                                    const std::wstring& cwd,
                                                    ProcessCanceller*   cancel = nullptr);

[[nodiscard]] std::optional<size_t> SearchCommits(CommitLoader&       loader,
                                                  const CommitSearch& search,
                                                  ProcessCanceller&   cancel);

struct CommitList {
    std::unique_ptr<CommitLoader> loader;
    size_t                        count = 0;
};

[[nodiscard]] GitResult<CommitList> StartCommitLog(
    const std::vector<std::wstring>& logArgs, const std::wstring& cwd,
    size_t first = kCommitPage, ProcessCanceller* cancel = nullptr);

class CommitStatsLoader {
public:
    CommitStatsLoader(const std::vector<std::wstring>& logArgs, const std::wstring& cwd,
                      std::chrono::milliseconds waitLimit);

    void Notify(std::function<void()> onStats) { stream_.Notify(std::move(onStats)); }
    void Acknowledge() { stream_.Acknowledge(); }
    void Request(size_t count) { stream_.Request(count); }

    void SetWaitLimit(std::chrono::milliseconds limit) { waitLimit_ = limit; }

    [[nodiscard]] bool                      Has(size_t i);
    [[nodiscard]] std::optional<CommitStat> At(size_t i, std::wstring_view sha,
                                               bool wait);

private:
    struct Entry {
        uint64_t   key = 0;
        CommitStat stat;
    };

    void ParseLine(std::string_view line);

    std::vector<Entry>        stats_;
    size_t                    counted_ = 0;
    std::chrono::milliseconds waitLimit_;
    RecordStream              stream_;
};

std::wstring QueryBranchLabel(const std::vector<std::wstring>& logArgs,
                              const std::wstring&              cwd);

struct LogFilter {
    std::wstring message;
    std::wstring author;
    std::wstring since;
    std::wstring until;

    bool empty() const {
        return message.empty() && author.empty() && since.empty() && until.empty();
    }
    bool operator==(const LogFilter&) const = default;
};

[[nodiscard]] std::vector<std::wstring> WithFilter(std::vector<std::wstring> logArgs,
                                                   const LogFilter&          filter);

inline std::vector<std::wstring> RangeLogArgs(const std::wstring& oldSha,
                                              const std::wstring& newSha) {
    return {oldSha + L".." + newSha};
}

[[nodiscard]] GitResult<CommitDetails> LoadCommitDetails(
    const std::wstring& sha, const std::wstring& cwd, ProcessCanceller* cancel = nullptr);

class CommitDetailsLoader {
public:
    using Done = std::function<void(int token, std::shared_ptr<CommitDetails>)>;

    CommitDetailsLoader(std::wstring cwd, Done done);

    CommitDetailsLoader(const CommitDetailsLoader&)            = delete;
    CommitDetailsLoader& operator=(const CommitDetailsLoader&) = delete;

    void Invalidate();
    void Load(const std::wstring& sha);
    bool IsCurrent(int token) const { return token == token_.load(); }
    void Stop();

private:
    void Run();

    std::wstring     cwd_;
    Done             done_;
    int              pendingTok_ = -1;
    std::wstring     pendingSha_;
    std::atomic<int> token_{0};
    Worker           worker_;
};

std::wstring LoadCommitMessage(const std::wstring& sha, const std::wstring& cwd);

[[nodiscard]] GitResult<std::wstring> LoadCommitDiff(const std::wstring& sha,
                                                     const std::wstring& cwd,
                                                     ProcessCanceller* cancel = nullptr);

[[nodiscard]] GitResult<std::wstring> LoadFilesDiff(
    const std::wstring& sha, const std::vector<std::wstring>& paths,
    const std::wstring& cwd, ProcessCanceller* cancel = nullptr);

[[nodiscard]] std::wstring DescribeTracking(std::wstring_view upstream,
                                            std::wstring_view track,
                                            std::wstring_view state);

void SortRefs(std::vector<RefInfo>& refs);

[[nodiscard]] std::wstring RemoteOf(const RefInfo& ref);
[[nodiscard]] std::wstring RemoteBranchOf(const RefInfo& ref);
[[nodiscard]] std::wstring DefaultPushRemote(const RefList& list);

[[nodiscard]] GitResult<RefList> LoadRefList(const std::wstring& cwd);

[[nodiscard]] GitResult<> CheckoutBranch(const std::wstring& name,
                                         const std::wstring& cwd);
[[nodiscard]] GitResult<> TrackRemoteBranch(const RefInfo&      remote,
                                            const std::wstring& cwd);
[[nodiscard]] GitResult<> DetachAt(const RefInfo& ref, const std::wstring& cwd);
[[nodiscard]] GitResult<> CreateBranch(const std::wstring& name,
                                       const std::wstring& start, bool switchTo,
                                       const std::wstring& cwd);
[[nodiscard]] GitResult<> DeleteBranch(const std::wstring& name, bool force,
                                       const std::wstring& cwd);
[[nodiscard]] GitResult<> DeleteTag(const std::wstring& name, const std::wstring& cwd);
[[nodiscard]] GitResult<> DeleteRemoteBranch(const RefInfo&      remote,
                                             const std::wstring& cwd);
[[nodiscard]] GitResult<> CreateTag(const std::wstring& name, const std::wstring& target,
                                    const std::wstring& message, const std::wstring& cwd);
[[nodiscard]] GitResult<> PushTag(const std::wstring& remote, const std::wstring& name,
                                  const std::wstring& cwd);

}
