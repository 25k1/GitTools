#include "cli/Rebase.hpp"

#include "cli/Detached.hpp"
#include "git/WorkTree.hpp"
#include "ui/App.hpp"
#include "ui/ConflictWindow.hpp"
#include "ui/RebaseWindow.hpp"
#include "util/System.hpp"

namespace git_tools {

namespace {

constexpr wchar_t kTitle[] = L"gittools rebase";

int OpenRebase(const std::vector<std::wstring>& args) {
    const std::optional<RepoContext> repo = OpenRepoOrReport(kTitle);
    if (!repo) return 1;
    if (repo->workTree.empty()) {
        ShowError(nullptr, kTitle, L"This repository has no working tree.");
        return 1;
    }
    if (LoadOperation(repo->gitDir).operation != Operation::None) {
        ShowConflictWindow(*repo);
        return 0;
    }
    const std::wstring upstream = args.empty() ? GitOutput({L"rev-parse", L"--abbrev-ref",
                                                            L"-q", L"@{upstream}"},
                                                           repo->cwd)
                                               : args.front();
    if (upstream.empty()) {
        ShowError(nullptr, kTitle,
                  L"The current branch has no upstream. Name the branch to rebase onto, "
                  L"for example: git rb main");
        return 1;
    }
    RebaseWindowParams params;
    params.repo             = *repo;
    params.options.upstream = upstream;
    params.description      = L"onto " + upstream;
    ShowRebaseWindow(params);
    return 0;
}

}

int RunRebase(int argc, wchar_t** argv) {
    return RunDetached(L"rebase", argc, argv, [](const std::vector<std::wstring>& args) {
        return RunGui([&] { return OpenRebase(args); });
    });
}

int EditRebaseTodo(const std::wstring& path) {
    return RunGui([&] {
        const GitResult<RepoContext> repo = OpenRepo();
        RebaseWindowParams           params;
        if (repo) params.repo = *repo;
        if (params.repo.cwd.empty()) params.repo.cwd = CurrentDirectory();
        params.todoFile    = path;
        params.description = L"(git rebase -i)";
        ShowRebaseWindow(params);
        return 0;
    });
}

}
