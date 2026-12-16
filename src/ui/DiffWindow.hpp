#pragma once

#include "git/GitError.hpp"
#include "git/Process.hpp"

#include <functional>
#include <memory>
#include <string>

class wxWindow;

namespace git_tools {

class DiffReview;

using DiffLoad = std::function<GitResult<std::wstring>(ProcessCanceller& cancel)>;

struct DiffWindowParams {
    std::wstring                title;
    std::wstring                diffText;
    std::wstring                workTree;
    DiffLoad                    load;
    std::wstring                revision;
    std::shared_ptr<DiffReview> review;
};

void ShowDiffWindow(wxWindow* owner, const DiffWindowParams& params);

}
