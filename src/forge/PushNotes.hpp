#pragma once

#include "forge/Redmine.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

inline constexpr wchar_t kPushNoteKey[] = L"redmine.pushnote";

struct PushedCommit {
    std::wstring              sha;
    std::wstring              subject;
    std::vector<std::int64_t> issues;
};

struct PushNotes {
    std::shared_ptr<const RedmineTracker> tracker;
    std::wstring                          branch;
    std::wstring                          commitBase;
    std::vector<PushedCommit>             commits;
    std::vector<Issue>                    issues;
    std::vector<FieldChoice>              statuses;
};

[[nodiscard]] std::vector<std::int64_t> IssueNumbersIn(std::wstring_view text);

[[nodiscard]] std::vector<PushedCommit> ParsePushedCommits(std::wstring_view log);

[[nodiscard]] std::wstring PushNoteText(const PushNotes& notes, std::int64_t issue,
                                        const std::wstring& lead);

[[nodiscard]] std::optional<PushNotes> PlanPushNotes(const std::wstring& branch,
                                                     bool                hasUpstream,
                                                     const std::wstring& remote,
                                                     const std::wstring& cwd);

void LoadPushNoteDetails(PushNotes& notes, ProcessCanceller* cancel);

struct PushNoteUpdate {
    std::vector<std::int64_t> issues;
    std::wstring              lead;
    std::int64_t              status = 0;
};

[[nodiscard]] GitResult<> SendPushNotes(const PushNotes&      notes,
                                        const PushNoteUpdate& update,
                                        ProcessCanceller*     cancel);

}
