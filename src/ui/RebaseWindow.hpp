#pragma once

#include "git/Git.hpp"
#include "git/Rebase.hpp"

#include <string>

namespace git_tools {

struct RebaseWindowParams {
    RepoContext   repo;
    RebaseOptions options;
    std::wstring  from;
    std::wstring  todoFile;
    std::wstring  description;
};

void ShowRebaseWindow(const RebaseWindowParams& params);

}
