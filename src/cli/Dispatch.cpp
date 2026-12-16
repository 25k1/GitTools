#include "cli/Dispatch.hpp"

#include "Version.h"
#include "cli/Alias.hpp"
#include "cli/Branches.hpp"
#include "cli/Commit.hpp"
#include "cli/Detached.hpp"
#include "cli/DiffView.hpp"
#include "cli/Editor.hpp"
#include "cli/Log.hpp"
#include "cli/PullLog.hpp"
#if GITTOOLS_FORGE
#include "cli/Checks.hpp"
#include "cli/Issues.hpp"
#include "cli/PullRequests.hpp"
#endif
#include "cli/Rebase.hpp"
#include "git/Config.hpp"
#include "git/Git.hpp"
#include "ui/App.hpp"
#include "util/System.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

namespace git_tools {

namespace {

int RunTestGit() {
    ProcessResult r = RunGit({L"--version"});
    std::wstring  text;
    if (!r.started) {
        text = GitFailure(L"git --version", r);
    } else {
        text = L"git --version (exit " + std::to_wstring(r.exitCode) + L")\n\nstdout:\n" +
               Utf8ToWide(r.stdoutText);
        if (!r.stderrText.empty()) {
            text += L"\nstderr:\n" + Utf8ToWide(r.stderrText);
        }
    }
    RunGuiInfo(L"gittools test-git", text);
    return r.ok() ? 0 : 1;
}

int RunVersion() {
    WriteOut(std::wstring(L"gittools ") + kVersion);
    return 0;
}

int RunUsage() {
    const wchar_t* usage =
        L"gittools " GITTOOLS_VERSION_STR L" - usage:\n\n"
        L"  gittools test-git              run `git --version` (diagnostic)\n"
        L"  gittools pull-log [args]       run `git pull` and summarise\n"
        L"  gittools log [args]            open the log window for any git-log args\n"
        L"  gittools log-range OLD NEW     open the log window for OLD..NEW\n"
        L"  gittools branch                open the branch switcher\n"
        L"  gittools commit                open the commit window\n"
        L"  gittools rebase [UPSTREAM]     rebase interactively, or resolve a rebase or "
        L"merge in progress\n"
#if GITTOOLS_FORGE
        L"  gittools pr                    open the pull request window\n"
        L"  gittools checks [REVISION]     show the ci checks of a commit\n"
        L"  gittools issues [NUMBER | new] open the issue window\n"
#endif
        L"  gittools diff-view             show a diff read from standard input\n"
        L"  gittools install-alias         add `git pl` / `lg` / `br` / `ci` / `rb` / "
        L"`pr` / `is` / `ck` to "
        L"~/.gitconfig\n"
        L"  gittools uninstall-alias       remove those aliases\n"
        L"  gittools install-diff          open `git diff` in gittools (pager.diff)\n"
        L"  gittools uninstall-diff        restore the normal `git diff` pager\n"
        L"  gittools install-editor        use gittools as git's editor (core.editor)\n"
        L"  gittools uninstall-editor      restore the previous editor\n"
        L"  gittools --version, -v         print the version\n";
    return RunGuiInfo(L"gittools", usage);
}

template <int (*Run)()>
int WithoutArgs(int, wchar_t**) {
    return Run();
}

enum class Console {
    Free,
    Keep,
    KeepUntilDetached,
};

struct Command {
    std::wstring_view name;
    int (*run)(int, wchar_t**);
    Console console;
};

constexpr Command kCommands[] = {
    {L"--version",        WithoutArgs<RunVersion>,             Console::Keep             },
    {L"-v",               WithoutArgs<RunVersion>,             Console::Keep             },
    {L"--help",           WithoutArgs<RunUsage>,               Console::Free             },
    {L"-h",               WithoutArgs<RunUsage>,               Console::Free             },
    {L"test-git",         WithoutArgs<RunTestGit>,             Console::Free             },
    {L"pull-log",         RunPullLog,                          Console::KeepUntilDetached},
    {L"log",              RunLog,                              Console::KeepUntilDetached},
    {L"log-range",        RunLogRange,                         Console::Free             },
    {L"branch",           RunBranch,                           Console::KeepUntilDetached},
    {L"commit",           RunCommit,                           Console::KeepUntilDetached},
    {L"rebase",           RunRebase,                           Console::KeepUntilDetached},
#if GITTOOLS_FORGE
    {L"pr",               RunPullRequests,                     Console::KeepUntilDetached},
    {L"checks",           RunChecks,                           Console::KeepUntilDetached},
    {L"issues",           RunIssues,                           Console::KeepUntilDetached},
#endif
    {kDiffViewCommand,    RunDiffView,                         Console::KeepUntilDetached},
    {L"install-alias",    WithoutArgs<RunInstallAlias>,        Console::Keep             },
    {L"uninstall-alias",  WithoutArgs<RunUninstallAlias>,      Console::Keep             },
    {L"install-diff",     WithoutArgs<RunInstallDiffViewer>,   Console::Keep             },
    {L"uninstall-diff",   WithoutArgs<RunUninstallDiffViewer>, Console::Keep             },
    {L"editor",           RunEditor,                           Console::Keep             },
    {L"install-editor",   WithoutArgs<RunInstallEditor>,       Console::Keep             },
    {L"uninstall-editor", WithoutArgs<RunUninstallEditor>,     Console::Keep             },
    {L"todo-capture",     RunTodoCapture,                      Console::Free             },
    {L"write-todo",       RunWriteTodo,                        Console::Free             },
};

}

int Dispatch(int argc, wchar_t** argv) {
    EnterGitPrefix();

    const std::wstring_view name    = (argc >= 2) ? std::wstring_view{argv[1]}
                                                  : std::wstring_view{};
    const auto              command = std::ranges::find(kCommands, name, &Command::name);
    const bool              found   = command != std::end(kCommands);

    const Console console     = found ? command->console : Console::Free;
    const bool    keepConsole = console == Console::Keep ||
                             (console == Console::KeepUntilDetached &&
                              !IsDetachedInvocation(argc, argv));
    if (!keepConsole) ReleaseConsole();
    if (console == Console::Keep) UseUtf8Console();

    if (found) return command->run(argc, argv);
    const int usage = RunUsage();
    return name.empty() ? usage : 2;
}

}
