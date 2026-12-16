#pragma once

#include "ui/FormDialog.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

class wxTextCtrl;

namespace git_tools {

wxTextCtrl* AddFormField(FormDialog& dialog, const wchar_t* label,
                         const std::wstring& value);

wxTextCtrl* AddFormText(FormDialog& dialog, const wchar_t* label,
                        const std::wstring& value);

[[nodiscard]] std::wstring FieldText(const wxTextCtrl* field);

[[nodiscard]] std::optional<std::wstring> AskComment(wxWindow*           owner,
                                                     const std::wstring& title);

void JumpToOffset(wxTextCtrl* text, const std::wstring& content,
                  const std::vector<size_t>& offsets, bool forward);

}
