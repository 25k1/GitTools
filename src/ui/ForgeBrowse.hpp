#pragma once

#include "forge/Remote.hpp"
#include "git/GitError.hpp"
#include "git/Process.hpp"

#include <functional>
#include <string>

class wxWindow;

namespace git_tools {

class BackgroundTask;

using ForgePageUrl = std::function<GitResult<std::wstring>(const ForgeTarget& target,
                                                           ProcessCanceller&  cancel)>;

void OpenForgePage(wxWindow* owner, BackgroundTask& task, std::wstring cwd,
                   std::wstring remote, ForgePageUrl url);

[[nodiscard]] GitResult<std::wstring> BranchCompareUrl(const ForgeTarget&  target,
                                                       const std::wstring& cwd,
                                                       const std::wstring& head,
                                                       bool                pullRequest,
                                                       ProcessCanceller&   cancel);

}
