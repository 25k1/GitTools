#pragma once

#include <wx/dialog.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

class wxBoxSizer;
class wxCheckBox;
class wxFlexGridSizer;
class wxSizer;
class wxStaticText;
class wxTextCtrl;

namespace git_tools {

class FormDialog : public wxDialog {
public:
    FormDialog(wxWindow* owner, const wxString& title);

    [[nodiscard]] int Gap() const { return gap_; }

    wxStaticText* NewLabel(const wchar_t* text);

    void AddRow(wxStaticText* label, wxWindow* control, bool expand = true);
    void AddRow(wxStaticText* label, wxSizer* control);

    template <typename Make>
    auto* AddLabeled(const wchar_t* label, Make make, bool expand = true) {
        wxStaticText* caption = NewLabel(label);
        auto*         control = make(static_cast<wxWindow*>(this));
        AddRow(caption, control, expand);
        return control;
    }

    wxCheckBox* AddCheck(const wchar_t* text, bool value);

    void Add(wxWindow* item, int proportion = 0, bool expand = false);
    void Add(wxSizer* item, int proportion = 0, bool expand = false);

    void CheckBeforeOk(std::function<bool()> check);
    void AcceptOnCtrlEnter();

    [[nodiscard]] bool Run(wxWindow* focus);
    [[nodiscard]] bool Run(wxTextCtrl* field);

    void FocusAndSelect(wxTextCtrl* field);

private:
    wxFlexGridSizer* Grid();

    int              gap_;
    wxBoxSizer*      sizer_;
    wxFlexGridSizer* grid_ = nullptr;
};

using TextCheck = std::function<std::wstring(const std::wstring& text)>;

[[nodiscard]] std::optional<std::wstring> AskText(wxWindow* owner, const wchar_t* title,
                                                  const wchar_t*      label,
                                                  const std::wstring& initial,
                                                  const TextCheck&    problem);

[[nodiscard]] std::optional<std::wstring> AskMessage(wxWindow*           owner,
                                                     const std::wstring& title,
                                                     const wchar_t*      label,
                                                     const std::wstring& initial);

[[nodiscard]] std::optional<size_t> AskChoice(wxWindow* owner, const wchar_t* title,
                                              const wchar_t*                   label,
                                              const std::vector<std::wstring>& options);

}
