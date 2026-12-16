#include "ui/Shell.hpp"
#include "util/Text.hpp"

#include "ui/ChangeList.hpp"

#include "ui/App.hpp"
#include "ui/Columns.hpp"
#include "ui/DiffWindow.hpp"

#include <wx/window.h>

#include <utility>

namespace git_tools {

namespace {

std::wstring FormatCount(LineCount count, bool suppressed) {
    if (suppressed) return L"";
    if (count.IsBinary()) return L"bin";
    return count.Known() ? std::to_wstring(count.value) : std::wstring();
}

std::wstring ChangeName(const FileChange& fc) {
    return HasOldPath(fc.kind) && !fc.oldPath.empty() ? fc.oldPath + L" -> " + fc.path
                                                      : fc.path;
}

std::wstring ChangeCell(const FileChange& fc, long column) {
    switch (static_cast<ChangeColumn>(column)) {
        case kChangeName: return ChangeName(fc);
        case kChangeState:
            return fc.state.empty() ? std::wstring(1, fc.kindChar) : fc.state;
        case kChangeInsertions:
            return FormatCount(fc.insertions, fc.kind == FileChangeKind::Deleted);
        case kChangeDeletions:
            return FormatCount(fc.deletions, fc.kind == FileChangeKind::Added);
        case kChangeColumnCount: break;
    }
    return {};
}

}

ChangeList::ChangeList(wxWindow* parent, std::wstring workTree, DiffSource source)
    : VirtualList(parent, true, kChangeColumns,
                  [this](long row, long column) { return Cell(row, column); }),
      workTree_(std::move(workTree)),
      source_(std::move(source)) {
    WhenActivated([this] { OpenDiff(); });
    WhenContextMenu([this](const wxPoint& at) { ShowContextMenu(at); });
}

void ChangeList::SetChanges(std::vector<FileChange> changes) {
    changes_ = std::move(changes);
    ResetRows(changes_.size());
}

std::wstring ChangeList::Cell(long row, long column) const {
    const FileChange* fc = RowAt(changes_, row);
    return fc ? ChangeCell(*fc, column) : std::wstring();
}

MenuEntries ChangeList::FileEntries() {
    const std::wstring path      = SelectedFilePath();
    const bool         selected  = !SelectedChangeRows().empty();
    const bool         canReveal = PathExists(ParentDirectory(path));
    const bool         canEdit   = !FindEditor().empty() && PathExists(path);
    MenuEntries        entries{
               {L"&View diff\tEnter",   [this] { OpenDiff(); },           selected },
               {L"&Open file location", [this] { RevealSelectedFile(); }, canReveal},
               {L"&Edit file\tCtrl+E",  [this] { EditSelectedFile(); },   canEdit  },
    };
    return ScopedTo(this, std::move(entries));
}

MenuEntries ChangeList::EditEntries() {
    const bool  selected = !SelectedChangeRows().empty();
    MenuEntries entries{
        {L"Copy &path\tCtrl+C",                [this] { CopyPaths(false); }, selected         },
        {L"Copy file &location\tCtrl+Shift+C", [this] { CopyPaths(true); },  selected         },
        {L"Select &all\tCtrl+A",               [this] { SelectAllRows(); },  !changes_.empty()},
    };
    return ScopedTo(this, std::move(entries));
}

std::vector<size_t> ChangeList::SelectedChangeRows() const {
    std::vector<size_t> rows;
    for (long row : SelectedRows()) {
        if (RowWithin(row, changes_.size()) >= 0) {
            rows.push_back(static_cast<size_t>(row));
        }
    }
    return rows;
}

void ChangeList::OpenDiff() {
    const std::vector<size_t> rows = SelectedChangeRows();
    if (rows.empty() || !source_) return;
    std::optional<ChangesDiff> diff = source_(rows);
    if (!diff) return;

    DiffWindowParams p;
    p.title = L"Diff: " + (rows.size() == 1 ? changes_[rows.front()].path
                                            : std::to_wstring(rows.size()) + L" files");
    if (!diff->origin.empty()) p.title += L" - " + diff->origin;
    p.diffText = std::move(diff->text);
    p.load     = std::move(diff->load);
    p.workTree = workTree_;
    p.revision = std::move(diff->revision);
    p.review   = std::move(diff->review);
    ShowDiffWindow(wxGetTopLevelParent(this), p);
}

void ChangeList::RevealSelectedFile() {
    if (const std::wstring file = SelectedFilePath(); !file.empty()) {
        RevealFile(wxGetTopLevelParent(this), file);
    }
}

void ChangeList::EditSelectedFile() {
    EditFile(wxGetTopLevelParent(this), SelectedFilePath());
}

void ChangeList::CopyPaths(bool full) {
    std::vector<std::wstring> paths;
    for (size_t row : SelectedChangeRows()) {
        const std::wstring& path     = changes_[row].path;
        const std::wstring  location = full ? RepoFilePath(workTree_, path)
                                            : std::wstring();
        paths.push_back(location.empty() ? path : location);
    }
    if (!paths.empty()) SetClipboardText(Join(paths, L"\r\n"));
}

std::wstring ChangeList::SelectedFilePath() const {
    const std::vector<size_t> rows = SelectedChangeRows();
    return rows.empty() ? std::wstring()
                        : RepoFilePath(workTree_, changes_[rows.front()].path);
}

void ChangeList::ShowContextMenu(const wxPoint& at) {
    if (SelectedChangeRows().empty()) return;
    MenuEntries entries = AppendGroup(FileEntries(), EditEntries());
    if (extra_) entries = AppendGroup(std::move(entries), extra_());
    ShowPopupMenu(this, at, entries);
}

}
