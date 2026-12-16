#pragma once

#include "forge/Forge.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

enum class CheckState {
    None,
    Pending,
    Running,
    Success,
    Failure,
    Cancelled,
    Skipped,
    Neutral
};

enum class CheckAction { RerunFailed, RerunAll, RerunJob, Cancel };

struct Check {
    std::wstring name;
    CheckState   state = CheckState::Pending;
    std::wstring summary;
    std::wstring details;
    std::wstring url;
    std::int64_t started   = 0;
    std::int64_t completed = 0;
    std::int64_t id        = 0;
    std::int64_t runId     = 0;
    bool         actions   = false;
};

struct CheckSummary {
    CheckState state   = CheckState::None;
    size_t     total   = 0;
    size_t     failed  = 0;
    size_t     running = 0;
    size_t     passed  = 0;
};

struct CiLog {
    std::wstring        text;
    std::vector<size_t> errors;
    std::vector<size_t> steps;
    bool                truncated = false;
};

[[nodiscard]] const wchar_t* CheckStateText(CheckState state);

[[nodiscard]] bool CheckFinished(CheckState state);

[[nodiscard]] std::vector<Check> ParseCheckRuns(const Json& json);

[[nodiscard]] std::vector<Check> ParseCommitStatuses(const Json& json, ForgeKind kind,
                                                     std::wstring_view webBase);

[[nodiscard]] std::vector<Check> SortChecks(std::vector<Check> checks);

[[nodiscard]] CheckSummary Summarize(const std::vector<Check>& checks);

[[nodiscard]] std::wstring SummaryText(const CheckSummary& summary);

[[nodiscard]] bool IsErrorLine(std::wstring_view line);

[[nodiscard]] CiLog CleanCiLog(std::string_view raw, size_t maxChars = 0);

[[nodiscard]] bool CanControlCheck(ForgeKind kind, const Check& check);

[[nodiscard]] GitResult<std::vector<Check>> LoadChecks(const ForgeClient&  client,
                                                       const std::wstring& sha,
                                                       ProcessCanceller*   cancel);

[[nodiscard]] GitResult<std::string> LoadCheckLog(const ForgeClient& client,
                                                  const Check&       check,
                                                  ProcessCanceller*  cancel);

[[nodiscard]] GitResult<> ControlCheck(const ForgeClient& client, const Check& check,
                                       CheckAction action, ProcessCanceller* cancel);

}
