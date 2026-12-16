#include "ui/ForgeRefs.hpp"

#include "forge/Issues.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/IssueWindow.hpp"
#include "ui/PullRequestWindow.hpp"

#include <wx/textctrl.h>
#include <wx/utils.h>

#include <optional>
#include <utility>

namespace git_tools {

namespace {

struct Resolved {
    std::wstring url;
    std::int64_t number = 0;
    bool         isPull = false;
};

std::optional<IssueRef> RefUnderCaret(const wxTextCtrl* text) {
    long column = 0;
    long line   = 0;
    if (!text->PositionToXY(text->GetInsertionPoint(), &column, &line)) {
        return std::nullopt;
    }
    const std::wstring content = text->GetLineText(line).ToStdWstring();
    return IssueRefAt(content, static_cast<size_t>(std::max(column, 0L)));
}

}

RefOpener::RefOpener(wxWindow* owner, RepoContext repo)
    : owner_(owner), repo_(std::move(repo)), task_(owner) {}

MenuEntries RefOpener::Entries(wxTextCtrl* text) {
    return ScopedTo(text,
                    {
                        {L"Open &reference\tEnter",                  [this, text] { Open(text, false); }},
                        {L"Open reference in bro&wser\tShift+Enter",
                         [this,                                             text] { Open(text, true); } },
    });
}

void RefOpener::Open(wxTextCtrl* text, bool browser) {
    const std::optional<IssueRef> ref = RefUnderCaret(text);
    if (!ref) {
        wxBell();
        Announce(text, L"No issue, pull request or link here.");
        return;
    }
    if (ref->number == 0) {
        if (!wxLaunchDefaultBrowser(ref->url)) wxBell();
        return;
    }
    task_.Run(
        [ref = *ref, browser,
         cwd = repo_.cwd](ProcessCanceller& cancel) -> GitResult<Resolved> {
        GitResult<ForgeTarget> target = FindForge(cwd, &cancel);
        if (!target) return std::unexpected(target.error());
        Resolved out;
        out.url = IssueRefUrl(ref, target->repo);
        if (browser || !IsLocalIssueRef(ref, target->repo)) return out;
        const ForgeClient client = ForgeClient::For(*target, cwd);
        GitResult<Issue>  issue  = LoadIssue(client, ref.number, &cancel);
        if (!issue) return std::unexpected(issue.error());
        out.number = issue->number;
        out.isPull = issue->isPull;
        if (!issue->url.empty()) out.url = issue->url;
        return out;
    },
        [this](GitResult<Resolved> resolved) {
        if (!resolved) {
            ReportError(owner_, L"Open reference", resolved.error());
            return;
        }
        if (resolved->number == 0) {
            if (!wxLaunchDefaultBrowser(resolved->url)) wxBell();
        } else if (resolved->isPull) {
            PullWindowParams params;
            params.repo  = repo_;
            params.focus = resolved->number;
            ShowPullRequestWindow(params);
        } else {
            ShowIssueWindow({repo_, resolved->number, false});
        }
    });
}

}
