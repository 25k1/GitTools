#pragma once

#include "git/Git.hpp"

#include <string>

namespace git_tools {

struct BranchWindowParams {
    std::wstring title;
    RepoContext  repo;
    RefList      refs;
};

int ShowBranchWindow(const BranchWindowParams& params);

}
