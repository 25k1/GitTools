#pragma once

#include "forge/Forge.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace git_tools {

enum class DiffSide { Old, New };

enum class ReviewEvent { Comment, Approve, RequestChanges };

struct ReviewComment {
    std::int64_t id = 0;
    std::wstring author;
    std::wstring body;
    std::int64_t created = 0;
    bool         pending = false;
};

struct ReviewThread {
    std::wstring               id;
    std::wstring               path;
    DiffSide                   side       = DiffSide::New;
    int                        line       = 0;
    int                        startLine  = 0;
    bool                       outdated   = false;
    bool                       resolved   = false;
    bool                       canResolve = false;
    std::vector<ReviewComment> comments;
};

struct DraftComment {
    std::wstring path;
    DiffSide     side = DiffSide::New;
    int          line = 0;
    std::wstring body;

    bool operator==(const DraftComment&) const = default;
};

[[nodiscard]] const wchar_t* ReviewEventName(ReviewEvent event);

[[nodiscard]] std::vector<ReviewThread> ParseGitHubThreads(const Json& connection);

[[nodiscard]] std::vector<ReviewThread> ParseGiteaComments(
    const std::vector<Json>& comments, const std::vector<bool>& pending);

[[nodiscard]] Json ReviewBody(ReviewEvent event, const std::wstring& body,
                              const std::vector<DraftComment>& drafts,
                              const std::wstring& headSha, ForgeKind kind);

[[nodiscard]] Json LineCommentBody(const DraftComment& draft,
                                   const std::wstring& headSha);

[[nodiscard]] std::wstring SuggestionBody(const std::wstring& comment,
                                          const std::wstring& replacement);

[[nodiscard]] std::optional<std::wstring> FindSuggestion(std::wstring_view body);

[[nodiscard]] GitResult<std::string> ReplaceLines(std::string_view text, int startLine,
                                                  int endLine, std::string_view expected,
                                                  std::string_view replacement);

[[nodiscard]] Json DraftsJson(const std::vector<DraftComment>& drafts);

[[nodiscard]] std::vector<DraftComment> ParseDrafts(const Json& json);

[[nodiscard]] GitResult<std::vector<ReviewThread>> LoadReviewThreads(
    const ForgeClient& client, std::int64_t number, ProcessCanceller* cancel);

[[nodiscard]] GitResult<> SubmitReview(const ForgeClient& client, std::int64_t number,
                                       const std::wstring& headSha, ReviewEvent event,
                                       const std::wstring&              body,
                                       const std::vector<DraftComment>& drafts,
                                       ProcessCanceller*                cancel);

[[nodiscard]] GitResult<> CommentOnLine(const ForgeClient& client, std::int64_t number,
                                        const std::wstring& headSha,
                                        const DraftComment& draft,
                                        ProcessCanceller*   cancel);

[[nodiscard]] GitResult<> ReplyToThread(const ForgeClient& client, std::int64_t number,
                                        const std::wstring& headSha,
                                        const ReviewThread& thread,
                                        const std::wstring& body,
                                        ProcessCanceller*   cancel);

[[nodiscard]] bool CanResolveThreads(ForgeKind kind);

[[nodiscard]] GitResult<> SetThreadResolved(const ForgeClient&  client,
                                            const ReviewThread& thread, bool resolved,
                                            ProcessCanceller* cancel);

[[nodiscard]] GitResult<> ApplySuggestion(const ReviewThread& thread,
                                          const std::wstring& headSha,
                                          const std::wstring& workTree);

}
