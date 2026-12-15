#pragma once

#include "util/Encoding.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <type_traits>

namespace git_tools {

inline wchar_t FoldCase(wchar_t c) {
    constexpr size_t          kTableSize = 0x10000;
    static const std::wstring table      = [] {
        std::wstring all(kTableSize, L'\0');
        for (size_t i = 0; i < kTableSize; ++i) all[i] = static_cast<wchar_t>(i);
        return ToLower(std::move(all));
    }();
    const auto unit = static_cast<std::make_unsigned_t<wchar_t>>(c);
    if constexpr (sizeof(wchar_t) > 2) {
        if (unit >= kTableSize) return ToLower(std::wstring(1, c)).front();
    }
    return table[unit];
}

inline std::wstring FoldCase(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& c : out) c = FoldCase(c);
    return out;
}

[[nodiscard]] inline size_t FindText(std::wstring_view hay, std::wstring_view needle,
                                     size_t from, bool forward, bool matchCase) {
    constexpr size_t npos = std::wstring_view::npos;
    const size_t     n    = needle.size();
    if (n == 0 || n > hay.size()) return npos;
    if (matchCase) {
        if (forward) return hay.find(needle, from);
        return from == 0 ? npos : hay.rfind(needle, from - 1);
    }

    const std::wstring folded  = FoldCase(needle);
    const auto         matches = [&](size_t at) {
        for (size_t j = 0; j < n; ++j) {
            if (FoldCase(hay[at + j]) != folded[j]) return false;
        }
        return true;
    };
    const size_t last = hay.size() - n;
    if (forward) {
        for (size_t at = from; at <= last; ++at) {
            if (matches(at)) return at;
        }
        return npos;
    }
    if (from == 0) return npos;
    for (size_t at = std::min(from - 1, last) + 1; at-- > 0;) {
        if (matches(at)) return at;
    }
    return npos;
}

}
