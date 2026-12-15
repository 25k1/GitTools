#pragma once

#include "util/Encoding.hpp"
#include "util/UniqueHandle.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

struct FdTraits {
    using Handle = int;
    static Handle Invalid() noexcept { return -1; }
    static void   Close(Handle fd) noexcept { close(fd); }
};

struct FileTraits {
    using Handle = std::FILE*;
    static Handle Invalid() noexcept { return nullptr; }
    static void   Close(Handle file) noexcept { std::fclose(file); }
};

using UniqueFd   = UniqueHandle<FdTraits>;
using UniqueFile = UniqueHandle<FileTraits>;

struct Pipe {
    UniqueFd readEnd;
    UniqueFd writeEnd;

    bool Open() {
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0) return false;
        readEnd.Reset(fds[0]);
        writeEnd.Reset(fds[1]);
        return true;
    }
};

inline int WaitChild(pid_t pid) {
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return status;
}

inline bool WriteAll(int fd, std::string_view data) {
    for (size_t offset = 0; offset < data.size();) {
        const ssize_t n = write(fd, data.data() + offset, data.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        offset += static_cast<size_t>(n);
    }
    return true;
}

template <typename F>
void ReadAll(int fd, F&& consume) {
    char buf[65536];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        consume(std::string_view(buf, static_cast<size_t>(n)));
    }
}

inline std::wstring ErrorText(int code) {
    return Utf8ToWide(std::strerror(code));
}

class ArgvList {
public:
    ArgvList(const std::wstring& executable, const std::vector<std::wstring>& args) {
        store_.reserve(args.size() + 1);
        store_.push_back(WideToUtf8(executable));
        for (const std::wstring& a : args) store_.push_back(WideToUtf8(a));
        for (std::string& a : store_) argv_.push_back(a.data());
        argv_.push_back(nullptr);
    }

    const char*  file() const { return argv_.front(); }
    char* const* get() { return argv_.data(); }

private:
    std::vector<std::string> store_;
    std::vector<char*>       argv_;
};

[[noreturn]] inline void ReportExecFailure(int fd) {
    const int err = errno;
    (void)!write(fd, &err, sizeof(err));
    _exit(127);
}

inline std::optional<int> ReadExecFailure(int fd) {
    int     error = 0;
    ssize_t got   = 0;
    do {
        got = read(fd, &error, sizeof(error));
    } while (got < 0 && errno == EINTR);
    if (got != static_cast<ssize_t>(sizeof(error))) return std::nullopt;
    return error;
}

}
