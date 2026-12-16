#include "ui/RedmineLogin.hpp"

#include "forge/Forge.hpp"
#include "git/Git.hpp"
#include "util/Text.hpp"

#include "ui/App.hpp"
#include "ui/FormDialog.hpp"

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <vector>

namespace git_tools {

namespace {

wxTextCtrl* AddSecret(FormDialog& dialog, const wchar_t* label, bool password) {
    auto* field = dialog.AddLabeled(label, [password](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, wxString(), wxDefaultPosition,
                              wxDefaultSize, password ? wxTE_PASSWORD : 0);
    });
    field->SetMinSize(wxSize(dialog.FromDIP(360), -1));
    return field;
}

std::wstring Text(const wxTextCtrl* field) {
    return Trim(field->GetValue().ToStdWstring());
}

std::wstring ProjectInUrl(std::wstring_view text) {
    const size_t at = text.find(L"/projects/");
    if (at == text.npos) return {};
    std::wstring_view rest = text.substr(at + 10);
    return std::wstring(rest.substr(0, rest.find_first_of(L"/?#")));
}

}

std::optional<ForgeCredential> SignInToRedmine(wxWindow* owner, const std::wstring& url,
                                               const std::wstring& cwd) {
    const RemoteRepo   repo  = RedmineRepo(url);
    const std::wstring title = L"Sign in to " + repo.host;

    FormDialog dialog(owner, title);
    dialog.Add(dialog.NewLabel(
        (L"gittools needs your Redmine API key for " + repo.host +
         L". It is on the My account page; git's credential helper keeps it. A user name "
         L"and password are used once to fetch the key.")
            .c_str()));
    auto* method = dialog.AddLabeled(
        L"&Method:", [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
    method->Append(L"Paste the API key");
    method->Append(L"User name and password");
    method->SetSelection(0);
    wxTextCtrl* key      = AddSecret(dialog, L"API &key:", true);
    wxTextCtrl* user     = AddSecret(dialog, L"&User name:", false);
    wxTextCtrl* password = AddSecret(dialog, L"&Password:", true);
    auto*       page     = new wxButton(&dialog, wxID_ANY, L"Open the &account page");
    dialog.Add(page);
    const auto sync = [&] {
        const bool paste = method->GetSelection() == 0;
        key->Enable(paste);
        user->Enable(!paste);
        password->Enable(!paste);
    };
    sync();
    method->Bind(wxEVT_CHOICE, [&](wxCommandEvent&) { sync(); });
    page->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
        if (!wxLaunchDefaultBrowser(url + L"/my/account")) wxBell();
    });

    std::optional<ForgeCredential> signedIn;
    dialog.CheckBeforeOk([&] {
        const bool      paste = method->GetSelection() == 0;
        ForgeCredential tried = paste
                                    ? ForgeCredential{{}, Text(key), L"API key"}
                                    : ForgeCredential{Text(user),
                                                      password->GetValue().ToStdWstring(),
                                                      L"password"};
        if (tried.secret.empty() || (!paste && tried.user.empty())) {
            ShowError(
                &dialog, title,
                paste ? L"Paste the API key." : L"Enter the user name and password.");
            (paste ? key : user)->SetFocus();
            return false;
        }
        GitResult<RedmineUser> who;
        {
            wxBusyCursor busy;
            who = VerifyRedmineCredential(
                RedmineClient(url, tried, HttpProxyFor(url, cwd)), nullptr);
        }
        if (!who) {
            ReportError(&dialog, title, who.error());
            return false;
        }
        const std::wstring secret = paste ? tried.secret : who->key;
        if (secret.empty()) {
            ShowError(&dialog, title,
                      L"Redmine did not share the API key. Paste it from the My account "
                      L"page instead.");
            return false;
        }
        if (GitResult<> stored = StoreForgeCredential(repo, who->login, secret, cwd);
            !stored) {
            ReportError(&dialog, title, stored.error());
        }
        if (GitResult<> remembered = RememberForgeAccount(repo, who->login, cwd, false);
            !remembered) {
            ReportError(&dialog, title, remembered.error());
        }
        signedIn = ForgeCredential{who->login, secret, L"API key"};
        return true;
    });
    if (!dialog.Run(key)) return std::nullopt;
    return signedIn;
}

std::optional<RedmineLink> LinkRedmineProject(wxWindow* owner, const std::wstring& cwd) {
    constexpr wchar_t title[] = L"Link Redmine project";
    std::wstring      current = GitOutput({L"config", L"--get", kRedmineUrlKey}, cwd);
    const std::optional<std::wstring> entered = AskText(
        owner, title, L"Redmine &address:", current, [](const std::wstring& text) {
        return NormalizeRedmineUrl(text).empty() ? std::wstring(L"Enter an address.")
                                                 : std::wstring();
    });
    if (!entered) return std::nullopt;
    const std::wstring url    = NormalizeRedmineUrl(*entered);
    RedmineClient      client = RedmineClient::For(url, cwd);
    if (!client.HasCredential()) {
        if (std::optional<ForgeCredential> credential = SignInToRedmine(owner, url,
                                                                        cwd)) {
            client = client.WithCredential(std::move(*credential));
        }
    }
    GitResult<std::vector<RedmineProject>> projects;
    {
        wxBusyCursor busy;
        projects = ListRedmineProjects(client, nullptr);
    }
    if (!projects) {
        ReportError(owner, title, projects.error());
        return std::nullopt;
    }
    if (projects->empty()) {
        ShowError(owner, title,
                  L"The account sees no projects on " + client.Host() + L".");
        return std::nullopt;
    }
    RedmineLink        link{url, {}};
    const std::wstring wanted = ProjectInUrl(*entered);
    for (const RedmineProject& project : *projects) {
        if (!wanted.empty() && project.identifier == wanted) link.project = wanted;
    }
    if (link.project.empty()) {
        std::vector<std::wstring> options;
        for (const RedmineProject& project : *projects) {
            options.push_back((project.parent.empty() ? L"" : project.parent + L" / ") +
                              project.name + L" (" + project.identifier + L")");
        }
        const std::optional<size_t> pick = AskChoice(owner, title, L"&Project:", options);
        if (!pick) return std::nullopt;
        link.project = (*projects)[*pick].identifier;
    }
    if (GitResult<> saved = SaveRedmineLink(link, cwd); !saved) {
        ReportError(owner, title, saved.error());
        return std::nullopt;
    }
    return link;
}

}
