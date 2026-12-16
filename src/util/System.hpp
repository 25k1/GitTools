#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

inline constexpr wchar_t kNoExecutablePath[] =
    L"Failed to resolve the gittools executable path.";

std::wstring ExecutablePath();

std::wstring CurrentDirectory();

std::wstring EnvironmentVariable(const wchar_t* name);

std::wstring FindOnPath(std::wstring_view name);

void EnterGitPrefix();

bool SpawnDetachedProcess(const std::wstring& cwd, const std::wstring& executable,
                          const std::vector<std::wstring>& args);

std::wstring LastSystemError();

std::optional<std::string> ReadStandardInput();

std::string ReadFileBytes(const std::wstring& path);

std::wstring WriteTempFile(std::string_view bytes);

bool WriteFileBytes(const std::wstring& path, std::string_view bytes);

void RemoveFile(const std::wstring& path);

void UseUtf8Console();

void ReleaseConsole();

void WriteOut(const std::wstring& s);

void WriteErr(const std::wstring& s);

}
