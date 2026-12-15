#include "ui/FormDialog.hpp"

#include "ui/App.hpp"
#include "ui/Widgets.hpp"

#include <wx/checkbox.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <utility>

namespace git_tools {

FormDialog::FormDialog(wxWindow* owner, const wxString& title)
    : wxDialog(owner, wxID_ANY, title),
      gap_(FromDIP(8)),
      sizer_(new wxBoxSizer(wxVERTICAL)) {}

wxStaticText* FormDialog::NewLabel(const wchar_t* text) {
    return new wxStaticText(this, wxID_ANY, text);
}

wxFlexGridSizer* FormDialog::Grid() {
    if (!grid_) {
        grid_ = new wxFlexGridSizer(2, gap_ / 2, gap_);
        grid_->AddGrowableCol(1);
        sizer_->Add(grid_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap_);
    }
    return grid_;
}

void FormDialog::AddRow(wxStaticText* label, wxWindow* control, bool expand) {
    wxFlexGridSizer* grid = Grid();
    if (label) {
        grid->Add(label, 0, wxALIGN_CENTER_VERTICAL);
    } else {
        grid->AddSpacer(0);
    }
    grid->Add(control, expand ? 1 : 0,
              expand ? int{wxEXPAND} : int{wxALIGN_CENTER_VERTICAL});
}

void FormDialog::AddRow(wxStaticText* label, wxSizer* control) {
    wxFlexGridSizer* grid = Grid();
    grid->Add(label, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(control, 1, wxEXPAND);
}

wxCheckBox* FormDialog::AddCheck(const wchar_t* text, bool value) {
    wxCheckBox* box = CreateCheckBox(this, text, value);
    Add(box);
    return box;
}

void FormDialog::Add(wxWindow* item, int proportion, bool expand) {
    grid_ = nullptr;
    sizer_->Add(item, proportion, (expand ? wxEXPAND : 0) | wxLEFT | wxRIGHT | wxTOP,
                gap_);
}

void FormDialog::Add(wxSizer* item, int proportion, bool expand) {
    grid_ = nullptr;
    sizer_->Add(item, proportion, (expand ? wxEXPAND : 0) | wxLEFT | wxRIGHT | wxTOP,
                gap_);
}

void FormDialog::CheckBeforeOk(std::function<bool()> check) {
    Bind(wxEVT_BUTTON, [check = std::move(check)](wxCommandEvent& event) {
        if (check()) event.Skip();
    }, wxID_OK);
}

bool FormDialog::Run(wxWindow* focus) {
    sizer_->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, gap_);
    SetSizerAndFit(sizer_);
    CentreOnParent();
    if (focus) focus->SetFocus();
    return ShowModal() == wxID_OK;
}

std::optional<std::wstring> AskText(wxWindow* owner, const wchar_t* title,
                                    const wchar_t* label, const std::wstring& initial,
                                    const TextCheck& problem) {
    FormDialog dialog(owner, title);
    auto*      edit = dialog.AddLabeled(label, [&](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, initial);
    });
    edit->SetMinSize(wxSize(dialog.FromDIP(260), -1));
    edit->SelectAll();
    dialog.CheckBeforeOk([&] {
        const std::wstring error = problem(edit->GetValue().ToStdWstring());
        if (error.empty()) return true;
        ShowError(&dialog, title, error);
        edit->SetFocus();
        edit->SelectAll();
        return false;
    });
    if (!dialog.Run(edit)) return std::nullopt;
    return edit->GetValue().ToStdWstring();
}

}
