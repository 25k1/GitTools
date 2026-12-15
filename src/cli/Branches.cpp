#include "cli/Branches.hpp"

#include "cli/Detached.hpp"
#include "git/Git.hpp"
#include "ui/App.hpp"
#include "ui/BranchWindow.hpp"

namespace git_tools {

namespace {

constexpr wchar_t kTitle[] = L"gittools branch";

int RunBranchInChild() {
    const std::optional<RepoContext> repo = OpenRepoOrReport(kTitle);
    if (!repo) return 1;

    GitResult<RefList> refs = LoadRefList(repo->cwd);
    if (!refs) {
        ReportError(nullptr, kTitle, refs.error());
        return 1;
    }
    if (refs->refs.empty()) {
        ShowError(nullptr, kTitle, L"No branches.");
        return 0;
    }
    return ShowBranchWindow(
        {L"gittools - branches - " + repo->root, *repo, std::move(*refs)});
}

}

int RunBranch(int argc, wchar_t** argv) {
    return RunDetached(L"branch", argc, argv, [](const std::vector<std::wstring>&) {
        return RunGui(RunBranchInChild);
    });
}

}
