#pragma once

#include <expected>
#include <string>

namespace git_tools {

struct GitError {
    std::wstring message;
};

template <typename T = void>
using GitResult = std::expected<T, GitError>;

}
