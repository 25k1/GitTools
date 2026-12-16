#include "ui/IssuePicker.hpp"

#include "forge/Redmine.hpp"
#include "git/Config.hpp"
#include "util/Encoding.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/FormDialog.hpp"

#include <wx/choice.h>
#include <wx/listbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <array>
#include <cwctype>
#include <utility>

namespace git_tools {

namespace {

constexpr wchar_t kIssueCompleteKey[] = L"issuecomplete";

struct KeywordInfo {
    const wchar_t* key;
    const wchar_t* keyword;
    const wchar_t* label;
};

constexpr std::array<KeywordInfo, 3> kKeywords = {
    {
     {L"none", L"", L"#N"},
     {L"refs", L"refs", L"refs #N"},
     {L"fixes", L"fixes", L"fixes #N"},
     }
};

const wchar_t* KeywordKey(TrackerKind kind) {
    return kind == TrackerKind::Redmine ? L"redminekeyword" : L"issuekeyword";
}

size_t LoadKeyword(TrackerKind kind) {
    const std::wstring key = ConfigGet(KeywordKey(kind),
                                       kind == TrackerKind::Redmine ? L"refs" : L"none");
    for (size_t i = 0; i < kKeywords.size(); ++i) {
        if (key == kKeywords[i].key) return i;
    }
    return 0;
}

struct Picked {
    std::int64_t number = 0;
    std::wstring keyword;
};

std::wstring ItemText(const Issue& issue) {
    return L"#" + std::to_wstring(issue.number) + L" " + issue.title +
           (issue.isPull ? L" (pull request)" : L"");
}

std::optional<Picked> AskIssue(wxWindow* owner, const std::vector<Issue>& issues,
                               TrackerKind kind) {
    FormDialog  dialog(owner, L"Insert reference");
    wxTextCtrl* filter = dialog.AddLabeled(L"&Filter:", [](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, wxEmptyString);
    });
    filter->SetMinSize(wxSize(dialog.FromDIP(460), -1));
    dialog.Add(dialog.NewLabel(
        kind == TrackerKind::Redmine ? L"&Issues:" : L"&Issues and pull requests:"));
    auto* list = new wxListBox(&dialog, wxID_ANY, wxDefaultPosition,
                               dialog.FromDIP(wxSize(460, 260)));
    dialog.Add(list, 1, true);
    auto* insertAs = dialog.AddLabeled(
        L"Insert &as:", [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
    for (const KeywordInfo& info : kKeywords) insertAs->Append(info.label);
    insertAs->SetSelection(static_cast<int>(LoadKeyword(kind)));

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
    const size_t keyword = static_cast<size_t>(std::max(insertAs->GetSelection(), 0));
    (void)ConfigSet(KeywordKey(kind), kKeywords[keyword].key);
    return Picked{shown[static_cast<size_t>(pick)]->number, kKeywords[keyword].keyword};
}

struct Loaded {
    TrackerPtr         tracker;
    std::vector<Issue> issues;
};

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
    task_.Run([cwd = repo_.cwd](ProcessCanceller& cancel) -> GitResult<Loaded> {
        GitResult<TrackerPtr> tracker = OpenTracker(cwd, &cancel);
        if (!tracker) return std::unexpected(tracker.error());
        GitResult<std::vector<Issue>> issues = (*tracker)->ListReferences(&cancel);
        if (!issues) return std::unexpected(issues.error());
        return Loaded{std::move(*tracker), std::move(*issues)};
    }, [this, typed](GitResult<Loaded> loaded) {
        loading_ = false;
        if (!loaded) {
            failed_ = true;
            if (!typed) ReportError(owner_, L"Insert reference", loaded.error());
            return;
        }
        tracker_ = std::move(loaded->tracker);
        issues_  = std::move(loaded->issues);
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
    const std::optional<Picked> picked = AskIssue(owner_, *issues_, tracker_->Kind());
    text_->SetFocus();
    if (!picked) return;
    const std::wstring reference = tracker_->Reference(picked->number, picked->keyword);
    const long         at        = text_->GetInsertionPoint();
    if (typed && at > 0 && text_->GetRange(at - 1, at) == L"#") {
        text_->Remove(at - 1, at);
    }
    text_->WriteText(reference);
}

}
