#pragma once

#include "git/Git.hpp"

#include "ui/BackgroundTask.hpp"
#include "ui/Widgets.hpp"

class wxTextCtrl;
class wxWindow;

namespace git_tools {

class RefOpener {
public:
    RefOpener(wxWindow* owner, RepoContext repo);

    [[nodiscard]] MenuEntries Entries(wxTextCtrl* text);

    void Open(wxTextCtrl* text, bool browser);

private:
    wxWindow*      owner_;
    RepoContext    repo_;
    BackgroundTask task_;
};

}
