#pragma once

#include "git/Git.hpp"

#include <string>
#include <vector>

namespace git_tools {

struct CommitWindowParams {
    RepoContext               repo;
    std::vector<std::wstring> checked;
};

void ShowCommitWindow(const CommitWindowParams& params);

}
