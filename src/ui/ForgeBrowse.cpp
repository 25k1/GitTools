#include "ui/ForgeBrowse.hpp"

#include "forge/Forge.hpp"

#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"

#include <wx/utils.h>

#include <utility>

namespace git_tools {

namespace {

constexpr wchar_t kTitle[] = L"Open in browser";

}

void OpenForgePage(wxWindow* owner, BackgroundTask& task, std::wstring cwd,
                   std::wstring remote, ForgePageUrl url) {
    task.Run(
        [cwd = std::move(cwd), remote = std::move(remote),
         url = std::move(url)](ProcessCanceller& cancel) -> GitResult<std::wstring> {
        GitResult<ForgeTarget> target = FindForge(cwd, &cancel, remote);
        if (!target) return std::unexpected(target.error());
        return url(*target, cancel);
    },
        [owner](GitResult<std::wstring> page) {
        if (!page) {
            ReportError(owner, kTitle, page.error());
        } else if (!wxLaunchDefaultBrowser(*page)) {
            ShowError(owner, kTitle, L"Failed to open " + *page + L" in the browser.");
        }
    });
}

GitResult<std::wstring> BranchCompareUrl(const ForgeTarget&  target,
                                         const std::wstring& cwd,
                                         const std::wstring& head, bool pullRequest,
                                         ProcessCanceller& cancel) {
    GitResult<std::wstring> base = DefaultBranch(target, cwd, &cancel);
    if (!base) return std::unexpected(base.error());
    if (*base == head) {
        return std::unexpected(GitError{
            head + L" is the default branch; there is nothing to compare it with."});
    }
    return pullRequest ? NewPullRequestUrl(target.kind, target.repo, *base, head)
                       : CompareUrl(target.kind, target.repo, *base, head);
}

}
