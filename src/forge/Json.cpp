#include "forge/Json.hpp"

#include "util/Encoding.hpp"

#include <limits>

namespace git_tools {

std::optional<Json> ParseJson(std::string_view text) {
    Json value = Json::parse(text.begin(), text.end(), nullptr, false);
    if (value.is_discarded()) return std::nullopt;
    return value;
}

std::string DumpJson(const Json& value) {
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

const Json& JsonMember(const Json& object, std::string_view key) {
    static const Json kNull;
    if (!object.is_object()) return kNull;
    const auto it = object.find(key);
    return it == object.end() ? kNull : *it;
}

std::wstring JsonText(const Json& value) {
    if (!value.is_string()) return {};
    return Utf8ToWide(value.get_ref<const std::string&>());
}

std::wstring JsonString(const Json& object, std::string_view key) {
    return JsonText(JsonMember(object, key));
}

std::optional<std::int64_t> JsonInt(const Json& object, std::string_view key) {
    const Json& value = JsonMember(object, key);
    if (value.is_number_unsigned()) {
        const auto n = value.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(n);
    }
    if (value.is_number_integer()) return value.get<std::int64_t>();
    return std::nullopt;
}

bool JsonBool(const Json& object, std::string_view key, bool fallback) {
    const Json& value = JsonMember(object, key);
    return value.is_boolean() ? value.get<bool>() : fallback;
}

Json JsonWide(std::wstring_view text) {
    return Json(WideToUtf8(text));
}

}
