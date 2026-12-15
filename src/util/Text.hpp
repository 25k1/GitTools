#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace git_tools {

namespace text_detail {

template <typename C>
std::basic_string<C> TrimRight(std::basic_string_view<C> s) {
    constexpr C  kSpace[] = {C(' '), C('\t'), C('\r'), C('\n'), C(0)};
    const size_t end      = s.find_last_not_of(kSpace);
    return std::basic_string<C>(s.substr(0, end == s.npos ? 0 : end + 1));
}

}

[[nodiscard]] inline std::optional<std::uint64_t> ParseUnsigned(std::string_view s) {
    std::uint64_t value     = 0;
    const char*   end       = s.data() + s.size();
    const auto [ptr, error] = std::from_chars(s.data(), end, value);
    if (s.empty() || error != std::errc() || ptr != end) return std::nullopt;
    return value;
}

[[nodiscard]] inline std::optional<std::uint64_t> ParseUnsigned(std::wstring_view s) {
    constexpr size_t kMaxDigits = 20;
    char             narrow[kMaxDigits];
    if (s.size() > kMaxDigits) return std::nullopt;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] < L'0' || s[i] > L'9') return std::nullopt;
        narrow[i] = static_cast<char>(s[i]);
    }
    return ParseUnsigned(std::string_view(narrow, s.size()));
}

[[nodiscard]] inline std::optional<int> ParseInt(std::wstring_view s) {
    const bool negative = s.starts_with(L'-');
    if (negative) s.remove_prefix(1);
    const std::optional<std::uint64_t> magnitude = ParseUnsigned(s);
    const std::uint64_t                limit     = negative ? std::uint64_t{1} + INT_MAX
                                                            : std::uint64_t{INT_MAX};
    if (!magnitude || *magnitude > limit) return std::nullopt;
    return negative ? static_cast<int>(-static_cast<std::int64_t>(*magnitude))
                    : static_cast<int>(*magnitude);
}

inline bool IsOneOf(std::wstring_view s, std::span<const std::wstring_view> set) {
    return std::ranges::find(set, s) != set.end();
}

inline bool StartsWithAny(std::wstring_view                  s,
                          std::span<const std::wstring_view> prefixes) {
    return std::ranges::any_of(prefixes,
                               [s](std::wstring_view p) { return s.starts_with(p); });
}

inline std::vector<std::wstring> Concat(std::vector<std::wstring>        head,
                                        const std::vector<std::wstring>& tail) {
    head.insert(head.end(), tail.begin(), tail.end());
    return head;
}

inline std::string TrimRight(std::string_view s) {
    return text_detail::TrimRight(s);
}

inline std::wstring TrimRight(std::wstring_view s) {
    return text_detail::TrimRight(s);
}

inline std::wstring Trim(std::wstring_view s) {
    const size_t begin = s.find_first_not_of(L" \t\r\n");
    return begin == s.npos ? std::wstring() : TrimRight(s.substr(begin));
}

template <typename C>
class FieldReader {
public:
    FieldReader(std::basic_string_view<C> text, C delimiter)
        : rest_(text), delimiter_(delimiter) {}

    std::optional<std::basic_string_view<C>> Next() {
        if (rest_.empty()) return std::nullopt;
        const size_t                    end   = rest_.find(delimiter_);
        const std::basic_string_view<C> field = rest_.substr(0, end);
        rest_.remove_prefix(end == rest_.npos ? rest_.size() : end + 1);
        return field;
    }

private:
    std::basic_string_view<C> rest_;
    C                         delimiter_;
};

template <size_t N, typename C>
[[nodiscard]] std::optional<std::array<std::basic_string_view<C>, N>> SplitFields(
    std::basic_string_view<C> text, C delimiter) {
    static_assert(N > 0);
    std::array<std::basic_string_view<C>, N> fields;
    for (size_t i = 0; i + 1 < N; ++i) {
        const size_t end = text.find(delimiter);
        if (end == text.npos) return std::nullopt;
        fields[i] = text.substr(0, end);
        text.remove_prefix(end + 1);
    }
    fields[N - 1] = text;
    return fields;
}

template <size_t N>
std::wstring JoinFormat(const std::array<std::wstring_view, N>& fields,
                        std::wstring_view                       separator) {
    std::wstring out;
    for (size_t i = 0; i < N; ++i) {
        if (i) out += separator;
        out += fields[i];
    }
    return out;
}

template <typename F>
void ForEachLine(std::wstring_view text, F&& fn) {
    for (size_t pos = 0;;) {
        const size_t      eol  = text.find(L'\n', pos);
        std::wstring_view line = text.substr(pos,
                                             eol == text.npos ? text.npos : eol - pos);
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        if constexpr (std::is_same_v<std::invoke_result_t<F&, std::wstring_view>, bool>) {
            if (!fn(line)) return;
        } else {
            fn(line);
        }
        if (eol == text.npos) return;
        pos = eol + 1;
    }
}

inline std::vector<std::wstring> SplitLines(std::wstring_view text) {
    std::vector<std::wstring> lines;
    ForEachLine(text, [&](std::wstring_view line) { lines.emplace_back(line); });
    return lines;
}

inline std::vector<size_t> WrapPoints(std::wstring_view line, size_t width,
                                      size_t nextWidth = 0) {
    std::vector<size_t> starts{0};
    if (width == 0) return starts;
    if (nextWidth == 0) nextWidth = width;
    for (size_t start = 0, limit = width; line.size() - start > limit;
         limit = nextWidth) {
        const size_t space = line.rfind(L' ', start + limit);
        const size_t text  = line.find_first_not_of(L" \t", start);
        const bool   word  = space != line.npos && space > start && text < space;
        start              = word ? space + 1 : start + limit;
        starts.push_back(start);
    }
    return starts;
}

inline std::vector<std::wstring> Split(std::wstring_view s, wchar_t delim) {
    std::vector<std::wstring> out;
    for (size_t start = 0;;) {
        const size_t end = s.find(delim, start);
        out.emplace_back(s.substr(start, end == s.npos ? s.npos : end - start));
        if (end == s.npos) return out;
        start = end + 1;
    }
}

inline std::wstring Join(const std::vector<std::wstring>& parts,
                         std::wstring_view                separator) {
    std::wstring out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += separator;
        out += parts[i];
    }
    return out;
}

inline bool ReplaceAll(std::wstring& text, std::wstring_view from, std::wstring_view to) {
    if (from.empty()) return false;
    bool replaced = false;
    for (size_t pos = text.find(from); pos != std::wstring::npos;
         pos        = text.find(from, pos + to.size())) {
        text.replace(pos, from.size(), to);
        replaced = true;
    }
    return replaced;
}

inline std::wstring NormalizeCRLF(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size() + s.size() / 32);
    for (wchar_t c : s) {
        if (c == L'\n')
            out += L"\r\n";
        else if (c != L'\r')
            out += c;
    }
    return out;
}

inline std::wstring NormalizeLF(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c != L'\r') out += c;
    }
    return out;
}

inline std::wstring NativeLineEnds(std::wstring_view s) {
#ifdef _WIN32
    return NormalizeCRLF(s);
#else
    return NormalizeLF(s);
#endif
}

}
