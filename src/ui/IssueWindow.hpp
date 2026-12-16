#pragma once

#include "git/Git.hpp"

#include <cstdint>

namespace git_tools {

struct IssueWindowParams {
    RepoContext  repo;
    std::int64_t focus  = 0;
    bool         create = false;
};

int ShowIssueWindow(const IssueWindowParams& params);

}
