#pragma once

#include "git/Git.hpp"

#include <string>
#include <vector>

namespace git_tools {

enum class LogErrors {
    Report,
    Ignore,
};

void ShowLogWindow(const RepoContext& repo, std::wstring query,
                   std::vector<std::wstring> logArgs, LogErrors errors);

}
