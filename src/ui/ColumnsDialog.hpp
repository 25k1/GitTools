#pragma once

#include "ui/Columns.hpp"

#include <vector>

class wxWindow;

namespace git_tools {

bool ShowColumnsDialog(wxWindow* owner, std::vector<ColumnLayout>& layouts);

}
