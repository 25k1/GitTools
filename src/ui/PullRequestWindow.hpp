#pragma once

#include "git/Git.hpp"

namespace git_tools {

struct PullWindowParams {
    RepoContext repo;
    bool        create = false;
};

int ShowPullRequestWindow(const PullWindowParams& params);

}
