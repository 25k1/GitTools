#include "git/Process.hpp"

#include "platform/StdioPump.hpp"
#include "platform/posix/Fd.hpp"

#include <csignal>
#include <spawn.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

namespace {

void IgnoreBrokenPipes() {
    static const bool ignored = [] {
        std::signal(SIGPIPE, SIG_IGN);
        return true;
    }();
    (void)ignored;
}

class SpawnSetup {
public:
    SpawnSetup() {
        posix_spawn_file_actions_init(&actions_);
        posix_spawnattr_init(&attributes_);
    }
    ~SpawnSetup() {
        posix_spawn_file_actions_destroy(&actions_);
        posix_spawnattr_destroy(&attributes_);
    }
    SpawnSetup(const SpawnSetup&)            = delete;
    SpawnSetup& operator=(const SpawnSetup&) = delete;

    posix_spawn_file_actions_t* actions() { return &actions_; }
    posix_spawnattr_t*          attributes() { return &attributes_; }

private:
    posix_spawn_file_actions_t actions_;
    posix_spawnattr_t          attributes_;
};

int ExitCodeOf(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

std::vector<std::string> Environment(const ProcessEnv& overrides) {
    std::vector<std::string> names;
    std::vector<std::string> entries;
    for (const auto& [name, value] : overrides) {
        names.push_back(WideToUtf8(name));
        entries.push_back(names.back() + "=" + WideToUtf8(value));
    }
    for (char** p = environ; *p; ++p) {
        const std::string_view entry(*p);
        const std::string_view name = entry.substr(0, entry.find('='));
        if (std::ranges::find(names, name) == names.end()) entries.emplace_back(entry);
    }
    return entries;
}

}

void KillProcess(ProcessId process) {
    const pid_t pid = static_cast<pid_t>(process);
    if (kill(-pid, SIGKILL) != 0) kill(pid, SIGKILL);
}

ProcessResult RunProcess(const std::wstring&              executable,
                         const std::vector<std::wstring>& args, const std::wstring& cwd,
                         StdioMode stdio, ProcessCanceller* cancel,
                         const OutputSink& onStdout, const std::string* input,
                         const ProcessEnv* env) {
    ProcessResult result;
    IgnoreBrokenPipes();

    ArgvList          argv(executable, args);
    const std::string dir = WideToUtf8(cwd);

    const bool capture = stdio == StdioMode::Capture;
    Pipe       inPipe, outPipe, errPipe;
    if (capture && (!outPipe.Open() || !errPipe.Open() || (input && !inPipe.Open()))) {
        result.errorMessage = L"failed to create pipes: " + ErrorText(errno);
        return result;
    }

    SpawnSetup spawn;
    sigset_t   defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigdefault(spawn.attributes(), &defaults);
    short flags = POSIX_SPAWN_SETSIGDEF;
    if (!dir.empty()) posix_spawn_file_actions_addchdir_np(spawn.actions(), dir.c_str());
    if (capture) {
        flags |= POSIX_SPAWN_SETPGROUP;
        posix_spawnattr_setpgroup(spawn.attributes(), 0);
        if (input) {
            posix_spawn_file_actions_adddup2(spawn.actions(), inPipe.readEnd.Get(), 0);
        } else {
            posix_spawn_file_actions_addopen(spawn.actions(), 0, "/dev/null", O_RDONLY,
                                             0);
        }
        posix_spawn_file_actions_adddup2(spawn.actions(), outPipe.writeEnd.Get(), 1);
        posix_spawn_file_actions_adddup2(spawn.actions(), errPipe.writeEnd.Get(), 2);
    }
    posix_spawnattr_setflags(spawn.attributes(), flags);

    std::vector<std::string> envStrings;
    std::vector<char*>       envp;
    if (env) {
        envStrings = Environment(*env);
        for (std::string& entry : envStrings) envp.push_back(entry.data());
        envp.push_back(nullptr);
    }

    pid_t     pid   = 0;
    const int error = posix_spawnp(&pid, argv.file(), spawn.actions(), spawn.attributes(),
                                   argv.get(), env ? envp.data() : environ);
    if (error != 0) {
        result.errorMessage = L"failed to start " + executable + L": " + ErrorText(error);
        return result;
    }
    result.started = true;

    if (cancel && !cancel->Attach(pid)) KillProcess(pid);

    if (capture) {
        outPipe.writeEnd.Reset();
        errPipe.writeEnd.Reset();
        inPipe.readEnd.Reset();
        ParentPipes parent{std::move(inPipe.writeEnd), std::move(outPipe.readEnd),
                           std::move(errPipe.readEnd)};
        PumpStdio(parent, input, result, onStdout);
    }

    siginfo_t info{};
    while (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT) < 0 &&
           errno == EINTR) {
    }
    if (cancel) cancel->Detach();

    result.exitCode = ExitCodeOf(WaitChild(pid));
    return result;
}

}
