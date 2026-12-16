#include "cli/PullRequests.hpp"

#include "cli/Detached.hpp"
#include "git/Git.hpp"
#include "ui/App.hpp"
#include "ui/PullRequestWindow.hpp"

namespace git_tools {

namespace {

int RunPullRequestsInChild() {
    const std::optional<RepoContext> repo = OpenRepoOrReport(L"gittools pr");
    if (!repo) return 1;
    PullWindowParams params;
    params.repo = *repo;
    return ShowPullRequestWindow(params);
}

}

int RunPullRequests(int argc, wchar_t** argv) {
    return RunDetached(L"pr", argc, argv, [](const std::vector<std::wstring>&) {
        return RunGui(RunPullRequestsInChild);
    });
}

}
