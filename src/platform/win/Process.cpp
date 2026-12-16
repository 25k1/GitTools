#include "git/Process.hpp"

#include "platform/StdioPump.hpp"
#include "platform/win/CommandLine.hpp"
#include "platform/win/Handles.hpp"

#include <algorithm>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

namespace {

constexpr DWORD kPipeBufferSize = 1 << 16;

bool CreateChildPipe(PipeHandle& parentEnd, UniqueKernelHandle& childEnd,
                     bool childReads) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE readEnd    = nullptr;
    HANDLE writeEnd   = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, kPipeBufferSize)) return false;
    parentEnd.Reset(childReads ? writeEnd : readEnd);
    childEnd.Reset(childReads ? readEnd : writeEnd);
    return SetHandleInformation(parentEnd.Get(), HANDLE_FLAG_INHERIT, 0) != 0;
}

struct InheritList {
    std::vector<char>            buffer;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    HANDLE                       handles[3]{};

    ~InheritList() {
        if (list) DeleteProcThreadAttributeList(list);
    }

    bool Init(HANDLE in, HANDLE out, HANDLE err) {
        DWORD count = 0;
        for (HANDLE h : {in, out, err}) {
            if (h) handles[count++] = h;
        }
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        buffer.resize(size);
        auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size)) {
            return false;
        }
        list = attrs;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                         handles, count * sizeof(HANDLE), nullptr,
                                         nullptr) != 0;
    }
};

std::wstring EnvironmentBlock(const ProcessEnv& overrides) {
    const auto same = [](std::wstring_view a, std::wstring_view b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                    static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
    };
    std::vector<std::wstring> entries;
    if (LPWCH strings = GetEnvironmentStringsW()) {
        for (const wchar_t* p = strings; *p; p += wcslen(p) + 1) {
            const std::wstring_view entry(p);
            const size_t            eq   = entry.find(L'=', 1);
            const std::wstring_view name = entry.substr(0, eq);
            if (std::ranges::none_of(
                    overrides, [&](const auto& o) { return same(name, o.first); })) {
                entries.emplace_back(entry);
            }
        }
        FreeEnvironmentStringsW(strings);
    }
    for (const auto& [name, value] : overrides) entries.push_back(name + L"=" + value);
    std::ranges::sort(entries, [](const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    std::wstring block;
    for (const std::wstring& entry : entries) {
        block += entry;
        block += L'\0';
    }
    block += L'\0';
    return block;
}

}

void KillProcess(ProcessId process) {
    const HANDLE handle = reinterpret_cast<HANDLE>(process);
    if (!TerminateJobObject(handle, 1)) TerminateProcess(handle, 1);
}

ProcessResult RunProcess(const std::wstring&              executable,
                         const std::vector<std::wstring>& args, const std::wstring& cwd,
                         StdioMode stdio, ProcessCanceller* cancel,
                         const OutputSink& onStdout, const std::string* input,
                         const ProcessEnv* env) {
    ProcessResult result;

    const bool         capture = stdio == StdioMode::Capture;
    ParentPipes        parent;
    UniqueKernelHandle stdinEnd, stdoutEnd, stderrEnd;
    HANDLE             childStdin  = nullptr;
    HANDLE             childStdout = nullptr;
    HANDLE             childStderr = nullptr;

    if (capture) {
        if (!CreateChildPipe(parent.fromStdout, stdoutEnd, false) ||
            !CreateChildPipe(parent.fromStderr, stderrEnd, false) ||
            (input && !CreateChildPipe(parent.toStdin, stdinEnd, true))) {
            result.errorMessage = L"failed to create pipes: " +
                                  FormatLastError(GetLastError());
            return result;
        }
        childStdin  = stdinEnd.Get();
        childStdout = stdoutEnd.Get();
        childStderr = stderrEnd.Get();
    } else {
        childStdin  = GetStdHandle(STD_INPUT_HANDLE);
        childStdout = GetStdHandle(STD_OUTPUT_HANDLE);
        childStderr = GetStdHandle(STD_ERROR_HANDLE);
    }

    STARTUPINFOEXW six{};
    STARTUPINFOW&  si = six.StartupInfo;
    si.cb             = sizeof(si);
    si.dwFlags        = STARTF_USESTDHANDLES;
    si.hStdInput      = childStdin;
    si.hStdOutput     = childStdout;
    si.hStdError      = childStderr;

    PROCESS_INFORMATION pi{};

    std::wstring cmdLine = BuildCommandLine(executable, args);
    LPCWSTR      cwdPtr  = cwd.empty() ? nullptr : cwd.c_str();

    DWORD       flags = CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED;
    InheritList inherit;
    if (capture) {
        flags |= CREATE_NO_WINDOW;
        if (inherit.Init(childStdin, childStdout, childStderr)) {
            si.cb               = sizeof(six);
            six.lpAttributeList = inherit.list;
            flags |= EXTENDED_STARTUPINFO_PRESENT;
        }
    }

    std::wstring block = env ? EnvironmentBlock(*env) : std::wstring();
    BOOL ok = CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, TRUE, flags,
                             env ? block.data() : nullptr, cwdPtr, &si, &pi);

    if (!ok) {
        result.errorMessage = L"CreateProcess failed: " + FormatLastError(GetLastError());
        return result;
    }
    result.started = true;
    const UniqueKernelHandle process(pi.hProcess);
    const UniqueKernelHandle thread(pi.hThread);

    UniqueKernelHandle job(CreateJobObjectW(nullptr, nullptr));
    if (job && !AssignProcessToJobObject(job.Get(), process.Get())) job.Reset();
    ResumeThread(thread.Get());

    const HANDLE tree = job ? job.Get() : process.Get();
    if (cancel && !cancel->Attach(reinterpret_cast<ProcessId>(tree))) {
        KillProcess(reinterpret_cast<ProcessId>(tree));
    }

    if (capture) {
        stdinEnd.Reset();
        stdoutEnd.Reset();
        stderrEnd.Reset();
        PumpStdio(parent, input, result, onStdout);
    }
    WaitForSingleObject(process.Get(), INFINITE);

    if (cancel) cancel->Detach();

    DWORD exitCode = 0;
    GetExitCodeProcess(process.Get(), &exitCode);
    result.exitCode = static_cast<int>(exitCode);
    return result;
}

}
