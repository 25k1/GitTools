#pragma once

#include "forge/Auth.hpp"
#include "forge/Remote.hpp"

#include <optional>
#include <string>

class wxWindow;

namespace git_tools {

[[nodiscard]] std::optional<ForgeCredential> SignInToForge(wxWindow*           owner,
                                                           const ForgeTarget&  target,
                                                           const std::wstring& cwd);

[[nodiscard]] bool SwitchForgeAccount(wxWindow* owner, const ForgeTarget& target,
                                      const std::wstring& cwd);

}
