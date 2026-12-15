#include "git/Config.hpp"

#include "ui/FindDialog.hpp"

#include "ui/FormDialog.hpp"
#include "ui/Widgets.hpp"

#include <wx/checkbox.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

namespace git_tools {

namespace {

void Remember(bool& stored, bool value, const wchar_t* key) {
    if (value == stored) return;
    stored = value;
    ConfigSetBool(key, value);
}

}

bool ShowFindDialog(wxWindow* owner, FindParams& params) {
    FormDialog dialog(owner, L"Find");
    auto*      what       = dialog.AddLabeled(L"Find &what:", [&](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, params.what);
    });
    auto*      matchCase  = CreateCheckBox(&dialog, L"Match &case", params.matchCase);
    auto*      wrapAround = CreateCheckBox(&dialog, L"Wrap &around", params.wrapAround);

    auto* checks = new wxBoxSizer(wxHORIZONTAL);
    checks->Add(matchCase, 0, wxRIGHT, dialog.Gap());
    checks->Add(wrapAround);
    dialog.Add(checks);
    what->SetMinSize(wxSize(dialog.FromDIP(320), -1));
    what->SelectAll();

    if (!dialog.Run(what)) return false;

    std::wstring text = what->GetValue().ToStdWstring();
    if (text.empty()) return false;
    params.what = std::move(text);
    Remember(params.matchCase, matchCase->GetValue(), kMatchCaseKey);
    Remember(params.wrapAround, wrapAround->GetValue(), kWrapAroundKey);
    return true;
}

}
