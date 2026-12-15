#include "ui/WorkTreeActions.hpp"

#include "ui/Shell.hpp"
#include "util/Text.hpp"

#include "ui/App.hpp"
#include "ui/FormDialog.hpp"

#include <wx/checkbox.h>
#include <wx/textctrl.h>

#include <algorithm>

namespace git_tools {

bool AskDiscard(wxWindow* owner, const std::vector<StatusEntry>& entries) {
    if (entries.empty()) return false;
    const bool   anyNew = std::ranges::any_of(entries, &StatusEntry::IsNew);
    const bool   anyOld = !std::ranges::all_of(entries, &StatusEntry::IsNew);
    std::wstring text   = entries.size() == 1
                              ? L"Discard all changes to " + entries.front().path + L"?"
                              : L"Discard all changes to " +
                                  std::to_wstring(entries.size()) + L" files?";
    if (anyNew) text += L"\n\nNew files are moved to the trash.";
    if (anyOld) text += L"\n\nChanges to tracked files cannot be undone.";
    return AskYesNo(owner, L"Discard changes", text, true);
}

GitResult<> DiscardEntries(const std::vector<StatusEntry>& entries,
                           const std::wstring&             workTree) {
    std::vector<std::wstring> restore;
    std::vector<std::wstring> untrack;
    std::vector<std::wstring> trash;
    for (const StatusEntry& e : entries) {
        if (!e.IsNew()) {
            const std::vector<std::wstring> paths = EntryPaths(e);
            restore.insert(restore.end(), paths.begin(), paths.end());
            continue;
        }
        if (!e.untracked) untrack.push_back(e.path);
        trash.push_back(e.path);
    }
    if (GitResult<> restored = RestorePaths(restore, workTree); !restored)
        return restored;
    if (GitResult<> untracked = UntrackPaths(untrack, workTree); !untracked)
        return untracked;
    for (const std::wstring& path : trash) {
        const std::wstring full = RepoFilePath(workTree, path);
        if (!MoveToTrash(full)) {
            return std::unexpected(
                GitError{L"Could not move " + full + L" to the trash."});
        }
    }
    return {};
}

DiffLoad WorkTreeDiff(const std::vector<StatusEntry>& entries, bool hasHead,
                      const std::wstring& cwd) {
    std::vector<StatusEntry>  plain;
    std::vector<std::wstring> conflicted;
    for (const StatusEntry& e : entries) {
        if (e.conflicted)
            conflicted.push_back(e.path);
        else
            plain.push_back(e);
    }
    return [plain = std::move(plain), conflicted = std::move(conflicted), hasHead,
            cwd](ProcessCanceller& cancel) -> GitResult<std::wstring> {
        std::wstring text;
        if (!conflicted.empty()) {
            GitResult<std::wstring> diff = LoadConflictDiff(conflicted, cwd, &cancel);
            if (!diff) return diff;
            text += *diff;
        }
        if (!plain.empty()) {
            GitResult<std::wstring> diff = LoadWorkTreeDiff(plain, hasHead, cwd, &cancel);
            if (!diff) return diff;
            text += *diff;
        }
        return text;
    };
}

std::optional<StashRequest> AskStash(wxWindow* owner, std::vector<std::wstring> paths) {
    const std::wstring title = paths.empty()
                                   ? std::wstring(L"Stash all changes")
                                   : L"Stash " + std::to_wstring(paths.size()) +
                                         (paths.size() == 1 ? L" file" : L" files");
    FormDialog         dialog(owner, title);
    wxTextCtrl*        message = dialog.AddLabeled(
        L"&Message (optional):",
        [](wxWindow* parent) { return new wxTextCtrl(parent, wxID_ANY); });
    message->SetMinSize(wxSize(dialog.FromDIP(320), -1));
    wxCheckBox* untracked = dialog.AddCheck(L"Include &untracked files", false);
    wxCheckBox* keepIndex = dialog.AddCheck(L"&Keep staged changes in the working tree",
                                            false);
    if (!dialog.Run(message)) return std::nullopt;
    StashRequest request;
    request.message          = Trim(message->GetValue().ToStdWstring());
    request.paths            = std::move(paths);
    request.includeUntracked = untracked->GetValue();
    request.keepIndex        = keepIndex->GetValue();
    return request;
}

}
