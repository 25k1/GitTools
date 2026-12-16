#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace git_tools {

using Json = nlohmann::json;

[[nodiscard]] std::optional<Json> ParseJson(std::string_view text);

[[nodiscard]] std::string DumpJson(const Json& value);

[[nodiscard]] const Json& JsonMember(const Json& object, std::string_view key);

[[nodiscard]] std::wstring JsonText(const Json& value);

[[nodiscard]] std::wstring JsonString(const Json& object, std::string_view key);

[[nodiscard]] std::optional<std::int64_t> JsonInt(const Json&      object,
                                                  std::string_view key);

[[nodiscard]] bool JsonBool(const Json& object, std::string_view key,
                            bool fallback = false);

[[nodiscard]] Json JsonWide(std::wstring_view text);

}
