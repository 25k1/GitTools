#include "util/System.hpp"

#include "platform/win/CommandLine.hpp"
#include "platform/win/Handles.hpp"
#include "util/Encoding.hpp"

#include <iterator>

namespace git_tools {

namespace {

void WriteConsoleLine(DWORD stdHandle, const std::wstring& s) {
    HANDLE h = GetStdHandle(stdHandle);
    if (h == nullptr || h == INVALID_HANDLE_VALUE) return;
    const std::wstring line    = s + L"\r\n";
    DWORD              written = 0;
    DWORD              mode    = 0;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    } else {
        WriteAll(h, WideToUtf8(line));
    }
}

std::wstring EnvironmentVariable(const wchar_t* name) {
    std::wstring value;
    for (DWORD size = 0;;) {
        const DWORD needed = GetEnvironmentVariableW(name, value.data(), size);
        if (needed == 0) return {};
        if (needed < size) {
            value.resize(needed);
            return value;
        }
        size = needed;
        value.resize(size);
    }
}

}

std::wstring ExecutablePath() {
    wchar_t     buf[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return (n == 0 || n >= std::size(buf)) ? std::wstring() : std::wstring(buf, n);
}

std::wstring CurrentDirectory() {
    DWORD len = GetCurrentDirectoryW(0, nullptr);
    if (len == 0) return {};
    std::wstring out(len, L'\0');
    out.resize(GetCurrentDirectoryW(len, out.data()));
    return out;
}

std::wstring FindOnPath(std::wstring_view name) {
    const std::wstring path = EnvironmentVariable(L"PATH");
    if (path.empty()) return {};
    const std::wstring file(name);
    std::wstring       found;
    for (DWORD size = MAX_PATH;;) {
        found.resize(size);
        const DWORD n = SearchPathW(path.c_str(), file.c_str(), nullptr, size,
                                    found.data(), nullptr);
        if (n == 0) return {};
        if (n < size) {
            found.resize(n);
            return found;
        }
        size = n;
    }
}

void EnterGitPrefix() {
    constexpr wchar_t  kName[] = L"GIT_PREFIX";
    const std::wstring prefix  = EnvironmentVariable(kName);
    if (!prefix.empty()) SetCurrentDirectoryW(prefix.c_str());
    SetEnvironmentVariableW(kName, nullptr);
}

bool SpawnDetachedProcess(const std::wstring& cwd, const std::wstring& executable,
                          const std::vector<std::wstring>& args) {
    std::wstring cmdLine = BuildCommandLine(executable, args);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, FALSE,
                        DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr,
                        cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
        return false;
    }
    const UniqueKernelHandle process(pi.hProcess);
    const UniqueKernelHandle thread(pi.hThread);
    AllowSetForegroundWindow(pi.dwProcessId);
    return true;
}

std::wstring LastSystemError() {
    return FormatLastError(GetLastError());
}

std::optional<std::string> ReadStandardInput() {
    HANDLE in   = GetStdHandle(STD_INPUT_HANDLE);
    DWORD  mode = 0;
    if (in == nullptr || in == INVALID_HANDLE_VALUE || GetConsoleMode(in, &mode)) {
        return std::nullopt;
    }
    std::string bytes;
    ReadAll(in, [&](std::string_view chunk) { bytes.append(chunk); });
    return bytes;
}

std::string ReadFileBytes(const std::wstring& path) {
    constexpr LONGLONG kMaxBytes = 32LL * 1024 * 1024;

    const UniqueFileHandle file(
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return {};

    std::string   out;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file.Get(), &size) && size.QuadPart > 0 &&
        size.QuadPart <= kMaxBytes) {
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD      read = 0;
        const BOOL ok   = ReadFile(file.Get(), out.data(), static_cast<DWORD>(out.size()),
                                   &read, nullptr);
        out.resize(ok ? read : 0);
    }

    if (out.starts_with("\xEF\xBB\xBF")) out.erase(0, 3);
    return out;
}

std::wstring WriteTempFile(std::string_view bytes) {
    wchar_t     dir[MAX_PATH + 1];
    const DWORD n = GetTempPathW(static_cast<DWORD>(std::size(dir)), dir);
    if (n == 0 || n >= std::size(dir)) return {};
    wchar_t path[MAX_PATH];
    if (GetTempFileNameW(dir, L"gtd", 0, path) == 0) return {};

    UniqueFileHandle file(CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_TEMPORARY, nullptr));
    const bool       ok = file && WriteAll(file.Get(), bytes);
    file.Reset();
    if (!ok) {
        const DWORD error = GetLastError();
        DeleteFileW(path);
        SetLastError(error);
        return {};
    }
    return path;
}

bool WriteFileBytes(const std::wstring& path, std::string_view bytes) {
    UniqueFileHandle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    return file && WriteAll(file.Get(), bytes);
}

void RemoveFile(const std::wstring& path) {
    DeleteFileW(path.c_str());
}

void UseUtf8Console() {
    SetConsoleOutputCP(CP_UTF8);
}

void ReleaseConsole() {
    FreeConsole();
}

void WriteOut(const std::wstring& s) {
    WriteConsoleLine(STD_OUTPUT_HANDLE, s);
}

void WriteErr(const std::wstring& s) {
    WriteConsoleLine(STD_ERROR_HANDLE, s);
}

}
