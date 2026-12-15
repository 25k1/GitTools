#pragma once

#include <wx/textctrl.h>

#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

class wxCheckBox;
class wxMenu;

namespace git_tools {

inline bool IsKey(const wxKeyEvent& event, int key, int modifiers = wxMOD_NONE) {
    return event.GetKeyCode() == key && event.GetModifiers() == modifiers;
}

void BindKey(wxWindow* window, int key, int modifiers, std::function<void()> action);

struct MenuEntry {
    const wchar_t*        text = nullptr;
    std::function<void()> action;
    bool                  enabled   = true;
    bool                  checkable = false;
    bool                  checked   = false;
    wxWindow*             scope     = nullptr;
};

using MenuEntries = std::vector<MenuEntry>;

inline const MenuEntry kMenuSeparator{};

inline MenuEntries AppendGroup(MenuEntries entries, const MenuEntries& group) {
    if (!entries.empty() && !group.empty()) entries.push_back(kMenuSeparator);
    entries.insert(entries.end(), group.begin(), group.end());
    return entries;
}

inline MenuEntries ScopedTo(wxWindow* scope, MenuEntries entries) {
    for (MenuEntry& entry : entries) entry.scope = scope;
    return entries;
}

struct Shortcut {
    int key       = 0;
    int modifiers = wxMOD_NONE;
};

[[nodiscard]] std::optional<Shortcut> ParseShortcut(const wchar_t* text);

[[nodiscard]] inline bool Matches(const wxKeyEvent& event, const Shortcut& shortcut) {
    return IsKey(event, shortcut.key, shortcut.modifiers);
}

[[nodiscard]] bool FocusWithin(const wxWindow* scope);

wxMenu* BuildMenu(std::span<const MenuEntry> entries, int firstId);

bool RunMenuEntry(std::span<const MenuEntry> entries, int index);

void ShowPopupMenu(wxWindow* owner, const wxPoint& at,
                   std::span<const MenuEntry> entries);

inline void ShowPopupMenu(wxWindow* owner, const wxPoint& at,
                          std::initializer_list<MenuEntry> entries) {
    ShowPopupMenu(owner, at, std::span(entries.begin(), entries.size()));
}

wxCheckBox* CreateCheckBox(wxWindow* parent, const wchar_t* label, bool value);

wxTextCtrl* CreateReadOnlyText(wxWindow* parent, long extraStyle = 0);

void DropNativeContextMenu(wxTextCtrl* edit);

void SetInitialFocus(wxWindow* control);

void SetReadOnlyText(wxTextCtrl* edit, const std::wstring& text);

void MoveCaret(wxTextCtrl* edit, long position);

std::pair<long, long> TextSelection(const wxTextCtrl* edit);

}
