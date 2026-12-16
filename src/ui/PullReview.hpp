#pragma once

#include "forge/PullRequests.hpp"
#include "forge/Reviews.hpp"
#include "git/Git.hpp"

#include "ui/BackgroundTask.hpp"
#include "ui/DiffReview.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace git_tools {

class PullReview : public DiffReview, public std::enable_shared_from_this<PullReview> {
public:
    PullReview(ForgeClient client, PullRequest pr, RepoContext repo);

    void Attach(wxWindow* window, std::function<void()> changed) override;
    void Detach() override;

    [[nodiscard]] std::vector<DiffNote> Notes() const override;
    [[nodiscard]] std::wstring          Status() const override;
    [[nodiscard]] MenuEntries           Entries(const std::optional<DiffLineRef>& line,
                                                const std::wstring&               note) override;

    [[nodiscard]] const PullRequest& Pull() const { return pr_; }
    [[nodiscard]] size_t             DraftCount() const { return drafts_.size(); }

    void Submit(wxWindow* owner, BackgroundTask& task, std::function<void()> done);

private:
    [[nodiscard]] const ReviewThread*   Thread(const std::wstring& key) const;
    [[nodiscard]] std::optional<size_t> Draft(const std::wstring& key) const;

    void Load();
    void Changed();
    void SaveDrafts();
    void Comment(const DiffLineRef& line, bool suggest);
    void Reply(const ReviewThread& thread);
    void Resolve(const ReviewThread& thread, bool resolved);
    void Apply(const ReviewThread& thread);
    void EditDraft(size_t index);
    void DeleteDraft(size_t index);
    void DiscardDrafts();
    void Finish(GitResult<> result, const wchar_t* failure, const std::wstring& success);

    ForgeClient                     client_;
    PullRequest                     pr_;
    RepoContext                     repo_;
    std::wstring                    draftsPath_;
    std::vector<ReviewThread>       threads_;
    std::vector<DraftComment>       drafts_;
    bool                            loading_ = false;
    std::optional<GitError>         error_;
    wxWindow*                       window_ = nullptr;
    std::function<void()>           changed_;
    std::unique_ptr<BackgroundTask> loader_;
    std::unique_ptr<BackgroundTask> task_;
};

}
