#pragma once

#include "ui/Widgets.hpp"

#include <wx/frame.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class wxGUIEventLoop;
class wxWindowDisabler;

namespace git_tools {

class BackgroundTask;

struct MenuSection {
    const wchar_t* title;
    MenuEntries    entries;
};

class MenuFrame : public wxFrame {
public:
    MenuFrame(wxWindow* parent, const std::wstring& title, const wxSize& size,
              const wchar_t* placementKey);
    ~MenuFrame() override;

    void Present();
    void RunModal();

    static void NotifyRepositoryChanged();

protected:
    MenuEntry   OptionsEntry();
    MenuEntries FileMenu(MenuEntries entries);

    void Track(BackgroundTask& task) { tasks_.push_back(&task); }

    void Finish(wxWindow* focus);

    virtual std::vector<MenuSection> Menus() = 0;
    virtual MenuEntries              WindowEntries();
    virtual const wchar_t*           CloseText() const { return L"&Close\tEsc"; }
    virtual void                     OnOptionsChanged() {}
    virtual void                     OnTasksCancelled() {}
    virtual void                     OnRepositoryChanged() {}

private:
    struct Command {
        std::optional<Shortcut> shortcut;
        wxWindow*               scope = nullptr;
    };

    static void BroadcastOptionsChanged();

    void BuildMenus();
    bool RestorePlacement();
    void SavePlacement() const;

    int         FindCommand(const wxKeyEvent& event) const;
    MenuEntries CurrentEntries();
    bool        RunCurrentEntry(int index);
    void        SyncMenus();
    void        EndModal();
    bool        TaskRunning() const;
    void        CancelTasks();

    std::vector<Command>              commands_;
    std::vector<BackgroundTask*>      tasks_;
    const wchar_t*                    placementKey_;
    bool                              placed_    = false;
    wxGUIEventLoop*                   modalLoop_ = nullptr;
    std::unique_ptr<wxWindowDisabler> disabler_;
};

}
