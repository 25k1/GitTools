#pragma once

#include <string>

namespace git_tools {

int RunRebase(int argc, wchar_t** argv);

int EditRebaseTodo(const std::wstring& path);

}
