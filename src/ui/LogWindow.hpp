#pragma once

#include "git/Git.hpp"
#include "ui/LogTopRows.hpp"

#include <string>
#include <vector>

namespace git_tools {

struct LogStart {
    GitResult<CommitList> log;
    TopState              top;
};

[[nodiscard]] LogStart StartLog(const RepoContext&               repo,
                                const std::vector<std::wstring>& logArgs,
                                ProcessCanceller*                cancel = nullptr);

int ShowLogWindow(const RepoContext& repo, std::wstring query,
                  std::vector<std::wstring> logArgs, CommitList log, TopState top);

}
