#pragma once

#include "git/CommitStore.hpp"
#include "git/Process.hpp"
#include "git/Types.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace git_tools {

ProcessResult RunGit(const std::vector<std::wstring>& args,
                     const std::wstring& cwd = L"",
                     StdioMode stdio = StdioMode::Capture,
                     ProcessCanceller* cancel = nullptr,
                     const OutputSink& onStdout = {},
                     const std::string* input = nullptr);

inline std::wstring TrimmedOutput(const ProcessResult& r) {
    return r.ok() ? Utf8ToWide(TrimRight(r.stdoutText)) : std::wstring();
}

inline std::wstring GitOutput(const std::vector<std::wstring>& args,
                              const std::wstring& cwd = L"") {
    return TrimmedOutput(RunGit(args, cwd));
}

std::wstring GitFailure(const std::wstring& what, const ProcessResult& r);

struct RepoContext {
    std::wstring cwd;
    std::wstring root;
    std::wstring workTree;
    std::wstring errorMessage;

    bool ok() const { return errorMessage.empty(); }
};

RepoContext OpenRepo();

inline constexpr size_t kCommitPage = 500;

class RecordStream {
public:
    struct Sink {
        char                                      delimiter = '\0';
        std::function<void(std::string_view)>     append;
        std::function<size_t()>                   count;
        std::function<void(const ProcessResult&)> finish;
    };

    explicit RecordStream(Sink sink);
    ~RecordStream();

    RecordStream(const RecordStream&)            = delete;
    RecordStream& operator=(const RecordStream&) = delete;

    void   Start(std::vector<std::wstring> args, std::wstring cwd);
    void   Notify(std::function<void()> onRecords);
    void   Request(size_t count);
    void   WaitFor(size_t count);
    void   WaitFor(size_t count, std::chrono::milliseconds timeout);
    size_t Acknowledge();

    template <typename F>
    auto Locked(F&& f) {
        std::lock_guard lock(mu_);
        return f();
    }

private:
    void Run(std::vector<std::wstring> args, std::wstring cwd);
    void Consume(std::string_view bytes);
    bool Reached(size_t count) const;
    void Post();

    Sink                    sink_;
    std::mutex              mu_;
    std::condition_variable cv_;
    ProcessCanceller        canceller_;
    std::string             pending_;
    size_t                  acked_    = 0;
    size_t                  wanted_   = kCommitPage;
    bool                    finished_ = false;
    bool                    stop_     = false;
    bool                    posted_   = false;
    std::function<void()>   notify_;
    std::thread             worker_;
};

class CommitLoader {
public:
    CommitLoader(const std::vector<std::wstring>& logArgs,
                 const std::wstring& cwd);

    void Notify(std::function<void()> onCommits) { stream_.Notify(std::move(onCommits)); }
    void Request(size_t count) { stream_.Request(count); }
    void WaitFor(size_t count) { stream_.WaitFor(count); }
    size_t AcknowledgeCount() { return stream_.Acknowledge(); }
    std::wstring ErrorMessage();

    Commit       At(size_t i);
    std::wstring Sha(size_t i);
    size_t       IndexOf(std::wstring_view sha);

    void SetUnloadFar(bool on);

private:
    void Restore(size_t i);

    CommitStore               store_;
    std::wstring              error_;
    std::wstring              cwd_;
    std::vector<std::wstring> restoreArgs_;
    RecordStream              stream_;
};

struct CommitListResult {
    std::unique_ptr<CommitLoader> loader;
    size_t                        count = 0;
    std::wstring                  errorMessage;
};

CommitListResult StartCommitLog(const std::vector<std::wstring>& logArgs,
                                const std::wstring& cwd,
                                size_t first = kCommitPage);

struct CommitStat {
    int insertions = 0;
    int deletions  = 0;
};

class CommitStatsLoader {
public:
    CommitStatsLoader(const std::vector<std::wstring>& logArgs,
                      const std::wstring& cwd);

    void Notify(std::function<void()> onStats) { stream_.Notify(std::move(onStats)); }
    void Acknowledge() { stream_.Acknowledge(); }
    void Request(size_t count) { stream_.Request(count); }

    std::optional<CommitStat> At(size_t i, bool wait);

private:
    void ParseLine(std::string_view line);

    std::vector<CommitStat> stats_;
    size_t                  counted_ = 0;
    RecordStream            stream_;
};

std::wstring QueryBranchLabel(const std::vector<std::wstring>& logArgs,
                              const std::wstring& cwd);

struct DateRange {
    std::wstring since;
    std::wstring until;

    bool empty() const { return since.empty() && until.empty(); }
    bool operator==(const DateRange&) const = default;
};

std::vector<std::wstring> WithDateRange(std::vector<std::wstring> logArgs,
                                        const DateRange& range);

inline std::vector<std::wstring> RangeLogArgs(const std::wstring& oldSha,
                                              const std::wstring& newSha) {
    return {oldSha + L".." + newSha};
}

CommitDetails LoadCommitDetails(const std::wstring& sha,
                                const std::wstring& cwd,
                                ProcessCanceller* cancel = nullptr);

class CommitDetailsLoader {
public:
    using Done = std::function<void(int token, std::shared_ptr<CommitDetails>)>;

    CommitDetailsLoader(std::wstring cwd, Done done);
    ~CommitDetailsLoader();

    CommitDetailsLoader(const CommitDetailsLoader&)            = delete;
    CommitDetailsLoader& operator=(const CommitDetailsLoader&) = delete;

    void Invalidate();
    void Load(const std::wstring& sha);
    bool IsCurrent(int token) const { return token == token_.load(); }
    void Stop();

private:
    void Run();

    std::wstring            cwd_;
    Done                    done_;
    ProcessCanceller        canceller_;
    std::mutex              mu_;
    std::condition_variable cv_;
    bool                    stop_       = false;
    int                     pendingTok_ = -1;
    std::wstring            pendingSha_;
    std::atomic<int>        token_{0};
    std::thread             worker_;
};

std::wstring LoadCommitMessage(const std::wstring& sha,
                               const std::wstring& cwd);

std::wstring LoadFilesDiff(const std::wstring& sha,
                           const std::vector<std::wstring>& paths,
                           const std::wstring& cwd);

struct BranchListResult {
    std::vector<Branch> branches;
    std::wstring        errorMessage;
};

BranchListResult LoadBranchList(const std::wstring& cwd);

ProcessResult CheckoutBranch(const std::wstring& name,
                             const std::wstring& cwd);

}
