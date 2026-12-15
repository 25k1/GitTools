#include "git/Parsers.hpp"

#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <optional>
#include <vector>

namespace git_tools {

namespace {

constexpr long long kMaxLineCount = 1000000000LL;

class NulFields {
public:
    explicit NulFields(std::string_view text) : rest_(text) {}

    std::optional<std::string_view> Next() {
        if (rest_.empty()) return std::nullopt;
        const size_t           nul   = rest_.find('\0');
        const std::string_view field = rest_.substr(0, nul);
        rest_.remove_prefix(nul == rest_.npos ? rest_.size() : nul + 1);
        return field;
    }

private:
    std::string_view rest_;
};

struct LineCounts {
    std::string_view path;
    int              insertions = kUnknownLineCount;
    int              deletions  = kUnknownLineCount;
};

const LineCounts* FindCounts(const std::vector<LineCounts>& counts, size_t index,
                             std::string_view path) {
    if (index < counts.size() && counts[index].path == path) return &counts[index];
    const auto it = std::ranges::find(counts, path, &LineCounts::path);
    return it == counts.end() ? nullptr : &*it;
}

}

int ParseLineCount(std::string_view field) {
    if (field == "-") return kBinaryLineCount;
    long long value = 0;
    return ParseDigits(field, value) ? static_cast<int>(std::min(value, kMaxLineCount))
                                     : kUnknownLineCount;
}

CommitStat ParseShortStat(std::string_view line) {
    CommitStat stat;
    while (!line.empty()) {
        const size_t     comma = std::min(line.find(','), line.size());
        std::string_view part  = line.substr(0, comma);
        line.remove_prefix(std::min(comma + 1, line.size()));

        part.remove_prefix(std::min(part.find_first_not_of(' '), part.size()));
        const int count = ParseLineCount(part.substr(0, part.find(' ')));
        if (count < 0) continue;
        if (part.ends_with("(+)")) stat.insertions = count;
        if (part.ends_with("(-)")) stat.deletions = count;
    }
    return stat;
}

CommitDetails ParseCommitDetails(std::string_view output) {
    CommitDetails details;
    const size_t  end = output.find('\0');
    details.message   = Utf8ToWide(TrimRight(output.substr(0, end)));
    if (end == output.npos) return details;

    std::vector<std::string_view> paths;
    std::vector<LineCounts>       counts;
    NulFields                     fields(output.substr(end + 1));
    while (std::optional<std::string_view> next = fields.Next()) {
        std::string_view field = *next;
        field.remove_prefix(std::min(field.find_first_not_of('\n'), field.size()));
        if (field.empty()) continue;

        if (field.front() == ':') {
            const size_t space = field.rfind(' ');
            const char   kind  = space + 1 < field.size() ? field[space + 1] : '?';
            FileChange&  fc    = details.changes.emplace_back();
            fc.kindChar        = static_cast<wchar_t>(kind);
            fc.kind            = KindFromChar(fc.kindChar);
            if (HasOldPath(fc.kind)) fc.oldPath = Utf8ToWide(fields.Next().value_or(""));
            const std::string_view path = fields.Next().value_or("");
            fc.path                     = Utf8ToWide(path);
            paths.push_back(path);
            continue;
        }

        const size_t first  = field.find('\t');
        const size_t second = field.find('\t', first + 1);
        if (first == field.npos || second == field.npos) continue;
        LineCounts& c = counts.emplace_back();
        c.insertions  = ParseLineCount(field.substr(0, first));
        c.deletions   = ParseLineCount(field.substr(first + 1, second - first - 1));
        c.path        = field.substr(second + 1);
        if (c.path.empty()) {
            fields.Next();
            c.path = fields.Next().value_or("");
        }
    }

    for (size_t i = 0; i < details.changes.size(); ++i) {
        if (const LineCounts* c = FindCounts(counts, i, paths[i])) {
            details.changes[i].insertions = c->insertions;
            details.changes[i].deletions  = c->deletions;
        }
    }
    return details;
}

RepoPaths ParseRepoPaths(std::string_view output) {
    RepoPaths    paths;
    const size_t newline = output.find('\n');
    paths.gitDir         = Utf8ToWide(TrimRight(output.substr(0, newline)));
    if (newline != std::string_view::npos) {
        paths.workTree = Utf8ToWide(TrimRight(output.substr(newline + 1)));
    }
    return paths;
}

std::map<std::wstring, std::wstring> ParseConfigSection(std::string_view  output,
                                                        std::wstring_view section) {
    std::map<std::wstring, std::wstring> entries;
    NulFields                            fields(output);
    while (const auto record = fields.Next()) {
        const size_t newline = record->find('\n');
        std::wstring key     = ToLower(Utf8ToWide(record->substr(0, newline)));
        if (!key.starts_with(section) || key.size() == section.size()) continue;
        key.erase(0, section.size());
        entries[std::move(key)] = newline == std::string_view::npos
                                      ? std::wstring()
                                      : Utf8ToWide(record->substr(newline + 1));
    }
    return entries;
}

}
