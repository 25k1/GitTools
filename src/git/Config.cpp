#include "git/Config.hpp"

#include "git/Git.hpp"
#include "git/Parsers.hpp"
#include "util/System.hpp"

#include <algorithm>
#include <map>
#include <mutex>

namespace git_tools {

namespace {

constexpr std::wstring_view kSection = L"gittools.";

constexpr wchar_t kDiffPagerKey[] = L"pager.diff";

struct ConfigCache {
    std::mutex                           mu;
    std::map<std::wstring, std::wstring> entries;
};

std::map<std::wstring, std::wstring> LoadEntries() {
    const ProcessResult r = RunGit(
        {L"config", L"--global", L"-z", L"--get-regexp", L"^gittools\\."});
    return r.ok() ? ParseConfigSection(r.stdoutText, kSection)
                  : std::map<std::wstring, std::wstring>();
}

ConfigCache& Cache() {
    static ConfigCache cache{{}, LoadEntries()};
    return cache;
}

}

std::wstring ConfigGet(const std::wstring& key, const std::wstring& fallback) {
    ConfigCache&    cache = Cache();
    std::lock_guard lock(cache.mu);
    const auto      it = cache.entries.find(ToLower(key));
    return (it == cache.entries.end() || it->second.empty()) ? fallback : it->second;
}

bool ConfigGetBool(const std::wstring& key, bool fallback) {
    constexpr std::wstring_view kTrue[]  = {L"true", L"yes", L"on", L"1"};
    constexpr std::wstring_view kFalse[] = {L"false", L"no", L"off", L"0"};
    const std::wstring          v        = ToLower(ConfigGet(key));
    if (IsOneOf(v, kTrue)) return true;
    if (IsOneOf(v, kFalse)) return false;
    return fallback;
}

int ConfigGetInt(const std::wstring& key, int fallback) {
    long long value = 0;
    return ParseDigits(ConfigGet(key), value) && value <= 1000000
               ? static_cast<int>(value)
               : fallback;
}

bool ConfigSet(const std::wstring& key, const std::wstring& value) {
    ConfigCache&       cache = Cache();
    const std::wstring name  = ToLower(key);
    {
        std::lock_guard lock(cache.mu);
        const auto      it = cache.entries.find(name);
        if (it == cache.entries.end() ? value.empty() : it->second == value) return true;
    }
    if (!GlobalConfigSet(std::wstring(kSection) + key, value).ok()) return false;
    std::lock_guard lock(cache.mu);
    cache.entries[name] = value;
    return true;
}

bool ConfigSetBool(const std::wstring& key, bool value) {
    return ConfigSet(key, value ? L"true" : L"false");
}

bool ConfigSetInt(const std::wstring& key, int value) {
    return ConfigSet(key, std::to_wstring(value));
}

std::wstring GlobalConfigGet(const std::wstring& key) {
    return GitOutput({L"config", L"--global", L"--get", key});
}

ProcessResult GlobalConfigSet(const std::wstring& key, const std::wstring& value) {
    return RunGit({L"config", L"--global", key, value});
}

bool GlobalConfigUnset(const std::wstring& key) {
    return RunGit({L"config", L"--global", L"--unset", key}).ok();
}

std::wstring SelfCommand(std::wstring_view subcommand) {
    std::wstring exe = ExecutablePath();
    if (exe.empty()) return {};
    std::ranges::replace(exe, L'\\', L'/');
    return L"\"" + exe + L"\" " + std::wstring(subcommand);
}

bool IsSelfCommand(std::wstring_view command, std::wstring_view subcommand) {
    if (!command.starts_with(L'"')) return false;
    const size_t close = command.find(L'"', 1);
    if (close == std::wstring_view::npos) return false;
    const std::wstring_view rest = command.substr(close + 1);
    if (!rest.starts_with(L' ') || rest.substr(1) != subcommand) return false;
    const std::wstring_view path  = command.substr(1, close - 1);
    const size_t            slash = path.find_last_of(L"/\\");
    std::wstring name(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
    std::ranges::transform(name, name.begin(), [](wchar_t c) {
        return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    });
    return name == L"gittools" || name == L"gittools.exe";
}

bool DiffViewerInstalled() {
    const std::wstring command = SelfCommand(kDiffViewCommand);
    return !command.empty() && GlobalConfigGet(kDiffPagerKey) == command;
}

bool SetDiffViewer(bool enabled) {
    if (enabled) {
        const std::wstring command = SelfCommand(kDiffViewCommand);
        return !command.empty() && GlobalConfigSet(kDiffPagerKey, command).ok();
    }
    const std::wstring current = GlobalConfigGet(kDiffPagerKey);
    if (!IsSelfCommand(current, kDiffViewCommand)) return true;
    return GlobalConfigUnset(kDiffPagerKey);
}

}
