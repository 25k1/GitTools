#include "ui/ListView.hpp"

#include "ui/Columns.hpp"

#include <vector>

namespace git_tools {

namespace {

std::vector<VirtualList*>& OpenLists() {
    static std::vector<VirtualList*> lists;
    return lists;
}

}

void VirtualList::Register() {
    for (const ColumnDef& def : columns_->columns) widths_.push_back(FromDIP(def.width));
    ApplyColumnLayout();
    OpenLists().push_back(this);
}

VirtualList::~VirtualList() {
    std::erase(OpenLists(), this);
}

void VirtualList::OpenContextMenu(std::optional<wxPoint> at) {
    if (contextMenu_ && at) contextMenu_(*at);
}

void CheckList::OpenContextMenu(const wxPoint& at) {
    if (contextMenu_ && SelectedRow() >= 0) contextMenu_(at);
}

void ApplyColumnLayoutEverywhere() {
    for (VirtualList* list : OpenLists()) list->ApplyColumnLayout();
}

}
