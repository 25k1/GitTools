#include "forge/Tracker.hpp"

#include <algorithm>
#include <cwctype>
#include <utility>

namespace git_tools {

namespace {

std::unexpected<GitError> Unsupported() {
    return std::unexpected(GitError{L"This issue tracker does not record time."});
}

std::optional<double> Number(std::wstring_view text) {
    double value  = 0;
    double scale  = 0;
    bool   digits = false;
    for (wchar_t c : text) {
        if (c >= L'0' && c <= L'9') {
            digits = true;
            if (scale == 0) {
                value = value * 10 + (c - L'0');
            } else {
                value += (c - L'0') * scale;
                scale /= 10;
            }
        } else if ((c == L'.' || c == L',') && scale == 0) {
            scale = 0.1;
        } else {
            return std::nullopt;
        }
    }
    if (!digits) return std::nullopt;
    return value;
}

std::wstring_view Trimmed(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front())) text.remove_prefix(1);
    while (!text.empty() && std::iswspace(text.back())) text.remove_suffix(1);
    return text;
}

}

std::wstring IssueTracker::Reference(std::int64_t        number,
                                     const std::wstring& keyword) const {
    const std::wstring ref = L"#" + std::to_wstring(number);
    return keyword.empty() ? ref : keyword + L" " + ref;
}

GitResult<std::vector<Issue>> IssueTracker::ListReferences(
    ProcessCanceller* cancel) const {
    return ListIssues(PullFilter::Open, cancel);
}

GitResult<std::vector<FieldChoice>> IssueTracker::TimeActivities(
    ProcessCanceller*) const {
    return Unsupported();
}

GitResult<> IssueTracker::LogTime(std::int64_t, const TimeEntry&,
                                  ProcessCanceller*) const {
    return Unsupported();
}

IssueField MakeField(std::string key, std::wstring label, FieldKind kind, bool optional,
                     std::vector<FieldChoice>  choices,
                     std::vector<std::int64_t> selected) {
    IssueField field;
    field.key      = std::move(key);
    field.label    = std::move(label);
    field.kind     = kind;
    field.optional = optional;
    field.choices  = std::move(choices);
    field.selected = std::move(selected);
    return field;
}

const IssueField* FindField(const std::vector<IssueField>& fields, std::string_view key) {
    const auto it = std::ranges::find(fields, key, &IssueField::key);
    return it == fields.end() ? nullptr : &*it;
}

std::optional<double> ParseHours(std::wstring_view text) {
    text = Trimmed(text);
    std::optional<double> hours;
    if (const size_t colon = text.find(L':'); colon != text.npos) {
        const std::optional<double> h = Number(Trimmed(text.substr(0, colon)));
        const std::optional<double> m = Number(Trimmed(text.substr(colon + 1)));
        if (h && m && *m < 60 && *h == static_cast<long long>(*h) &&
            *m == static_cast<long long>(*m)) {
            hours = *h + *m / 60;
        }
    } else if (text.ends_with(L'm')) {
        if (const auto m = Number(Trimmed(text.substr(0, text.size() - 1))))
            hours = *m / 60;
    } else if (text.ends_with(L'h')) {
        hours = Number(Trimmed(text.substr(0, text.size() - 1)));
    } else {
        hours = Number(text);
    }
    if (!hours || *hours <= 0 || *hours > 1000) return std::nullopt;
    return hours;
}

}
