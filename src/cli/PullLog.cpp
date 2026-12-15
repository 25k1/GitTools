#include "cli/PullLog.hpp"

#include "cli/Detached.hpp"
#include "cli/Log.hpp"
#include "git/Git.hpp"
#include "git/WorkTree.hpp"
#include "ui/App.hpp"
#include "util/System.hpp"

namespace git_tools {

namespace {

std::wstring HeadSha(const std::wstring& cwd) {
    return GitOutput({L"rev-parse", L"HEAD"}, cwd);
}

std::wstring IncomingTip(const std::wstring& oldSha, const std::wstring& newSha,
                         const std::wstring& cwd) {
    if (RunGit({L"merge-base", L"--is-ancestor", oldSha, newSha}, cwd).ok()) {
        return newSha;
    }
    const std::wstring fetched = GitOutput(
        {L"rev-parse", L"--verify", L"-q", L"FETCH_HEAD^{commit}"}, cwd);
    return fetched.empty() ? newSha : fetched;
}

}

int RunPullLog(int argc, wchar_t** argv) {
    if (IsDetachedInvocation(argc, argv)) {
        if (argc < 5) return RunGuiError(L"gittools pull-log", L"Missing commit range.");
        return OpenLogWindow(L"gittools pull-log", L"", RangeLogArgs(argv[3], argv[4]),
                             LogErrors::Ignore);
    }

    UseUtf8Console();
    const std::wstring cwd    = CurrentDirectory();
    const std::wstring oldSha = HeadSha(cwd);

    const ProcessResult pull = RunGit(Concat({L"pull"}, ArgsFrom(argc, argv, 2)), cwd,
                                      StdioMode::Inherit);
    if (!pull.started) return 1;
    if (pull.exitCode != 0) {
        const GitResult<RepoContext> repo = OpenRepo();
        if (repo && !repo->workTree.empty() &&
            LoadOperation(repo->gitDir).operation != Operation::None) {
            (void)SpawnDetachedSelf(L"rebase", {});
        }
        return pull.exitCode;
    }

    const std::wstring newSha = HeadSha(cwd);
    if (oldSha.empty() || newSha.empty() || oldSha == newSha) return 0;
    return SpawnDetachedSelf(L"pull-log", {oldSha, IncomingTip(oldSha, newSha, cwd)});
}

}
