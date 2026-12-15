#include "ui/MenuFrame.hpp"

#include "git/Config.hpp"
#include "util/Placement.hpp"

#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/ListView.hpp"
#include "ui/OptionsDialog.hpp"

#include <wx/evtloop.h>
#include <wx/menu.h>
#include <wx/utils.h>

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr int kFirstMenuId = wxID_HIGHEST + 1000;

std::vector<MenuFrame*>& OpenFrames() {
    static std::vector<MenuFrame*> frames;
    return frames;
}

class PlacementStore : public wxTopLevelWindow::GeometryStore {
public:
    PlacementStore() = default;
    explicit PlacementStore(const Placement& placement) : placement_(placement) {}

    bool SaveValue(const wxString& name, int value) override {
        if (name == kMaximized) {
            placement_.maximized = value != 0;
        } else if (int* field = Field(placement_, name)) {
            *field = value;
            ++saved_;
        }
        return true;
    }

    bool RestoreValue(const wxString& name, int* value) const override {
        if (name == kMaximized) {
            *value = placement_.maximized ? 1 : 0;
            return true;
        }
        const int* field = Field(placement_, name);
        if (!field) return false;
        *value = *field;
        return true;
    }

    std::optional<Placement> Saved() const {
        return saved_ == kFields && placement_.width > 0 && placement_.height > 0
                   ? std::optional(placement_)
                   : std::nullopt;
    }

private:
    static constexpr wchar_t kMaximized[] = L"Maximized";
    static constexpr int     kFields      = 4;

    template <typename P>
    static auto Field(P& p, const wxString& name) -> decltype(&p.x) {
        if (name == L"x") return &p.x;
        if (name == L"y") return &p.y;
        if (name == L"w") return &p.width;
        if (name == L"h") return &p.height;
        return nullptr;
    }

    Placement placement_;
    int       saved_ = 0;
};

}

MenuFrame::MenuFrame(wxWindow* parent, const std::wstring& title, const wxSize& size,
                     const wchar_t* placementKey)
    : wxFrame(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize,
              wxDEFAULT_FRAME_STYLE |
                  (parent ? wxFRAME_FLOAT_ON_PARENT | wxFRAME_NO_TASKBAR : 0)),
      placementKey_(placementKey) {
    SetSize(FromDIP(size));
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) {
        if (!RunCurrentEntry(event.GetId() - kFirstMenuId)) event.Skip();
    });
    Bind(wxEVT_MENU_OPEN, [this](wxMenuEvent& event) {
        event.Skip();
        if (!event.IsPopup()) SyncMenus();
    });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& event) {
        SavePlacement();
        EndModal();
        event.Skip();
    });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& event) {
        if (!RunCurrentEntry(FindCommand(event))) event.Skip();
    });
    Bind(wxEVT_ACCELERATOR_KEY, [](wxAcceleratorKeyEvent&) {});
    OpenFrames().push_back(this);
}

MenuFrame::~MenuFrame() {
    std::erase(OpenFrames(), this);
}

void MenuFrame::BroadcastOptionsChanged() {
    ApplyColumnLayoutEverywhere();
    for (MenuFrame* frame : std::vector<MenuFrame*>(OpenFrames())) {
        frame->OnOptionsChanged();
    }
}

void MenuFrame::NotifyRepositoryChanged() {
    for (MenuFrame* frame : std::vector<MenuFrame*>(OpenFrames())) {
        frame->OnRepositoryChanged();
    }
}

void MenuFrame::Finish(wxWindow* focus) {
    BuildMenus();
    placed_ = RestorePlacement();
    SetInitialFocus(focus);
}

bool MenuFrame::RestorePlacement() {
    const std::optional<Placement> saved = ParsePlacement(ConfigGet(placementKey_));
    return saved && RestoreToGeometry(PlacementStore(*saved));
}

void MenuFrame::SavePlacement() const {
    if (IsIconized()) return;
    PlacementStore store;
    if (!SaveGeometry(store)) return;
    if (const std::optional<Placement> placement = store.Saved()) {
        ConfigSet(placementKey_, FormatPlacement(*placement));
    }
}

void MenuFrame::Present() {
    if (placed_) {
        ShowInForeground(this);
    } else {
        ShowOnActiveDisplay(this);
    }
}

void MenuFrame::RunModal() {
    if (!placed_) CentreOnParent();
    wxGUIEventLoop loop;
    disabler_  = std::make_unique<wxWindowDisabler>(this);
    modalLoop_ = &loop;
    Show();
    loop.Run();
}

void MenuFrame::EndModal() {
    if (!modalLoop_) return;
    disabler_.reset();
    std::exchange(modalLoop_, nullptr)->Exit();
}

MenuEntry MenuFrame::OptionsEntry() {
    return {L"&Options...", [this] {
        if (ShowOptionsDialog(this)) BroadcastOptionsChanged();
    }};
}

MenuEntries MenuFrame::WindowEntries() {
    return {OptionsEntry()};
}

MenuEntries MenuFrame::FileMenu(MenuEntries entries) {
    if (!tasks_.empty()) {
        const MenuEntry cancel{L"Cancel o&peration", [this] { CancelTasks(); },
                               TaskRunning()};
        entries = AppendGroup(std::move(entries), {cancel});
    }
    const MenuEntry close{CloseText(), [this] { Close(); }};
    return AppendGroup(AppendGroup(std::move(entries), WindowEntries()), {close});
}

bool MenuFrame::TaskRunning() const {
    return std::ranges::any_of(tasks_, &BackgroundTask::Running);
}

void MenuFrame::CancelTasks() {
    for (BackgroundTask* task : tasks_) task->Cancel();
    OnTasksCancelled();
}

void MenuFrame::BuildMenus() {
    auto* bar = new wxMenuBar;
    commands_.clear();
    for (MenuSection& section : Menus()) {
        const int firstId = kFirstMenuId + static_cast<int>(commands_.size());
        bar->Append(BuildMenu(section.entries, firstId), section.title);
        for (const MenuEntry& entry : section.entries) {
            commands_.push_back({ParseShortcut(entry.text), entry.scope});
        }
    }
    SetMenuBar(bar);
}

int MenuFrame::FindCommand(const wxKeyEvent& event) const {
    int global = -1;
    for (size_t i = 0; i < commands_.size(); ++i) {
        const Command& command = commands_[i];
        if (!command.shortcut || !Matches(event, *command.shortcut)) continue;
        if (!command.scope) {
            if (global < 0) global = static_cast<int>(i);
        } else if (FocusWithin(command.scope)) {
            return static_cast<int>(i);
        }
    }
    return global;
}

MenuEntries MenuFrame::CurrentEntries() {
    MenuEntries current;
    for (MenuSection& section : Menus()) {
        std::ranges::move(section.entries, std::back_inserter(current));
    }
    return current;
}

bool MenuFrame::RunCurrentEntry(int index) {
    if (index < 0 || static_cast<size_t>(index) >= commands_.size()) return false;
    return RunMenuEntry(CurrentEntries(), index);
}

void MenuFrame::SyncMenus() {
    wxMenuBar* bar = GetMenuBar();
    if (!bar) return;
    int id = kFirstMenuId;
    for (const MenuEntry& entry : CurrentEntries()) {
        const int item = id++;
        if (!entry.text) continue;
        bar->Enable(item, entry.enabled);
        if (entry.checkable) bar->Check(item, entry.checked);
    }
}

}
