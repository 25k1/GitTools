#include "ui/FilterDialog.hpp"

#include "util/Text.hpp"

#include "ui/App.hpp"
#include "ui/FormDialog.hpp"

#include <wx/checkbox.h>
#include <wx/datectrl.h>
#include <wx/textctrl.h>

#include <string>

namespace git_tools {

namespace {

constexpr wchar_t kTitle[]         = L"Filter";
constexpr int     kDefaultSpanDays = 30;

wxDateTime ParseDate(const std::wstring& text, const wxDateTime& fallback) {
    wxDateTime date;
    return !text.empty() && date.ParseISODate(text) ? date : fallback;
}

struct DateBound {
    wxCheckBox*       enabled = nullptr;
    wxDatePickerCtrl* picker  = nullptr;

    bool IsSet() const { return enabled->GetValue(); }

    std::wstring Value() const {
        return IsSet() ? picker->GetValue().FormatISODate().ToStdWstring()
                       : std::wstring();
    }
};

DateBound AddBound(FormDialog& dialog, const wchar_t* check, const wchar_t* label,
                   const std::wstring& value, const wxDateTime& fallback) {
    DateBound bound;
    bound.enabled = dialog.AddCheck(check, !value.empty());
    bound.picker  = dialog.AddLabeled(label, [&](wxWindow* parent) {
        return new wxDatePickerCtrl(parent, wxID_ANY, ParseDate(value, fallback),
                                     wxDefaultPosition, wxDefaultSize,
                                     wxDP_DROPDOWN | wxDP_SHOWCENTURY);
    });
    bound.picker->Enable(bound.IsSet());
    bound.enabled->Bind(wxEVT_CHECKBOX, [picker = bound.picker](wxCommandEvent& event) {
        picker->Enable(event.IsChecked());
    });
    return bound;
}

}

bool ShowFilterDialog(wxWindow* owner, LogFilter& filter) {
    FormDialog       dialog(owner, kTitle);
    const wxDateTime today = wxDateTime::Today();
    const auto       text  = [](const std::wstring& value) {
        return [&value](wxWindow* parent) {
            auto* edit = new wxTextCtrl(parent, wxID_ANY, value);
            edit->SetMinSize(wxSize(parent->FromDIP(260), -1));
            return edit;
        };
    };
    auto* message = dialog.AddLabeled(L"&Message contains:", text(filter.message));
    auto* author  = dialog.AddLabeled(L"&Author:", text(filter.author));

    const DateBound since = AddBound(dialog, L"Filter by &start date", L"Start date:",
                                     filter.since,
                                     today - wxDateSpan::Days(kDefaultSpanDays));
    const DateBound until = AddBound(dialog, L"Filter by &end date", L"End date:",
                                     filter.until, today);

    dialog.CheckBeforeOk([&] {
        if (!since.IsSet() || !until.IsSet() ||
            since.picker->GetValue() <= until.picker->GetValue()) {
            return true;
        }
        ShowError(&dialog, kTitle,
                  L"The start date must not be later than the end date.");
        since.picker->SetFocus();
        return false;
    });

    message->SelectAll();
    if (!dialog.Run(message)) return false;
    filter = {Trim(message->GetValue().ToStdWstring()),
              Trim(author->GetValue().ToStdWstring()), since.Value(), until.Value()};
    return true;
}

}
