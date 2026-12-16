#include "forge/Dates.hpp"

#include "git/Config.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <chrono>
#include <ctime>

namespace git_tools {

namespace {

std::optional<int> Digits(std::wstring_view text, size_t at, size_t count) {
    if (at + count > text.size()) return std::nullopt;
    int value = 0;
    for (size_t i = at; i < at + count; ++i) {
        if (text[i] < L'0' || text[i] > L'9') return std::nullopt;
        value = value * 10 + (text[i] - L'0');
    }
    return value;
}

std::int64_t DaysFromCivil(std::int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto         yoe = static_cast<unsigned>(y - era * 400);
    const unsigned     doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned     doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

std::wstring Ago(std::int64_t count, const wchar_t* unit) {
    return std::to_wstring(count) + L" " + unit + (count == 1 ? L"" : L"s") + L" ago";
}

}

std::optional<std::int64_t> ParseIsoTime(std::wstring_view text) {
    const auto year   = Digits(text, 0, 4);
    const auto month  = Digits(text, 5, 2);
    const auto day    = Digits(text, 8, 2);
    const auto hour   = Digits(text, 11, 2);
    const auto minute = Digits(text, 14, 2);
    const auto second = Digits(text, 17, 2);
    if (!year || !month || !day || !hour || !minute || !second || text[4] != L'-' ||
        text[7] != L'-' || (text[10] != L'T' && text[10] != L' ') || text[13] != L':' ||
        text[16] != L':' || *month < 1 || *month > 12 || *day < 1 || *day > 31) {
        return std::nullopt;
    }
    size_t pos = 19;
    if (pos < text.size() && text[pos] == L'.') {
        ++pos;
        while (pos < text.size() && text[pos] >= L'0' && text[pos] <= L'9') ++pos;
    }
    std::int64_t offset = 0;
    if (pos < text.size() && (text[pos] == L'+' || text[pos] == L'-')) {
        const auto oh = Digits(text, pos + 1, 2);
        const auto om = Digits(
            text, pos + (text.size() > pos + 3 && text[pos + 3] == L':' ? 4 : 3), 2);
        if (!oh || !om) return std::nullopt;
        offset = (*oh * 60 + *om) * 60 * (text[pos] == L'-' ? -1 : 1);
    } else if (pos < text.size() && text[pos] != L'Z') {
        return std::nullopt;
    }
    const std::int64_t days = DaysFromCivil(*year, static_cast<unsigned>(*month),
                                            static_cast<unsigned>(*day));
    return days * 86400 + *hour * 3600 + *minute * 60 + *second - offset;
}

std::wstring FormatRelativeTime(std::int64_t now, std::int64_t time) {
    const std::int64_t age = now - time;
    if (age < -60) return FormatAbsoluteTime(time);
    if (age < 60) return L"just now";
    if (age < 3600) return Ago(age / 60, L"minute");
    if (age < 86400) return Ago(age / 3600, L"hour");
    if (age < 86400 * 30) return Ago(age / 86400, L"day");
    if (age < 86400 * 365) return Ago(age / (86400 * 30), L"month");
    return Ago(age / (86400 * 365), L"year");
}

std::wstring FormatAbsoluteTime(std::int64_t time) {
    const auto value = static_cast<std::time_t>(time);
    std::tm    local{};
#ifdef _WIN32
    if (localtime_s(&local, &value) != 0) return {};
#else
    if (!localtime_r(&value, &local)) return {};
#endif
    wchar_t      buffer[32];
    const size_t n = std::wcsftime(buffer, std::size(buffer), L"%Y-%m-%d %H:%M", &local);
    return std::wstring(buffer, n);
}

std::int64_t NowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::wstring FormatForgeTime(std::int64_t time) {
    if (time <= 0) return {};
    return ToLower(ConfigGet(kDateFormatKey)) == L"absolute"
               ? FormatAbsoluteTime(time)
               : FormatRelativeTime(NowSeconds(), time);
}

std::wstring FormatDuration(std::int64_t seconds) {
    if (seconds < 0) return {};
    const auto two = [](std::int64_t n) {
        return (n < 10 ? L"0" : L"") + std::to_wstring(n);
    };
    if (seconds < 60) return std::to_wstring(seconds) + L"s";
    if (seconds < 3600) {
        return std::to_wstring(seconds / 60) + L"m " + two(seconds % 60) + L"s";
    }
    return std::to_wstring(seconds / 3600) + L"h " + two(seconds / 60 % 60) + L"m";
}

}
