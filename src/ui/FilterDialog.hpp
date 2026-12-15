#pragma once

#include "git/Git.hpp"

class wxWindow;

namespace git_tools {

bool ShowFilterDialog(wxWindow* owner, LogFilter& filter);

}
