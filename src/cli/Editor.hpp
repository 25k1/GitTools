#pragma once

#include <string>

namespace git_tools {

int RunTodoCapture(int argc, wchar_t** argv);

int RunWriteTodo(int argc, wchar_t** argv);

int RunEditor(int argc, wchar_t** argv);

int RunInstallEditor();

int RunUninstallEditor();

}
