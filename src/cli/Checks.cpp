#include "cli/Checks.hpp"

#include "cli/Detached.hpp"
#include "git/Git.hpp"
#include "ui/App.hpp"
#include "ui/ChecksWindow.hpp"

namespace git_tools {

namespace {

int RunChecksInChild(const std::vector<std::wstring>& args) {
    const std::optional<RepoContext> repo = OpenRepoOrReport(L"gittools checks");
    if (!repo) return 1;
    if (args.size() > 1) {
        ShowError(nullptr, L"gittools checks", L"Usage: git ck [REVISION]");
        return 1;
    }
    ChecksWindowParams params;
    params.repo = *repo;
    if (!args.empty()) params.rev = args.front();
    return ShowChecksWindow(params);
}

}

int RunChecks(int argc, wchar_t** argv) {
    return RunDetached(L"checks", argc, argv, [](const std::vector<std::wstring>& args) {
        return RunGui([args] { return RunChecksInChild(args); });
    });
}

}
