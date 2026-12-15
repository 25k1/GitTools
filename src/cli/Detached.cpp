#include "cli/Detached.hpp"

#include "ui/App.hpp"
#include "util/System.hpp"

#include <string_view>

namespace git_tools {

bool IsDetachedInvocation(int argc, wchar_t** argv) {
    return argc >= 3 && std::wstring_view{argv[2]} == kDetachedFlag;
}

std::vector<std::wstring> ArgsFrom(int argc, wchar_t** argv, int first) {
    return first < argc ? std::vector<std::wstring>(argv + first, argv + argc)
                        : std::vector<std::wstring>();
}

std::optional<RepoContext> OpenRepoOrReport(const wchar_t* title) {
    GitResult<RepoContext> repo = OpenRepo();
    if (!repo) {
        ReportError(nullptr, title, repo.error());
        return std::nullopt;
    }
    return std::move(*repo);
}

int SpawnDetachedSelf(const std::wstring&              subcommand,
                      const std::vector<std::wstring>& args) {
    const std::wstring exe = ExecutablePath();
    if (exe.empty()) {
        WriteErr(kNoExecutablePath);
        return 1;
    }

    if (!SpawnDetachedProcess(CurrentDirectory(), exe,
                              Concat({subcommand, kDetachedFlag}, args))) {
        WriteErr(L"Failed to spawn detached gittools process (" + LastSystemError() +
                 L").");
        return 1;
    }
    return 0;
}

}
