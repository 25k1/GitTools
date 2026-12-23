#include "cli/Log.hpp"

#include "cli/Detached.hpp"
#include "git/Git.hpp"
#include "ui/App.hpp"
#include "ui/LogWindow.hpp"

namespace git_tools {

int OpenLogWindow(const wchar_t* title, std::wstring query,
                  std::vector<std::wstring> logArgs, LogErrors errors) {
    return RunGui([&] {
        const std::optional<RepoContext> repo = OpenRepoOrReport(title);
        if (!repo) return 1;

        LogStart start = StartLog(*repo, logArgs);
        if (!start.log) {
            if (errors == LogErrors::Ignore) return 0;
            ReportError(nullptr, title, start.log.error());
            return 1;
        }
        if (start.log->count == 0) return 0;
        return ShowLogWindow(*repo, std::move(query), std::move(logArgs),
                             std::move(*start.log), std::move(start.top));
    });
}

int RunLog(int argc, wchar_t** argv) {
    return RunDetached(L"log", argc, argv, [](std::vector<std::wstring> args) {
        std::wstring query = L"log";
        if (!args.empty()) query += L" " + Join(args, L" ");
        return OpenLogWindow(L"gittools log", std::move(query), std::move(args),
                             LogErrors::Report);
    });
}

int RunLogRange(int argc, wchar_t** argv) {
    constexpr wchar_t kTitle[] = L"gittools log-range";
    if (argc < 4) return RunGuiError(kTitle, L"usage: gittools log-range OLD NEW");
    if (argv[2][0] == L'-' || argv[3][0] == L'-') {
        return RunGuiError(kTitle, L"OLD and NEW must be revisions, not options.");
    }
    return OpenLogWindow(kTitle, std::wstring(argv[2]) + L".." + argv[3],
                         RangeLogArgs(argv[2], argv[3]), LogErrors::Report);
}

}
