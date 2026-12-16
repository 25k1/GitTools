#pragma once

#include "git/Types.hpp"
#include "ui/DiffWindow.hpp"
#include "ui/ListView.hpp"
#include "ui/Widgets.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace git_tools {

struct ChangesDiff {
    std::wstring                origin;
    std::wstring                text;
    DiffLoad                    load;
    std::wstring                revision;
    std::shared_ptr<DiffReview> review{};
};

class ChangeList : public VirtualList {
public:
    using DiffSource =
        std::function<std::optional<ChangesDiff>(const std::vector<size_t>& rows)>;

    ChangeList(wxWindow* parent, std::wstring workTree, DiffSource source);

    const std::vector<FileChange>& Changes() const { return changes_; }
    void                           SetChanges(std::vector<FileChange> changes);

    MenuEntries FileEntries();
    MenuEntries EditEntries();

    std::vector<size_t> SelectedChangeRows() const;

    void WithContextEntries(std::function<MenuEntries()> extra) {
        extra_ = std::move(extra);
    }

private:
    std::wstring Cell(long row, long column) const;
    std::wstring SelectedFilePath() const;

    void OpenDiff();
    void RevealSelectedFile();
    void EditSelectedFile();
    void CopyPaths(bool full);
    void ShowContextMenu(const wxPoint& at);

    std::wstring                 workTree_;
    DiffSource                   source_;
    std::vector<FileChange>      changes_;
    std::function<MenuEntries()> extra_;
};

}
