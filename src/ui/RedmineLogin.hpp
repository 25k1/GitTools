#pragma once

#include "forge/Redmine.hpp"

#include <optional>
#include <string>

class wxWindow;

namespace git_tools {

[[nodiscard]] std::optional<ForgeCredential> SignInToRedmine(wxWindow*           owner,
                                                             const std::wstring& url,
                                                             const std::wstring& cwd);

[[nodiscard]] std::optional<RedmineLink> LinkRedmineProject(wxWindow*           owner,
                                                            const std::wstring& cwd);

}
