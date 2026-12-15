#include "git/Process.hpp"

#include "platform/posix/Fd.hpp"

#include <csignal>

#include <string>
#include <thread>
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

int ExitCodeOf(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

}

void KillProcess(ProcessId process) {
    const pid_t pid = static_cast<pid_t>(process);
    if (kill(-pid, SIGKILL) != 0) kill(pid, SIGKILL);
}

ProcessResult RunProcess(const std::wstring&              executable,
                         const std::vector<std::wstring>& args, const std::wstring& cwd,
                         StdioMode stdio, ProcessCanceller* cancel,
                         const OutputSink& onStdout, const std::string* input) {
    ProcessResult result;
    IgnoreBrokenPipes();

    ArgvList          argv(executable, args);
    const std::string dir = WideToUtf8(cwd);

    const bool capture = stdio == StdioMode::Capture;
    Pipe       inPipe, outPipe, errPipe, execPipe;
    if ((capture && (!outPipe.Open() || !errPipe.Open() || (input && !inPipe.Open()))) ||
        !execPipe.Open()) {
        result.errorMessage = L"failed to create pipes: " + ErrorText(errno);
        return result;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        result.errorMessage = L"fork failed: " + ErrorText(errno);
        return result;
    }
    if (pid == 0) {
        std::signal(SIGPIPE, SIG_DFL);
        if (capture) {
            setpgid(0, 0);
            const int in = input ? inPipe.readEnd.fd : open("/dev/null", O_RDONLY);
            dup2(in, 0);
            dup2(outPipe.writeEnd.fd, 1);
            dup2(errPipe.writeEnd.fd, 2);
        }
        if (!dir.empty() && chdir(dir.c_str()) != 0) {
            ReportExecFailure(execPipe.writeEnd.fd);
        }
        execvp(argv.file(), argv.get());
        ReportExecFailure(execPipe.writeEnd.fd);
    }

    if (capture) setpgid(pid, pid);
    execPipe.writeEnd.Close();
    int execError = 0;
    if (ReadExecFailure(execPipe.readEnd.fd, execError)) {
        WaitChild(pid);
        result.errorMessage = L"failed to start " + executable + L": " +
                              ErrorText(execError);
        return result;
    }
    result.started = true;

    if (cancel && !cancel->Attach(pid)) KillProcess(pid);

    if (capture) {
        outPipe.writeEnd.Close();
        errPipe.writeEnd.Close();
        inPipe.readEnd.Close();

        std::thread tIn;
        if (input) {
            tIn = std::thread([&] {
                WriteAll(inPipe.writeEnd.fd, *input);
                inPipe.writeEnd.Close();
            });
        }
        std::thread tErr(
            [&] { ReadAll(errPipe.readEnd.fd, CollectOutput(result.stderrText)); });
        ReadAll(outPipe.readEnd.fd, CollectOutput(result.stdoutText, onStdout));
        tErr.join();
        if (tIn.joinable()) tIn.join();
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
