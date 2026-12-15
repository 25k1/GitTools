#pragma once

#include "git/WorkTree.hpp"
#include "ui/DiffWindow.hpp"

#include <optional>
#include <string>
#include <vector>

class wxWindow;

namespace git_tools {

[[nodiscard]] bool AskDiscard(wxWindow* owner, const std::vector<StatusEntry>& entries);
[[nodiscard]] GitResult<> DiscardEntries(const std::vector<StatusEntry>& entries,
                                         const std::wstring&             workTree);
[[nodiscard]] DiffLoad WorkTreeDiff(const std::vector<StatusEntry>& entries, bool hasHead,
                                    const std::wstring& cwd);
[[nodiscard]] std::optional<StashRequest> AskStash(wxWindow*                 owner,
                                                   std::vector<std::wstring> paths);

}
