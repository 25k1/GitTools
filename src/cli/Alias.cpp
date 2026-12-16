#include "cli/Alias.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "util/System.hpp"

#include <string>

namespace git_tools {

namespace {

struct AliasSpec {
    const wchar_t* name;
    const wchar_t* subcommand;
};

constexpr AliasSpec kAliases[] = {
    {L"pl", L"pull-log"},
    {L"lg", L"log"     },
    {L"br", L"branch"  },
    {L"ci", L"commit"  },
    {L"rb", L"rebase"  },
#if GITTOOLS_FORGE
    {L"pr", L"pr"      },
    {L"is", L"issues"  },
    {L"ck", L"checks"  },
#endif
};

std::wstring AliasKey(const AliasSpec& a) {
    return std::wstring(L"alias.") + a.name;
}

bool IsOurs(const std::wstring& value, const AliasSpec& a) {
    return value.starts_with(L'!') &&
           IsSelfCommand(std::wstring_view(value).substr(1), a.subcommand);
}

}

int RunInstallAlias() {
    bool ok        = true;
    bool installed = false;
    for (const AliasSpec& a : kAliases) {
        const std::wstring command = SelfCommand(a.subcommand);
        if (command.empty()) {
            WriteErr(kNoExecutablePath);
            return 1;
        }
        const std::wstring current = GlobalConfigGet(AliasKey(a));
        if (!current.empty() && !IsOurs(current, a)) {
            WriteErr(std::wstring(L"Skipped git ") + a.name + L": already set to " +
                     current);
            ok = false;
            continue;
        }
        if (const auto set = GlobalConfigSet(AliasKey(a), L"!" + command); !set) {
            WriteErr(set.error().message);
            ok = false;
            continue;
        }
        if (!installed) WriteOut(L"Installed git aliases (--global):");
        installed = true;
        WriteOut(std::wstring(L"  git ") + a.name + L"  ->  gittools " + a.subcommand);
    }
    if (installed) {
        WriteOut(L"");
        WriteOut(L"Remove with:  gittools uninstall-alias");
    }
    return ok ? 0 : 1;
}

int RunUninstallAlias() {
    bool removed = false;
    for (const AliasSpec& a : kAliases) {
        if (!IsOurs(GlobalConfigGet(AliasKey(a)), a)) continue;
        if (!GlobalConfigUnset(AliasKey(a))) {
            WriteErr(L"Could not remove git " + std::wstring(a.name));
            continue;
        }
        if (!removed) WriteOut(L"Removed git aliases:");
        removed = true;
        WriteOut(std::wstring(L"  ") + a.name);
    }
    if (!removed) WriteOut(L"No gittools aliases were installed.");
    return 0;
}

}
