#include "util/System.hpp"

#include "platform/posix/Fd.hpp"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

namespace git_tools {

namespace {

thread_local int lastError = 0;

void WriteLine(int fd, const std::wstring& s) {
    WriteAll(fd, WideToUtf8(s) + "\n");
}

void RedirectToNull() {
    const int null = open("/dev/null", O_RDWR);
    if (null < 0) return;
    dup2(null, 0);
    dup2(null, 1);
    dup2(null, 2);
    if (null > 2) close(null);
}

}

std::wstring ExecutablePath() {
    char          buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf));
    return (n <= 0 || n >= static_cast<ssize_t>(sizeof(buf)))
               ? std::wstring()
               : Utf8ToWide(std::string_view(buf, static_cast<size_t>(n)));
}

std::wstring EnvironmentVariable(const wchar_t* name) {
    const char* value = std::getenv(WideToUtf8(name).c_str());
    return value ? Utf8ToWide(value) : std::wstring();
}

std::wstring CurrentDirectory() {
    std::string buf(256, '\0');
    while (!getcwd(buf.data(), buf.size())) {
        if (errno != ERANGE) return {};
        buf.resize(buf.size() * 2);
    }
    return Utf8ToWide(buf.c_str());
}

std::wstring FindOnPath(std::wstring_view name) {
    const std::string file = WideToUtf8(name);
    if (file.find('/') != std::string::npos) return std::wstring(name);
    const char* path = std::getenv("PATH");
    if (path == nullptr) return {};
    for (std::string_view rest = path; !rest.empty();) {
        const size_t           colon = rest.find(':');
        const std::string_view dir   = rest.substr(0, colon);
        rest.remove_prefix(colon == rest.npos ? rest.size() : colon + 1);
        if (dir.empty()) continue;
        const std::string candidate = std::string(dir) + '/' + file;
        struct stat       st {};
        if (stat(candidate.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
            access(candidate.c_str(), X_OK) == 0) {
            return Utf8ToWide(candidate);
        }
    }
    return {};
}

void EnterGitPrefix() {
    const char* prefix = std::getenv("GIT_PREFIX");
    if (prefix == nullptr) return;
    if (*prefix != '\0') chdir(prefix);
    unsetenv("GIT_PREFIX");
}

bool SpawnDetachedProcess(const std::wstring& cwd, const std::wstring& executable,
                          const std::vector<std::wstring>& args) {
    ArgvList          argv(executable, args);
    const std::string dir = WideToUtf8(cwd);

    Pipe status;
    if (!status.Open()) {
        lastError = errno;
        return false;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        lastError = errno;
        return false;
    }
    if (pid == 0) {
        setsid();
        const pid_t child = fork();
        if (child > 0) _exit(0);
        if (child == 0) {
            RedirectToNull();
            if (dir.empty() || chdir(dir.c_str()) == 0) {
                execvp(argv.file(), argv.get());
            }
        }
        ReportExecFailure(status.writeEnd.Get());
    }

    status.writeEnd.Reset();
    WaitChild(pid);
    const std::optional<int> error = ReadExecFailure(status.readEnd.Get());
    if (error) lastError = *error;
    return !error;
}

std::wstring LastSystemError() {
    return ErrorText(lastError);
}

std::optional<std::string> ReadStandardInput() {
    if (isatty(0)) return std::nullopt;
    std::string bytes;
    ReadAll(0, [&](std::string_view chunk) { bytes.append(chunk); });
    return bytes;
}

std::string ReadFileBytes(const std::wstring& path) {
    constexpr long kMaxBytes = 32L * 1024 * 1024;

    const UniqueFile file(std::fopen(WideToUtf8(path).c_str(), "rb"));
    if (!file) return {};

    std::string out;
    if (std::fseek(file.Get(), 0, SEEK_END) == 0) {
        const long size = std::ftell(file.Get());
        if (size > 0 && size <= kMaxBytes && std::fseek(file.Get(), 0, SEEK_SET) == 0) {
            out.resize(static_cast<size_t>(size));
            out.resize(std::fread(out.data(), 1, out.size(), file.Get()));
        }
    }

    if (out.starts_with("\xEF\xBB\xBF")) out.erase(0, 3);
    return out;
}

std::wstring WriteTempFile(std::string_view bytes) {
    const char* dir  = std::getenv("TMPDIR");
    std::string path = std::string(dir && *dir ? dir : "/tmp") + "/gittools-diff-XXXXXX";
    UniqueFd    fd(mkstemp(path.data()));
    if (!fd) {
        lastError = errno;
        return {};
    }
    const bool ok = WriteAll(fd.Get(), bytes);
    if (!ok) lastError = errno ? errno : EIO;
    fd.Reset();
    if (ok) return Utf8ToWide(path);
    unlink(path.c_str());
    return {};
}

bool WriteFileBytes(const std::wstring& path, std::string_view bytes) {
    const UniqueFd fd(
        open(WideToUtf8(path).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666));
    if (!fd) {
        lastError = errno;
        return false;
    }
    if (WriteAll(fd.Get(), bytes)) return true;
    lastError = errno ? errno : EIO;
    return false;
}

void RemoveFile(const std::wstring& path) {
    unlink(WideToUtf8(path).c_str());
}

void UseUtf8Console() {}

void ReleaseConsole() {}

void WriteOut(const std::wstring& s) {
    WriteLine(1, s);
}

void WriteErr(const std::wstring& s) {
    WriteLine(2, s);
}

}
