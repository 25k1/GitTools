#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace git_tools {

inline constexpr wchar_t kDateFormatKey[] = L"dateformat";

[[nodiscard]] std::optional<std::int64_t> ParseIsoTime(std::wstring_view text);

[[nodiscard]] std::wstring FormatRelativeTime(std::int64_t now, std::int64_t time);

[[nodiscard]] std::wstring FormatAbsoluteTime(std::int64_t time);

[[nodiscard]] std::int64_t NowSeconds();

[[nodiscard]] std::wstring FormatForgeTime(std::int64_t time);

[[nodiscard]] std::wstring FormatDuration(std::int64_t seconds);

}
