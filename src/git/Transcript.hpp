#pragma once

#include "git/Process.hpp"

#include <functional>
#include <string>
#include <vector>

namespace git_tools {

struct TranscriptChunk {
    std::wstring text;
    bool         reset = false;
};

class TranscriptListener {
public:
    explicit TranscriptListener(std::function<void()> notify);
    ~TranscriptListener();

    TranscriptListener(const TranscriptListener&)            = delete;
    TranscriptListener& operator=(const TranscriptListener&) = delete;

private:
    unsigned long long id_;
};

void NoteGitStart(const std::vector<std::wstring>& args);

void RecordGitRun(const std::vector<std::wstring>& args, const ProcessResult& result);

TranscriptChunk TranscriptSince(unsigned long long& cursor);

void RecordGitCancelled(const std::vector<std::wstring>& args);

std::wstring TranscriptStatus();

}
