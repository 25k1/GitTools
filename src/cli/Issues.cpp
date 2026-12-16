#include "cli/Issues.hpp"

#include "cli/Detached.hpp"
#include "git/Git.hpp"
#include "ui/App.hpp"
#include "ui/IssueWindow.hpp"
#include "util/Text.hpp"

namespace git_tools {

namespace {

int RunIssuesInChild(const std::vector<std::wstring>& args) {
    constexpr wchar_t                kTitle[] = L"gittools issues";
    const std::optional<RepoContext> repo     = OpenRepoOrReport(kTitle);
    if (!repo) return 1;
    IssueWindowParams params;
    params.repo = *repo;
    if (args.size() == 1 && args.front() == L"new") {
        params.create = true;
    } else if (args.size() == 1) {
        std::wstring_view number = args.front();
        if (number.starts_with(L'#')) number.remove_prefix(1);
        const std::optional<std::uint64_t> parsed = ParseUnsigned(number);
        if (!parsed || *parsed == 0) {
            ShowError(nullptr, kTitle, L"Usage: git is [NUMBER | new]");
            return 1;
        }
        params.focus = static_cast<std::int64_t>(*parsed);
    } else if (!args.empty()) {
        ShowError(nullptr, kTitle, L"Usage: git is [NUMBER | new]");
        return 1;
    }
    return ShowIssueWindow(params);
}

}

int RunIssues(int argc, wchar_t** argv) {
    return RunDetached(L"issues", argc, argv, [](const std::vector<std::wstring>& args) {
        return RunGui([args] { return RunIssuesInChild(args); });
    });
}

}
