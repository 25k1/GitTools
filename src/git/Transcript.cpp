#include "git/Transcript.hpp"

#include "util/Encoding.hpp"
#include "util/Guarded.hpp"
#include "util/Text.hpp"

namespace git_tools {

namespace {

constexpr size_t kMaxChars      = 200000;
constexpr size_t kMaxEntryChars = 8000;

struct Listener {
    unsigned long long    id = 0;
    std::function<void()> notify;
};

struct TranscriptState {
    std::wstring          text;
    std::wstring          status;
    unsigned long long    total = 0;
    std::vector<Listener> listeners;
    unsigned long long    nextListener = 0;
};

Guarded<TranscriptState>& State() {
    static Guarded<TranscriptState> state;
    return state;
}

template <typename F>
decltype(auto) Locked(F&& f) {
    return State().Locked(std::forward<F>(f));
}

void AppendNormalized(std::wstring& dst, std::wstring_view src) {
    dst += NormalizeCRLF(src.substr(0, kMaxEntryChars));
    if (src.size() > kMaxEntryChars) dst += L"\r\n... (output truncated)\r\n";
}

std::wstring DecodeHead(std::string_view bytes) {
    constexpr size_t kMaxUtf8Bytes = kMaxEntryChars * 4 + 1;
    return Utf8ToWide(bytes.substr(0, kMaxUtf8Bytes));
}

std::wstring CommandName(const std::vector<std::wstring>& args) {
    return args.empty() ? std::wstring(L"git") : L"git " + args.front();
}

void Publish(const std::wstring& entry, const std::wstring& status) {
    Locked([&](TranscriptState& s) {
        s.text += entry;
        s.total += entry.size();
        if (s.text.size() > kMaxChars) {
            const size_t cut = s.text.size() - kMaxChars;
            const size_t nl  = s.text.find(L'\n', cut);
            s.text.erase(0, nl == std::wstring::npos ? cut : nl + 1);
        }
        s.status = status;
        for (const Listener& listener : s.listeners) listener.notify();
    });
}

}

TranscriptListener::TranscriptListener(std::function<void()> notify)
    : id_(Locked([&](TranscriptState& s) {
          const unsigned long long id = ++s.nextListener;
          s.listeners.push_back({id, std::move(notify)});
          return id;
      })) {}

TranscriptListener::~TranscriptListener() {
    Locked([this](TranscriptState& s) {
        std::erase_if(s.listeners, [this](const Listener& l) { return l.id == id_; });
    });
}

void NoteGitStart(const std::vector<std::wstring>& args) {
    Publish(L"> git " + Join(args, L" ") + L"\r\n", CommandName(args) + L" - running");
}

void RecordGitRun(const std::vector<std::wstring>& args, const ProcessResult& result) {
    std::wstring entry;
    if (result.started) {
        AppendNormalized(entry, DecodeHead(result.stdoutText));
        AppendNormalized(entry, DecodeHead(result.stderrText));
    } else {
        AppendNormalized(entry, result.errorMessage);
    }
    if (!entry.ends_with(L"\r\n")) entry += L"\r\n";
    Publish(entry, CommandName(args) + (result.ok() ? L" - success" : L" - failed"));
}

void RecordGitCancelled(const std::vector<std::wstring>& args) {
    Publish(L"(cancelled)\r\n", CommandName(args) + L" - cancelled");
}

TranscriptChunk TranscriptSince(unsigned long long& cursor) {
    return Locked([&](TranscriptState& s) {
        TranscriptChunk          chunk;
        const unsigned long long base = s.total - s.text.size();
        if (cursor < base) {
            chunk.reset = true;
            chunk.text  = s.text;
        } else {
            chunk.text = s.text.substr(static_cast<size_t>(cursor - base));
        }
        cursor = s.total;
        return chunk;
    });
}

std::wstring TranscriptStatus() {
    return Locked([](TranscriptState& s) { return s.status; });
}

}
