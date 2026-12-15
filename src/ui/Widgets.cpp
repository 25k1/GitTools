#include "ui/Widgets.hpp"

#include <wx/accel.h>
#include <wx/checkbox.h>
#include <wx/event.h>
#include <wx/menu.h>
#include <wx/window.h>

#ifdef _WIN32
#include <wx/msw/wrapwin.h>

#include <richedit.h>
#endif

#include <algorithm>
#include <cwchar>
#include <memory>
#include <utility>

namespace git_tools {

void BindKey(wxWindow* window, int key, int modifiers, std::function<void()> action) {
    window->Bind(wxEVT_KEY_DOWN,
                 [key, modifiers, action = std::move(action)](wxKeyEvent& event) {
        if (IsKey(event, key, modifiers))
            action();
        else
            event.Skip();
    });
}

void SetInitialFocus(wxWindow* control) {
#ifdef _WIN32
    wxGetTopLevelParent(control)->WXSetPendingFocus(control);
#else
    control->SetFocus();
#endif
}

namespace {

constexpr int kPopupFirstId = wxID_HIGHEST + 2000;

}

std::optional<Shortcut> ParseShortcut(const wchar_t* text) {
    wxAcceleratorEntry accel;
    if (!text || !std::wcschr(text, L'\t') || !accel.FromString(text)) {
        return std::nullopt;
    }
    const int flags = accel.GetFlags();
    return Shortcut{accel.GetKeyCode(), ((flags & wxACCEL_CTRL) ? wxMOD_CONTROL : 0) |
                                            ((flags & wxACCEL_SHIFT) ? wxMOD_SHIFT : 0) |
                                            ((flags & wxACCEL_ALT) ? wxMOD_ALT : 0)};
}

bool FocusWithin(const wxWindow* scope) {
    for (const wxWindow* w = wxWindow::FindFocus(); w; w = w->GetParent()) {
        if (w == scope) return true;
        if (w->IsTopLevel()) break;
    }
    return false;
}

wxMenu* BuildMenu(std::span<const MenuEntry> entries, int firstId) {
    auto* menu = new wxMenu;
    for (const MenuEntry& entry : entries) {
        const int id = firstId++;
        if (!entry.text) {
            menu->AppendSeparator();
            continue;
        }
        if (entry.checkable) {
            menu->AppendCheckItem(id, entry.text);
            menu->Check(id, entry.checked);
        } else {
            menu->Append(id, entry.text);
        }
        menu->Enable(id, entry.enabled);
    }
    return menu;
}

bool RunMenuEntry(std::span<const MenuEntry> entries, int index) {
    if (index < 0 || static_cast<size_t>(index) >= entries.size() ||
        !entries[static_cast<size_t>(index)].action ||
        !entries[static_cast<size_t>(index)].enabled) {
        return false;
    }
    const std::function<void()> action = entries[static_cast<size_t>(index)].action;
    action();
    return true;
}

void ShowPopupMenu(wxWindow* owner, const wxPoint& at,
                   std::span<const MenuEntry> entries) {
    const std::unique_ptr<wxMenu> menu(BuildMenu(entries, kPopupFirstId));
    RunMenuEntry(entries,
                 owner->GetPopupMenuSelectionFromUser(*menu, at) - kPopupFirstId);
}

wxCheckBox* CreateCheckBox(wxWindow* parent, const wchar_t* label, bool value) {
    auto* box = new wxCheckBox(parent, wxID_ANY, label);
    box->SetValue(value);
    return box;
}

void DropNativeContextMenu(wxTextCtrl* edit) {
#ifdef _WIN32
    if (edit->IsRich()) {
        ::SendMessageW(static_cast<HWND>(edit->GetHWND()), EM_SETOLECALLBACK, 0, 0);
    }
#else
    (void)edit;
#endif
}

wxTextCtrl* CreateReadOnlyText(wxWindow* parent, long extraStyle) {
    auto* edit = new wxTextCtrl(
        parent, wxID_ANY, wxString(), wxDefaultPosition, wxDefaultSize,
        wxTE_MULTILINE | wxTE_READONLY | wxTE_NOHIDESEL | extraStyle);
    BindKey(edit, 'A', wxMOD_CONTROL, [edit] { edit->SelectAll(); });
    edit->Bind(wxEVT_SET_FOCUS, [edit](wxFocusEvent& event) {
        event.Skip();
        edit->CallAfter([edit] {
            const auto [from, to] = TextSelection(edit);
            if (from == 0 && to > 0 && to == edit->GetLastPosition()) {
                MoveCaret(edit, 0);
            }
        });
    });
    return edit;
}

void SetReadOnlyText(wxTextCtrl* edit, const std::wstring& text) {
    edit->ChangeValue(text);
    MoveCaret(edit, 0);
}

void MoveCaret(wxTextCtrl* edit, long position) {
    edit->SetInsertionPoint(position);
    edit->ShowPosition(position);
}

std::pair<long, long> TextSelection(const wxTextCtrl* edit) {
    long from = 0;
    long to   = 0;
    edit->GetSelection(&from, &to);
    const long last = edit->GetLastPosition();
    return {std::min(from, last), std::min(to, last)};
}

}
