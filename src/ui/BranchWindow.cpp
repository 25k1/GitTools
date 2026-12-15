#include "ui/BranchWindow.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"

#include "ui/App.hpp"
#include "ui/Columns.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/panel.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

class BranchFrame : public ToolFrame {
public:
    explicit BranchFrame(BranchWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;

private:
    const Branch* SelectedBranch() const;
    std::wstring  BranchCell(long row, long column) const;
    MenuEntries   CheckoutEntries();
    MenuEntries   CopyEntries();
    void          CopyName();
    void          ShowBranches();
    void          Reload();
    void          OnCheckout();

    BranchWindowParams params_;
    VirtualList*       list_ = nullptr;
};

BranchFrame::BranchFrame(BranchWindowParams params)
    : ToolFrame(params.title, wxSize(960, 620), kBranchWindowKey),
      params_(std::move(params)) {
    AddLabel(L"&Branches");
    list_ = new VirtualList(
        Panel(), false, kBranchColumns,
        [this](long row, long column) { return BranchCell(row, column); });
    AddPane(list_, 70);
    FinishLayout(list_, 30);
    ShowBranches();

    list_->WhenActivated([this] { OnCheckout(); });
    list_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(list_, at, AppendGroup(CheckoutEntries(), CopyEntries()));
    });
    Finish(list_);
}

std::vector<MenuSection> BranchFrame::Menus() {
    return {
        {L"&File", FileMenu(CheckoutEntries())              },
        {L"&Edit", CopyEntries()                            },
        {L"&View", {{L"&Refresh\tF5", [this] { Reload(); }}}},
    };
}

const Branch* BranchFrame::SelectedBranch() const {
    return RowAt(params_.branches, list_->SelectedRow());
}

MenuEntries BranchFrame::CheckoutEntries() {
    const Branch* b = SelectedBranch();
    MenuEntries   entries{
          {L"&Checkout\tEnter", [this] { OnCheckout(); }, b && !b->isCurrent}
    };
    return ScopedTo(list_, std::move(entries));
}

MenuEntries BranchFrame::CopyEntries() {
    const bool  selected = SelectedBranch() != nullptr;
    MenuEntries entries{
        {L"Copy &name\tCtrl+C", [this] { CopyName(); }, selected}
    };
    return ScopedTo(list_, std::move(entries));
}

void BranchFrame::CopyName() {
    if (const Branch* b = SelectedBranch()) SetClipboardText(b->name);
}

std::wstring BranchFrame::BranchCell(long row, long column) const {
    const Branch* b = RowAt(params_.branches, row);
    if (!b) return {};
    switch (static_cast<BranchColumn>(column)) {
        case kBranchName:        return b->name;
        case kBranchState:       return b->isCurrent ? L"*" : L"";
        case kBranchUpstream:    return b->upstream;
        case kBranchSubject:     return b->subject;
        case kBranchColumnCount: break;
    }
    return {};
}

void BranchFrame::ShowBranches() {
    const std::vector<Branch>& branches = params_.branches;
    list_->ResetRows(branches.size());
    if (branches.empty()) return;

    const auto current = std::ranges::find_if(branches, &Branch::isCurrent);
    const long focus   = current == branches.end()
                             ? 0
                             : static_cast<long>(current - branches.begin());
    list_->SelectOnly(focus);
}

void BranchFrame::Reload() {
    GitResult<std::vector<Branch>> branches = LoadBranchList(params_.cwd);
    if (!branches) return;
    params_.branches = std::move(*branches);
    ShowBranches();
}

void BranchFrame::OnCheckout() {
    const Branch* b = SelectedBranch();
    if (!b || b->isCurrent) return;

    std::wstring target = b->name;
    if (const size_t slash = target.find(L'/');
        b->isRemote && slash != std::wstring::npos) {
        target.erase(0, slash + 1);
    }
    if (const GitResult<> checkout = CheckoutBranch(target, params_.cwd); !checkout) {
        ReportError(this, L"Checkout failed", checkout.error());
        return;
    }
    Reload();
}

}

int ShowBranchWindow(const BranchWindowParams& params) {
    (new BranchFrame(params))->Present();
    return 0;
}

}
