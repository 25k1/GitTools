#pragma once

#include "forge/Forge.hpp"
#include "git/Types.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace git_tools {

enum class PullState { Open, Closed, Merged };

enum class PullFilter { Open, Closed, All };

enum class MergeMethod { Merge, Squash, Rebase };

struct PullRequest {
    std::int64_t number = 0;
    std::wstring title;
    std::wstring author;
    std::wstring body;
    std::wstring url;
    PullState    state = PullState::Open;
    bool         draft = false;
    std::wstring headRef;
    std::wstring headSha;
    std::wstring headOwner;
    std::wstring headCloneUrl;
    std::wstring baseRef;
    bool         fromFork            = false;
    bool         maintainerCanModify = false;
    std::int64_t created             = 0;
    std::int64_t updated             = 0;
    std::int64_t comments            = -1;
};

struct PullEvent {
    std::wstring author;
    std::wstring action;
    std::int64_t time = 0;
    std::wstring body;
};

struct NewPullRequest {
    std::wstring              title;
    std::wstring              body;
    std::wstring              head;
    std::wstring              base;
    bool                      draft = false;
    std::vector<std::wstring> reviewers;
};

[[nodiscard]] const wchar_t* PullStateText(const PullRequest& pr);

[[nodiscard]] const wchar_t* MergeMethodName(MergeMethod method);

[[nodiscard]] PullRequest ParsePullRequest(const Json& json, ForgeKind kind);

[[nodiscard]] std::vector<PullEvent> ParseComments(const Json& json);

[[nodiscard]] std::vector<PullEvent> ParseReviews(const Json& json);

[[nodiscard]] std::vector<FileChange> ParsePullFiles(const Json& json);

[[nodiscard]] std::vector<MergeMethod> ParseMergeMethods(const Json& repo,
                                                         ForgeKind   kind);

[[nodiscard]] std::vector<PullEvent> Conversation(const PullRequest&     pr,
                                                  std::vector<PullEvent> comments,
                                                  std::vector<PullEvent> reviews);

[[nodiscard]] std::wstring FormatConversation(const std::vector<PullEvent>& events,
                                              std::vector<size_t>* starts = nullptr);

[[nodiscard]] Json NewPullRequestBody(const NewPullRequest& pr, ForgeKind kind);

[[nodiscard]] Json MergeBody(MergeMethod method, ForgeKind kind);

[[nodiscard]] GitResult<std::vector<PullRequest>> ListPullRequests(
    const ForgeClient& client, PullFilter filter, ProcessCanceller* cancel);

[[nodiscard]] GitResult<PullRequest> LoadPullRequest(const ForgeClient& client,
                                                     std::int64_t       number,
                                                     ProcessCanceller*  cancel);

[[nodiscard]] GitResult<std::vector<PullEvent>> LoadConversation(
    const ForgeClient& client, const PullRequest& pr, ProcessCanceller* cancel);

[[nodiscard]] GitResult<std::vector<FileChange>> LoadPullFiles(const ForgeClient& client,
                                                               std::int64_t       number,
                                                               ProcessCanceller*  cancel);

[[nodiscard]] GitResult<std::wstring> LoadPullDiff(const ForgeClient& client,
                                                   std::int64_t       number,
                                                   ProcessCanceller*  cancel);

[[nodiscard]] GitResult<std::vector<MergeMethod>> LoadMergeMethods(
    const ForgeClient& client, ProcessCanceller* cancel);

[[nodiscard]] GitResult<PullRequest> CreatePullRequest(const ForgeClient&    client,
                                                       const NewPullRequest& pr,
                                                       ProcessCanceller*     cancel);

[[nodiscard]] GitResult<> MergePullRequest(const ForgeClient& client, std::int64_t number,
                                           MergeMethod method, ProcessCanceller* cancel);

[[nodiscard]] GitResult<> SetPullRequestOpen(const ForgeClient& client,
                                             std::int64_t number, bool open,
                                             ProcessCanceller* cancel);

[[nodiscard]] GitResult<> AddPullComment(const ForgeClient& client, std::int64_t number,
                                         const std::wstring& body,
                                         ProcessCanceller*   cancel);

[[nodiscard]] GitResult<std::optional<PullRequest>> FindOpenPullForBranch(
    const ForgeClient& client, const std::wstring& branch, ProcessCanceller* cancel);

[[nodiscard]] bool ShouldOfferPullRequest(const std::wstring& cwd,
                                          ProcessCanceller*   cancel);

[[nodiscard]] GitResult<std::wstring> CheckoutPullRequest(const ForgeTarget&  target,
                                                          const PullRequest&  pr,
                                                          const std::wstring& cwd);

}
