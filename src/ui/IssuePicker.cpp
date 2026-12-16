#include "ui/IssuePicker.hpp"

#include "git/Config.hpp"
#include "util/Encoding.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/FormDialog.hpp"

#include <wx/listbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <cwctype>
#include <utility>

namespace git_tools {

namespace {

constexpr wchar_t kIssueCompleteKey[] = L"issuecomplete";

std::wstring ItemText(const Issue& issue) {
    return L"#" + std::to_wstring(issue.number) + L" " + issue.title +
           (issue.isPull ? L" (pull request)" : L"");
}

std::optional<std::int64_t> AskIssue(wxWindow* owner, const std::vector<Issue>& issues) {
    FormDialog  dialog(owner, L"Insert reference");
    wxTextCtrl* filter = dialog.AddLabeled(L"&Filter:", [](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, wxEmptyString);
    });
    filter->SetMinSize(wxSize(dialog.FromDIP(460), -1));
    dialog.Add(dialog.NewLabel(L"&Issues and pull requests:"));
    auto* list = new wxListBox(&dialog, wxID_ANY, wxDefaultPosition,
                               dialog.FromDIP(wxSize(460, 260)));
    dialog.Add(list, 1, true);

    std::vector<const Issue*> shown;
    const auto                refill = [&] {
        const std::wstring needle = ToLower(filter->GetValue().ToStdWstring());
        shown.clear();
        list->Clear();
        for (const Issue& issue : issues) {
            const std::wstring text = ItemText(issue);
            if (!needle.empty() && ToLower(text).find(needle) == std::wstring::npos)
                continue;
            shown.push_back(&issue);
            list->Append(text);
        }
        if (!shown.empty()) list->SetSelection(0);
    };
    refill();
    filter->Bind(wxEVT_TEXT, [&](wxCommandEvent&) { refill(); });
    list->Bind(wxEVT_LISTBOX_DCLICK, [&](wxCommandEvent&) { dialog.EndModal(wxID_OK); });
    dialog.CheckBeforeOk([&] {
        if (list->GetSelection() != wxNOT_FOUND) return true;
        wxBell();
        return false;
    });
    if (!dialog.Run(filter)) return std::nullopt;
    const int pick = list->GetSelection();
    if (pick == wxNOT_FOUND || static_cast<size_t>(pick) >= shown.size())
        return std::nullopt;
    return shown[static_cast<size_t>(pick)]->number;
}

}

IssuePicker::IssuePicker(wxWindow* owner, wxTextCtrl* text, RepoContext repo)
    : owner_(owner), text_(text), repo_(std::move(repo)), task_(owner) {
    text_->Bind(wxEVT_CHAR, [this](wxKeyEvent& event) { OnChar(event); });
}

MenuEntries IssuePicker::Entries() {
    return ScopedTo(text_,
                    {
                        {L"Insert issue &reference...\tCtrl+I", [this] { Begin(false); }},
    });
}

void IssuePicker::OnChar(wxKeyEvent& event) {
    event.Skip();
    if (event.GetUnicodeKey() != L'#' || failed_ ||
        !ConfigGetBool(kIssueCompleteKey, true)) {
        return;
    }
    const long         at   = text_->GetInsertionPoint();
    const std::wstring text = text_->GetRange(std::max(at - 1, 0L), at).ToStdWstring();
    if (!text.empty() && !std::iswspace(text.back()) && text.back() != L'(') return;
    text_->CallAfter([this] { Begin(true); });
}

void IssuePicker::Begin(bool typed) {
    if (issues_) {
        Pick(typed);
        return;
    }
    expectAt_   = text_->GetInsertionPoint();
    expectText_ = text_->GetValue().ToStdWstring();
    if (loading_) return;
    loading_ = true;
    task_.Run(
        [cwd = repo_.cwd](ProcessCanceller& cancel) -> GitResult<std::vector<Issue>> {
        GitResult<ForgeClient> client = ForgeClient::Connect(cwd, &cancel);
        if (!client) return std::unexpected(client.error());
        return ListIssues(*client, PullFilter::Open, &cancel, true);
    }, [this, typed](GitResult<std::vector<Issue>> issues) {
        loading_ = false;
        if (!issues) {
            failed_ = true;
            if (!typed) ReportError(owner_, L"Insert reference", issues.error());
            return;
        }
        issues_ = std::move(*issues);
        if (text_->GetInsertionPoint() == expectAt_ &&
            text_->GetValue().ToStdWstring() == expectText_) {
            Pick(typed);
        }
    });
}

void IssuePicker::Pick(bool typed) {
    if (issues_->empty()) {
        if (!typed) Announce(text_, L"There are no open issues or pull requests.");
        return;
    }
    const std::optional<std::int64_t> number = AskIssue(owner_, *issues_);
    text_->SetFocus();
    if (!number) return;
    text_->WriteText((typed ? L"" : L"#") + std::to_wstring(*number));
}

}
