#include "ui/MessageEditor.hpp"

#include "git/EditorFile.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include "ui/App.hpp"
#include "ui/FormDialog.hpp"
#include "ui/Widgets.hpp"

#include <wx/stattext.h>
#include <wx/textctrl.h>

namespace git_tools {

int EditMessageFile(const std::wstring& path) {
    const EditorFileKind kind    = KindOfEditorFile(path);
    const EditorMessage  message = SplitEditorMessage(Utf8ToWide(ReadFileBytes(path)),
                                                      CommentChar(CurrentDirectory()));
    return RunGui([&] {
        FormDialog dialog(nullptr, std::wstring(L"gittools - ") + EditorFileTitle(kind));
        dialog.Add(dialog.NewLabel(L"&Message:"));
        auto* text = new wxTextCtrl(&dialog, wxID_ANY, message.text, wxDefaultPosition,
                                    dialog.FromDIP(wxSize(620, 240)), wxTE_MULTILINE);
        dialog.Add(text, 1, true);
        if (!message.notes.empty()) {
            dialog.Add(dialog.NewLabel(L"&Git notes:"));
            auto* notes = CreateReadOnlyText(&dialog, wxTE_DONTWRAP | wxHSCROLL);
            SetReadOnlyText(notes, NativeLineEnds(message.notes));
            notes->SetMinSize(dialog.FromDIP(wxSize(620, 160)));
            dialog.Add(notes, 1, true);
        }
        dialog.AcceptOnCtrlEnter();
        if (!dialog.Run(text)) return 1;
        const std::wstring edited = NormalizeLF(text->GetValue().ToStdWstring());
        return WriteFileBytes(path,
                              WideToUtf8(TrimRight(std::wstring_view(edited)) + L"\n"))
                   ? 0
                   : 1;
    });
}

}
