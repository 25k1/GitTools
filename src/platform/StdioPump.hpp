#pragma once

#include "git/Process.hpp"

#ifdef _WIN32
#include "platform/win/Handles.hpp"
#else
#include "platform/posix/Fd.hpp"
#endif

#include <string>
#include <thread>

namespace git_tools {

#ifdef _WIN32
using PipeHandle = UniqueKernelHandle;
#else
using PipeHandle = UniqueFd;
#endif

struct ParentPipes {
    PipeHandle toStdin;
    PipeHandle fromStdout;
    PipeHandle fromStderr;
};

inline void PumpStdio(ParentPipes& pipes, const std::string* input, ProcessResult& result,
                      const OutputSink& onStdout) {
    std::thread writer;
    if (input) {
        writer = std::thread([&pipes, input] {
            WriteAll(pipes.toStdin.Get(), *input);
            pipes.toStdin.Reset();
        });
    }
    std::thread errReader([&pipes, &result] {
        ReadAll(pipes.fromStderr.Get(), CollectOutput(result.stderrText));
    });
    ReadAll(pipes.fromStdout.Get(), CollectOutput(result.stdoutText, onStdout));
    errReader.join();
    if (writer.joinable()) writer.join();
}

}
