#include "ui/ForgeForms.hpp"

#include "git/Config.hpp"
#include "util/Text.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/Widgets.hpp"

#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <algorithm>
#include <iterator>

namespace git_tools {

wxTextCtrl* AddFormField(FormDialog& dialog, const wchar_t* label,
                         const std::wstring& value) {
    auto* field = dialog.AddLabeled(label, [&value](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, value);
    });
    field->SetMinSize(wxSize(dialog.FromDIP(420), -1));
    return field;
}

wxTextCtrl* AddFormText(FormDialog& dialog, const wchar_t* label,
                        const std::wstring& value) {
    dialog.Add(dialog.NewLabel(label));
    auto* edit = new wxTextCtrl(&dialog, wxID_ANY, value, wxDefaultPosition,
                                dialog.FromDIP(wxSize(560, 220)), wxTE_MULTILINE);
    dialog.Add(edit, 1, true);
    return edit;
}

std::wstring FieldText(const wxTextCtrl* field) {
    return Trim(field->GetValue().ToStdWstring());
}

std::optional<std::wstring> AskComment(wxWindow* owner, const std::wstring& title) {
    FormDialog  dialog(owner, title);
    wxTextCtrl* edit = AddFormText(dialog, L"&Comment:", {});
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        if (!FieldText(edit).empty()) return true;
        ShowError(&dialog, title, L"Write a comment.");
        edit->SetFocus();
        return false;
    });
    if (!dialog.Run(edit)) return std::nullopt;
    return FieldText(edit);
}

void JumpToOffset(wxTextCtrl* text, const std::wstring& content,
                  const std::vector<size_t>& offsets, bool forward) {
    if (offsets.empty()) return;
    const size_t at = static_cast<size_t>(std::max(text->GetInsertionPoint(), 0L));
    std::optional<size_t> target;
    auto                  it = std::ranges::upper_bound(offsets, at);
    if (forward) {
        if (it != offsets.end()) target = *it;
    } else {
        if (it != offsets.begin() && *std::prev(it) == at) --it;
        if (it != offsets.begin()) target = *std::prev(it);
    }
    if (!target && ConfigGetBool(kWrapAroundKey, false)) {
        target = forward ? offsets.front() : offsets.back();
    }
    if (!target || *target > content.size()) {
        wxBell();
        return;
    }
    MoveCaret(text, static_cast<long>(*target));
    Announce(text, content.substr(*target, content.find(L'\n', *target) - *target));
}

}
