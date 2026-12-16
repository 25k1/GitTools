#include "ui/ForgeLogin.hpp"

#include "forge/Forge.hpp"
#include "util/Text.hpp"

#include "ui/App.hpp"
#include "ui/FormDialog.hpp"

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <functional>
#include <vector>

namespace git_tools {

namespace {

struct LoginMethod {
    std::wstring                                 label;
    std::function<std::optional<std::wstring>()> token;
};

}

std::optional<ForgeCredential> SignInToForge(wxWindow* owner, const ForgeTarget& target,
                                             const std::wstring& cwd) {
    const RemoteRepo&  repo  = target.repo;
    const std::wstring title = L"Sign in to " + repo.host;
    const bool         hub   = target.kind == ForgeKind::GitHub;

    FormDialog dialog(owner, title);
    dialog.Add(dialog.NewLabel(
        (L"gittools needs an access token for " + repo.host +
         L". Create one on the token page, paste it below, and it is kept by git's "
         L"credential helper.")
            .c_str()));

    std::vector<LoginMethod> methods;
    wxTextCtrl*              field = nullptr;
    methods.push_back(
        {L"Paste an access token", [&field]() -> std::optional<std::wstring> {
        std::wstring token = Trim(field->GetValue().ToStdWstring());
        if (token.empty()) return std::nullopt;
        return token;
    }});
    if (hub) {
        if (std::optional<std::wstring> gh = GhToken(repo, ForgeAccount(repo, cwd))) {
            methods.push_back({L"Use the GitHub CLI (gh) login", [gh] { return gh; }});
        }
    } else if (std::optional<std::wstring> tea = TeaToken(repo)) {
        methods.push_back({L"Use the tea login", [tea] { return tea; }});
    }

    auto* method = dialog.AddLabeled(
        L"&Method:", [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
    for (const LoginMethod& m : methods) method->Append(m.label);
    method->SetSelection(0);
    field = dialog.AddLabeled(L"&Token:", [](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, wxString(), wxDefaultPosition,
                              wxDefaultSize, wxTE_PASSWORD);
    });
    field->SetMinSize(wxSize(dialog.FromDIP(360), -1));
    auto* page = new wxButton(&dialog, wxID_ANY, L"Open the token &page");
    dialog.Add(page);
    page->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
        if (!wxLaunchDefaultBrowser(TokenPageUrl(target.kind, repo))) wxBell();
    });
    method->Bind(wxEVT_CHOICE,
                 [&](wxCommandEvent&) { field->Enable(method->GetSelection() == 0); });

    std::optional<ForgeCredential> signedIn;
    dialog.CheckBeforeOk([&] {
        const int                         index = method->GetSelection();
        const std::optional<std::wstring> token =
            index < 0 ? std::nullopt : methods[static_cast<size_t>(index)].token();
        if (!token) {
            ShowError(&dialog, title, L"Paste an access token.");
            field->SetFocus();
            return false;
        }
        GitResult<std::wstring> login;
        {
            wxBusyCursor busy;
            login = VerifyForgeToken(target, *token, cwd, nullptr);
        }
        if (!login) {
            ReportError(&dialog, title, login.error());
            return false;
        }
        const std::vector<std::wstring> known = ForgeAccounts(repo);
        const bool                      other = !known.empty() && known.front() != *login;
        if (GitResult<> stored = StoreForgeCredential(repo, *login, *token, cwd);
            !stored) {
            ReportError(&dialog, title, stored.error());
        }
        if (GitResult<> remembered = RememberForgeAccount(repo, *login, cwd, other);
            !remembered) {
            ReportError(&dialog, title, remembered.error());
        }
        signedIn = ForgeCredential{*login, *token, L"sign in"};
        return true;
    });
    if (!dialog.Run(field)) return std::nullopt;
    return signedIn;
}

bool SwitchForgeAccount(wxWindow* owner, const ForgeTarget& target,
                        const std::wstring& cwd) {
    std::vector<std::wstring> accounts = ForgeAccounts(target.repo);
    const std::wstring        current  = ForgeAccount(target.repo, cwd);
    std::vector<std::wstring> options;
    for (const std::wstring& account : accounts) {
        options.push_back(account == current ? account + L" (current)" : account);
    }
    options.push_back(L"Sign in with another account...");
    const std::optional<size_t> choice = AskChoice(owner, L"Switch account", L"&Account:",
                                                   options);
    if (!choice) return false;
    if (*choice == accounts.size()) return SignInToForge(owner, target, cwd).has_value();
    if (GitResult<> r = RememberForgeAccount(target.repo, accounts[*choice], cwd, true);
        !r) {
        ReportError(owner, L"Switch account", r.error());
        return false;
    }
    return true;
}

}
