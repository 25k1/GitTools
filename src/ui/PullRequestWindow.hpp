#pragma once

#include "git/Git.hpp"

#include <cstdint>

namespace git_tools {

struct PullWindowParams {
    RepoContext  repo;
    bool         create = false;
    std::int64_t focus  = 0;
};

int ShowPullRequestWindow(const PullWindowParams& params);

}
