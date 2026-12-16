#pragma once

#include "git/GitError.hpp"
#include "git/Process.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace git_tools {

inline constexpr wchar_t kEditorKey[]           = L"editor";
inline constexpr wchar_t kSoundVolumeKey[]      = L"soundvolume";
inline constexpr wchar_t kWrapAroundKey[]       = L"wraparound";
inline constexpr wchar_t kMatchCaseKey[]        = L"matchcase";
inline constexpr wchar_t kDebugOutputKey[]      = L"debug";
inline constexpr wchar_t kUnloadFarCommitsKey[] = L"unloadfarcommits";
inline constexpr wchar_t kAudioDeviceKey[]      = L"audiodevice";
inline constexpr wchar_t kDiffMarkersKey[]      = L"diffmarkers";
inline constexpr wchar_t kDebounceKey[]         = L"debounce";
inline constexpr wchar_t kLineWrapKey[]         = L"linewrap";
inline constexpr wchar_t kStatsWaitKey[]        = L"statswait";
inline constexpr wchar_t kBranchFilterKey[]     = L"branchfilter";
inline constexpr wchar_t kSwitchNewBranchKey[]  = L"switchnewbranch";
inline constexpr wchar_t kSignOffKey[]          = L"signoff";
inline constexpr wchar_t kCommitWindowKey[]     = L"commitwindow";
inline constexpr wchar_t kRebaseWindowKey[]     = L"rebasewindow";
inline constexpr wchar_t kConflictWindowKey[]   = L"conflictwindow";
inline constexpr wchar_t kLetterNavKey[]        = L"letternav";
inline constexpr wchar_t kRebaseAutosquashKey[] = L"rebaseautosquash";
inline constexpr wchar_t kRebaseAutostashKey[]  = L"rebaseautostash";
inline constexpr wchar_t kRebaseUpdateRefsKey[] = L"rebaseupdaterefs";
inline constexpr wchar_t kRebaseKeepBaseKey[]   = L"rebasekeepbase";
inline constexpr wchar_t kLogWindowKey[]        = L"logwindow";
inline constexpr wchar_t kBranchWindowKey[]     = L"branchwindow";
inline constexpr wchar_t kDiffWindowKey[]       = L"diffwindow";
inline constexpr wchar_t kDiffListWindowKey[]   = L"difflistwindow";
inline constexpr wchar_t kPullWindowKey[]       = L"pullwindow";
inline constexpr wchar_t kChecksWindowKey[]     = L"checkswindow";
inline constexpr wchar_t kIssueWindowKey[]      = L"issuewindow";

inline constexpr int kDefaultDebounceMs  = 250;
inline constexpr int kMaxDebounceMs      = 10000;
inline constexpr int kMaxLineWrap        = 10000;
inline constexpr int kDefaultStatsWaitMs = 1000;
inline constexpr int kMaxStatsWaitMs     = 10000;

inline constexpr wchar_t kDiffViewCommand[] = L"diff-view";

std::wstring ConfigGet(const std::wstring& key, const std::wstring& fallback = L"");

bool ConfigGetBool(const std::wstring& key, bool fallback);

int ConfigGetInt(const std::wstring& key, int fallback);

bool ConfigSet(const std::wstring& key, const std::wstring& value);

bool ConfigSetBool(const std::wstring& key, bool value);

bool ConfigSetInt(const std::wstring& key, int value);

std::wstring GlobalConfigGet(const std::wstring& key);

[[nodiscard]] GitResult<> GlobalConfigSet(const std::wstring& key,
                                          const std::wstring& value);

bool GlobalConfigUnset(const std::wstring& key);

std::wstring SelfCommand(std::wstring_view subcommand);

bool IsSelfCommand(std::wstring_view command, std::wstring_view subcommand);

bool DiffViewerInstalled();

bool SetDiffViewer(bool enabled);

inline int ConfigGetClamped(const std::wstring& key, int fallback, int max) {
    return std::clamp(ConfigGetInt(key, fallback), 0, max);
}

inline int SoundVolumePercent() {
    return ConfigGetClamped(kSoundVolumeKey, 50, 100);
}

inline int DebounceMs() {
    return ConfigGetClamped(kDebounceKey, kDefaultDebounceMs, kMaxDebounceMs);
}

inline int StatsWaitMs() {
    return ConfigGetClamped(kStatsWaitKey, kDefaultStatsWaitMs, kMaxStatsWaitMs);
}

inline int LineWrapWidth() {
    return ConfigGetClamped(kLineWrapKey, 0, kMaxLineWrap);
}

}
