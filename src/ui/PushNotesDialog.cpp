#include "ui/PushNotesDialog.hpp"

#include "git/Config.hpp"

#include "ui/App.hpp"
#include "ui/ForgeForms.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"

#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

namespace git_tools {

std::optional<PushNoteUpdate> AskPushNotes(wxWindow* owner, const PushNotes& notes) {
    const std::wstring title = L"Update Redmine issues";
    FormDialog         dialog(owner, title);
    dialog.Add(dialog.NewLabel(L"&Issues the pushed commits mention:"));
    auto* issues = new CheckList(&dialog, dialog.FromDIP(wxSize(460, 120)));
    for (const Issue& issue : notes.issues) {
        std::wstring row = L"#" + std::to_wstring(issue.number) + L" " + issue.title;
        if (!issue.status.empty()) row += L" (" + issue.status + L")";
        issues->AppendRow(row, true);
    }
    dialog.Add(issues, 1, true);
    wxTextCtrl* lead = AddFormText(
        dialog, L"&Note:",
        notes.branch.empty() ? std::wstring() : L"Pushed to " + notes.branch + L".");
    dialog.Add(
        dialog.NewLabel(L"Each note ends with the commits that mention the issue."));
    wxChoice* status = nullptr;
    if (!notes.statuses.empty()) {
        status = dialog.AddLabeled(
            L"&Status:", [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
        status->Append(L"Keep the status");
        for (const FieldChoice& choice : notes.statuses) status->Append(choice.name);
        status->SetSelection(0);
    }
    wxCheckBox* never = dialog.AddCheck(L"Do not &offer this after pushing", false);
    dialog.AcceptOnCtrlEnter();
    std::vector<std::int64_t> checked;
    dialog.CheckBeforeOk([&] {
        checked.clear();
        for (size_t row = 0; row < issues->RowCount() && row < notes.issues.size();
             ++row) {
            if (issues->IsRowChecked(static_cast<long>(row))) {
                checked.push_back(notes.issues[row].number);
            }
        }
        if (!checked.empty() || never->GetValue()) return true;
        ShowError(&dialog, title, L"Check the issues to update.");
        issues->SetFocus();
        return false;
    });
    const bool ok = dialog.Run(issues);
    if (never->GetValue()) (void)ConfigSetBool(kPushNoteKey, false);
    if (!ok || checked.empty()) return std::nullopt;
    PushNoteUpdate update;
    update.issues = std::move(checked);
    update.lead   = FieldText(lead);
    if (status && status->GetSelection() > 0) {
        update.status =
            notes.statuses[static_cast<size_t>(status->GetSelection()) - 1].id;
    }
    return update;
}

}
