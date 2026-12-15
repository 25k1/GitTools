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

inline constexpr int kBinaryLineCount  = -2;
inline constexpr int kUnknownLineCount = -1;

int           ParseLineCount(std::string_view field);
CommitStat    ParseShortStat(std::string_view line);
CommitDetails ParseCommitDetails(std::string_view output);

struct RepoPaths {
    std::wstring gitDir;
    std::wstring workTree;
};

RepoPaths ParseRepoPaths(std::string_view output);

std::map<std::wstring, std::wstring> ParseConfigSection(std::string_view  output,
                                                        std::wstring_view section);

}
