#include "cli/Commit.hpp"

#include "cli/Detached.hpp"
#include "ui/App.hpp"
#include "ui/CommitWindow.hpp"

namespace git_tools {

int RunCommit(int argc, wchar_t** argv) {
    return RunDetached(L"commit", argc, argv, [](const std::vector<std::wstring>&) {
        return RunGui([] {
            constexpr wchar_t                kTitle[] = L"gittools commit";
            const std::optional<RepoContext> repo     = OpenRepoOrReport(kTitle);
            if (!repo) return 1;
            if (repo->workTree.empty()) {
                ShowError(nullptr, kTitle, L"This repository has no working tree.");
                return 1;
            }
            ShowCommitWindow({*repo, {}});
            return 0;
        });
    });
}

}
