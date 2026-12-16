#include "forge/Markdown.hpp"

#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <cwctype>
#include <vector>

namespace git_tools {

namespace {

bool IsTagStart(std::wstring_view text, size_t at) {
    if (at + 1 >= text.size() || text[at] != L'<') return false;
    const wchar_t next = text[at + 1] == L'/' && at + 2 < text.size() ? text[at + 2]
                                                                      : text[at + 1];
    return std::iswalpha(next) != 0;
}

std::wstring TagName(std::wstring_view tag) {
    size_t start = tag.find_first_not_of(L"</");
    size_t end   = start;
    while (end < tag.size() && std::iswalnum(tag[end])) ++end;
    std::wstring name(tag.substr(start, end - start));
    return ToLower(name);
}

size_t Closing(std::wstring_view text, size_t open, wchar_t close) {
    int depth = 0;
    for (size_t i = open; i < text.size(); ++i) {
        if (text[i] == text[open]) ++depth;
        if (text[i] == close && --depth == 0) return i;
        if (text[i] == L'\n' && i + 1 < text.size() && text[i + 1] == L'\n') break;
    }
    return std::wstring_view::npos;
}

std::wstring CleanLine(std::wstring_view line) {
    std::wstring out;
    for (size_t i = 0; i < line.size();) {
        const wchar_t c = line[i];
        if (c == L'`') {
            const size_t end = line.find(L'`', i + 1);
            if (end != line.npos) {
                out.append(line.substr(i, end - i + 1));
                i = end + 1;
                continue;
            }
        }
        const bool image = c == L'!' && i + 1 < line.size() && line[i + 1] == L'[';
        if (c == L'[' || image) {
            const size_t open  = image ? i + 1 : i;
            const size_t close = Closing(line, open, L']');
            if (close != line.npos && close + 1 < line.size() &&
                line[close + 1] == L'(') {
                const size_t end = Closing(line, close + 1, L')');
                if (end != line.npos) {
                    const std::wstring label = CleanLine(
                        line.substr(open + 1, close - open - 1));
                    std::wstring_view url = line.substr(close + 2, end - close - 2);
                    url                   = url.substr(0, url.find(L' '));
                    if (image) {
                        out += label.empty() ? L"[image]" : L"[image: " + label + L"]";
                    } else if (label.empty() || label == url) {
                        out.append(url);
                    } else {
                        out += label + L" (" + std::wstring(url) + L")";
                    }
                    i = end + 1;
                    continue;
                }
            }
        }
        if (IsTagStart(line, i)) {
            const size_t end = line.find(L'>', i);
            if (end != line.npos) {
                const std::wstring name = TagName(line.substr(i, end - i));
                if (name == L"img") out += L"[image]";
                if (name == L"br") out += L" ";
                i = end + 1;
                continue;
            }
        }
        out += c;
        ++i;
    }
    return out;
}

}

std::wstring CleanMarkdown(std::wstring_view text) {
    std::wstring flat;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text.substr(i, 4) == L"<!--") {
            const size_t end = text.find(L"-->", i + 4);
            if (end == text.npos) break;
            i = end + 2;
            continue;
        }
        if (text[i] != L'\r') flat += text[i];
    }

    std::vector<std::wstring> lines;
    bool                      fenced = false;
    ForEachLine(flat, [&](std::wstring_view line) {
        const std::wstring trimmed = Trim(line);
        if (trimmed.starts_with(L"```") || trimmed.starts_with(L"~~~")) fenced = !fenced;
        std::wstring cleaned = fenced || trimmed.starts_with(L"```") ? std::wstring(line)
                                                                     : CleanLine(line);
        const bool   blank   = Trim(cleaned).empty();
        if (blank && !fenced && !Trim(line).empty()) return;
        if (blank && !lines.empty() && Trim(lines.back()).empty()) return;
        lines.push_back(blank ? std::wstring() : TrimRight(std::wstring_view(cleaned)));
    });
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    while (!lines.empty() && lines.front().empty()) lines.erase(lines.begin());

    std::wstring out;
    for (const std::wstring& line : lines) {
        if (!out.empty()) out += L'\n';
        out += line;
    }
    return out;
}

}
