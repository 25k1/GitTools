#pragma once

#include "forge/Tracker.hpp"
#include "git/Git.hpp"

#include "ui/BackgroundTask.hpp"
#include "ui/Widgets.hpp"

#include <optional>
#include <string>
#include <vector>

class wxKeyEvent;
class wxTextCtrl;
class wxWindow;

namespace git_tools {

class IssuePicker {
public:
    IssuePicker(wxWindow* owner, wxTextCtrl* text, RepoContext repo);

    [[nodiscard]] MenuEntries Entries();

private:
    void OnChar(wxKeyEvent& event);
    void Begin(bool typed);
    void Pick(bool typed);

    wxWindow*                         owner_;
    wxTextCtrl*                       text_;
    RepoContext                       repo_;
    TrackerPtr                        tracker_;
    std::optional<std::vector<Issue>> issues_;
    bool                              loading_  = false;
    bool                              failed_   = false;
    long                              expectAt_ = -1;
    std::wstring                      expectText_;
    BackgroundTask                    task_;
};

}
