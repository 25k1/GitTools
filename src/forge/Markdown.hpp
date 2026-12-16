#pragma once

#include <string>
#include <string_view>

namespace git_tools {

[[nodiscard]] std::wstring CleanMarkdown(std::wstring_view text);

}
