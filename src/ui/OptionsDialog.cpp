#include "audio/Audio.hpp"
#include "git/Config.hpp"
#include "ui/Shell.hpp"

#include "ui/OptionsDialog.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/ColumnsDialog.hpp"
#include "ui/FormDialog.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <string>
#include <vector>

namespace git_tools {

namespace {

std::vector<AudioDevice> AudioDeviceChoices(size_t& selected) {
    const std::wstring       saved   = ConfigGet(kAudioDeviceKey);
    std::vector<AudioDevice> devices = ListAudioDevices();
    devices.insert(devices.begin(), AudioDevice{L"", L"Default device"});
    auto match = std::ranges::find(devices, saved, &AudioDevice::id);
    if (match == devices.end()) {
        devices.push_back(AudioDevice{saved, L"Unavailable device"});
        match = devices.end() - 1;
    }
    selected = static_cast<size_t>(match - devices.begin());
    return devices;
}

}

bool ShowOptionsDialog(wxWindow* owner) {
    FormDialog dialog(owner, L"Options");
    const auto spin = [](int value, int max) {
        return [value, max](wxWindow* parent) {
            return new wxSpinCtrl(parent, wxID_ANY, wxString(), wxDefaultPosition,
                                  wxDefaultSize, wxSP_ARROW_KEYS, 0, max, value);
        };
    };

    auto*              editor = dialog.AddLabeled(L"&Editor path:", [](wxWindow* parent) {
        return new wxTextCtrl(parent, wxID_ANY, ConfigGet(kEditorKey));
    });
    const std::wstring editorHelpText =
        L"Editor for Edit file: path, optionally followed by arguments. "
        L"Quote the path if it contains spaces. %1 is replaced by the file "
        L"path (appended if absent), %L by the line number. Notepad++ gets "
        L"-n<line> automatically.";
    auto* editorHelp = new wxStaticText(&dialog, wxID_ANY, editorHelpText);
    SetAccessibleDescription(editor, editorHelpText);
    dialog.AddRow(nullptr, editorHelp);
    auto* debounce  = dialog.AddLabeled(L"De&bounce for commit details (ms, 0 = off):",
                                        spin(DebounceMs(), kMaxDebounceMs), false);
    auto* statsWait = dialog.AddLabeled(L"Wait for line &counts when debounce is 0 (ms):",
                                        spin(StatsWaitMs(), kMaxStatsWaitMs), false);
    statsWait->Enable(debounce->GetValue() == 0);
    debounce->Bind(wxEVT_SPINCTRL, [debounce, statsWait](wxSpinEvent&) {
        statsWait->Enable(debounce->GetValue() == 0);
    });
    debounce->Bind(wxEVT_TEXT, [debounce, statsWait](wxCommandEvent& event) {
        event.Skip();
        statsWait->Enable(debounce->GetValue() == 0);
    });
    auto* wrap = dialog.AddLabeled(L"Diff viewer line &wrap (characters, 0 = off):",
                                   spin(LineWrapWidth(), kMaxLineWrap), false);

    auto* unloadFar   = dialog.AddCheck(L"&Unload commits far from view to save memory "
                                        L"(reloaded from git when needed)",
                                        ConfigGetBool(kUnloadFarCommitsKey, false));
    auto* diffMarkers = dialog.AddCheck(L"Show + and - &indicators in the diff viewer "
                                        L"(Ctrl+I)",
                                        ConfigGetBool(kDiffMarkersKey, true));
    auto* letterNav   = dialog.AddCheck(L"&Letters move between rows in rebase lists "
                                        L"(off: P, R, E, S, F and D set the action)",
                                        ConfigGetBool(kLetterNavKey, true));
    const bool diffViewerWas = DiffViewerInstalled();
    auto*      diffViewer    = dialog.AddCheck(L"Open git diff output in &gittools "
                                               L"(sets pager.diff in the global git config)",
                                               diffViewerWas);

    std::vector<ColumnLayout> layouts = LoadColumnLayouts();
    auto* columns = new wxButton(&dialog, wxID_ANY, L"Configure &columns...");
    columns->Bind(wxEVT_BUTTON, [&dialog, &layouts](wxCommandEvent&) {
        ShowColumnsDialog(&dialog, layouts);
    });
    dialog.Add(columns);

    size_t                         selectedDevice = 0;
    const std::vector<AudioDevice> devices        = AudioDeviceChoices(selectedDevice);
    auto* device = dialog.AddLabeled(L"Output &device:", [&](wxWindow* parent) {
        auto* choice = new wxChoice(parent, wxID_ANY);
        for (const AudioDevice& d : devices) choice->Append(d.name);
        choice->SetSelection(static_cast<int>(selectedDevice));
        return choice;
    });

    wxStaticText* volumeLabel = dialog.NewLabel(L"&Volume:");
    auto*         volume = new wxSlider(&dialog, wxID_ANY, SoundVolumePercent(), 0, 100,
                                        wxDefaultPosition, wxDefaultSize,
                                        wxSL_HORIZONTAL | wxSL_AUTOTICKS);
    volume->SetTickFreq(10);
    volume->SetPageSize(10);
    auto* volumeValue = new wxStaticText(
        &dialog, wxID_ANY, std::to_wstring(volume->GetValue()), wxDefaultPosition,
        wxSize(dialog.FromDIP(40), -1), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
    volume->Bind(wxEVT_SLIDER, [volume, volumeValue](wxCommandEvent&) {
        volumeValue->SetLabel(std::to_wstring(volume->GetValue()));
    });
    auto* volumeRow = new wxBoxSizer(wxHORIZONTAL);
    volumeRow->Add(volume, 1, wxALIGN_CENTER_VERTICAL);
    volumeRow->Add(volumeValue, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, dialog.Gap());
    dialog.AddRow(volumeLabel, volumeRow);

    editor->SetMinSize(wxSize(dialog.FromDIP(420), -1));
    editorHelp->Wrap(dialog.FromDIP(420));
    editor->SelectAll();

    if (!dialog.Run(editor)) return false;

    const int choice = device->GetSelection();
    ConfigSet(kEditorKey, editor->GetValue().ToStdWstring());
    ConfigSetInt(kSoundVolumeKey, volume->GetValue());
    ConfigSetBool(kUnloadFarCommitsKey, unloadFar->GetValue());
    ConfigSetBool(kDiffMarkersKey, diffMarkers->GetValue());
    ConfigSetBool(kLetterNavKey, letterNav->GetValue());
    ConfigSetInt(kDebounceKey, debounce->GetValue());
    ConfigSetInt(kStatsWaitKey, statsWait->GetValue());
    ConfigSetInt(kLineWrapKey, wrap->GetValue());
    SaveColumnLayouts(layouts);
    if (diffViewer->GetValue() != diffViewerWas &&
        !SetDiffViewer(diffViewer->GetValue())) {
        ShowError(owner, L"Options",
                  L"Failed to update pager.diff in the global git config.");
    }
    ConfigSet(kAudioDeviceKey, choice >= 0 && static_cast<size_t>(choice) < devices.size()
                                   ? devices[static_cast<size_t>(choice)].id
                                   : std::wstring());
    ResetEditorCache();
    CloseAudio();
    return true;
}

}
