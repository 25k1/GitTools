#pragma once

#include "git/GitError.hpp"
#include "git/Process.hpp"

#include <functional>
#include <string>

class wxWindow;

namespace git_tools {

using DiffLoad = std::function<GitResult<std::wstring>(ProcessCanceller& cancel)>;

struct DiffWindowParams {
    std::wstring title;
    std::wstring diffText;
    std::wstring workTree;
    DiffLoad     load;
    std::wstring revision;
};

void ShowDiffWindow(wxWindow* owner, const DiffWindowParams& params);

}
