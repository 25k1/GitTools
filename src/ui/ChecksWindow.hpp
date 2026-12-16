#pragma once

#include "git/Git.hpp"

#include <string>

namespace git_tools {

struct ChecksWindowParams {
    RepoContext  repo;
    std::wstring rev = L"HEAD";
    std::wstring label;
};

int ShowChecksWindow(const ChecksWindowParams& params);

}
