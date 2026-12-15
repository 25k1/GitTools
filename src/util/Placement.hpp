#pragma once

#include "util/Text.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace git_tools {

struct Placement {
    int  x         = 0;
    int  y         = 0;
    int  width     = 0;
    int  height    = 0;
    bool maximized = false;

    bool operator==(const Placement&) const = default;
};

[[nodiscard]] inline std::optional<Placement> ParsePlacement(std::wstring_view text) {
    const auto fields = SplitFields<5>(text, L',');
    if (!fields) return std::nullopt;
    const std::optional<int> x         = ParseInt((*fields)[0]);
    const std::optional<int> y         = ParseInt((*fields)[1]);
    const std::optional<int> width     = ParseInt((*fields)[2]);
    const std::optional<int> height    = ParseInt((*fields)[3]);
    const std::optional<int> maximized = ParseInt((*fields)[4]);
    if (!x || !y || !width || !height || !maximized || *width <= 0 || *height <= 0 ||
        (*maximized != 0 && *maximized != 1)) {
        return std::nullopt;
    }
    return Placement{*x, *y, *width, *height, *maximized == 1};
}

[[nodiscard]] inline std::wstring FormatPlacement(const Placement& p) {
    return std::to_wstring(p.x) + L',' + std::to_wstring(p.y) + L',' +
           std::to_wstring(p.width) + L',' + std::to_wstring(p.height) + L',' +
           (p.maximized ? L'1' : L'0');
}

}
