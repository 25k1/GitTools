#pragma once

#include "git/Types.hpp"

#include <map>
#include <string>
#include <string_view>

namespace git_tools {

struct CommitStat {
    int insertions = 0;
    int deletions  = 0;
};

inline constexpr int kMaxLineCount = 1000000000;

[[nodiscard]] LineCount     ParseLineCount(std::string_view field);
[[nodiscard]] CommitStat    ParseShortStat(std::string_view line);
[[nodiscard]] CommitDetails ParseCommitDetails(std::string_view output);

struct RepoPaths {
    std::wstring gitDir;
    std::wstring workTree;
};

[[nodiscard]] RepoPaths ParseRepoPaths(std::string_view output);

[[nodiscard]] std::map<std::wstring, std::wstring> ParseConfigSection(
    std::string_view output, std::wstring_view section);

}
