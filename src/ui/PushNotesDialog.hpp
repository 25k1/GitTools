#pragma once

#include "forge/PushNotes.hpp"

#include <optional>

class wxWindow;

namespace git_tools {

[[nodiscard]] std::optional<PushNoteUpdate> AskPushNotes(wxWindow*        owner,
                                                         const PushNotes& notes);

}
