#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace git_tools {

struct Commit {
    std::wstring fullSha;
    std::wstring shortSha;
    std::wstring author;
    std::wstring authorEmail;
    std::wstring date;
    std::wstring subject;
    bool         loading = false;
};

enum class FileChangeKind {
    Modified,
    Added,
    Deleted,
    Renamed,
    Copied,
    TypeChanged,
    Other,
};

inline FileChangeKind KindFromChar(wchar_t c) {
    switch (c) {
        case L'A': return FileChangeKind::Added;
        case L'D': return FileChangeKind::Deleted;
        case L'M': return FileChangeKind::Modified;
        case L'R': return FileChangeKind::Renamed;
        case L'C': return FileChangeKind::Copied;
        case L'T': return FileChangeKind::TypeChanged;
        default:   return FileChangeKind::Other;
    }
}

inline bool HasOldPath(FileChangeKind kind) {
    return kind == FileChangeKind::Renamed || kind == FileChangeKind::Copied;
}

struct LineCount {
    enum class State : std::uint8_t { Unknown, Known, Binary };

    State state = State::Unknown;
    int   value = 0;

    static constexpr LineCount Of(int count) { return {State::Known, count}; }
    static constexpr LineCount Binary() { return {State::Binary, 0}; }

    constexpr bool Known() const { return state == State::Known; }
    constexpr bool IsBinary() const { return state == State::Binary; }
    bool           operator==(const LineCount&) const = default;
};

struct FileChange {
    FileChangeKind kind     = FileChangeKind::Other;
    wchar_t        kindChar = L'?';
    std::wstring   state;
    std::wstring   path;
    std::wstring   oldPath;
    LineCount      insertions;
    LineCount      deletions;
};

struct CommitDetails {
    std::wstring            sha;
    std::wstring            message;
    std::vector<FileChange> changes;
};

enum class RefKind { Local, Remote, Tag };

struct RefInfo {
    RefKind      kind      = RefKind::Local;
    bool         isCurrent = false;
    std::wstring ref;
    std::wstring name;
    std::wstring upstream;
    std::wstring tracking;
    std::wstring subject;
    long long    date = 0;
    std::wstring sha;
};

struct RefList {
    std::vector<RefInfo>      refs;
    std::vector<std::wstring> remotes;
};

}
