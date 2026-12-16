#include "ui/PullReview.hpp"

#include "forge/Dates.hpp"
#include "forge/Markdown.hpp"
#include "git/Config.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/ForgeForms.hpp"
#include "ui/FormDialog.hpp"
#include "ui/MenuFrame.hpp"

#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <utility>

namespace git_tools {

namespace {

constexpr wchar_t kReviewDraftKey[] = L"reviewdraft";

std::wstring Plural(size_t n, const wchar_t* word) {
    return std::to_wstring(n) + L" " + word + (n == 1 ? L"" : L"s");
}

std::wstring SafeName(std::wstring_view text) {
    std::wstring out;
    for (wchar_t c : text) {
        out += std::iswalnum(c) || c == L'-' || c == L'_' || c == L'.' ? c : L'_';
    }
    return out;
}

std::vector<std::wstring> BodyLines(std::wstring_view body) {
    std::vector<std::wstring> lines;
    std::wstring              prose;
    const auto                flush = [&] {
        if (Trim(prose).empty()) {
            prose.clear();
            return;
        }
        for (const std::wstring& line : Split(CleanMarkdown(prose), L'\n')) {
            if (!Trim(line).empty()) lines.push_back(line);
        }
        prose.clear();
    };
    bool suggestion = false;
    for (std::wstring line : Split(body, L'\n')) {
        if (line.ends_with(L'\r')) line.pop_back();
        if (!suggestion && Trim(line) == L"```suggestion") {
            flush();
            lines.push_back(L"Suggested change:");
            suggestion = true;
        } else if (suggestion && Trim(line).starts_with(L"```")) {
            suggestion = false;
        } else if (suggestion) {
            lines.push_back(L"  " + line);
        } else {
            prose += line + L"\n";
        }
    }
    flush();
    if (lines.empty()) lines.emplace_back();
    return lines;
}

void AddBody(std::vector<std::wstring>& lines, const std::wstring& lead,
             std::wstring_view body) {
    const std::vector<std::wstring> text = BodyLines(body);
    lines.push_back(lead + text.front());
    for (size_t i = 1; i < text.size(); ++i) lines.push_back(L"  " + text[i]);
}

std::optional<std::wstring> AskBody(wxWindow* owner, const std::wstring& title,
                                    const std::wstring& initial) {
    FormDialog  dialog(owner, title);
    wxTextCtrl* edit = AddFormText(dialog, L"&Comment:", initial);
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        if (!FieldText(edit).empty()) return true;
        ShowError(&dialog, title, L"Write a comment.");
        edit->SetFocus();
        return false;
    });
    if (!dialog.Run(edit)) return std::nullopt;
    return FieldText(edit);
}

std::wstring Where(const std::wstring& path, int line) {
    return path + L" line " + std::to_wstring(line);
}

}

PullReview::PullReview(ForgeClient client, PullRequest pr, RepoContext repo)
    : client_(std::move(client)), pr_(std::move(pr)), repo_(std::move(repo)) {
    if (!repo_.gitDir.empty()) {
        const RemoteRepo& remote = client_.Target().repo;
        draftsPath_ = (std::filesystem::path(repo_.gitDir) / L"gittools" / L"reviews" /
                       (SafeName(remote.host + L"-" + remote.owner + L"-" + remote.name) +
                        L"-" + std::to_wstring(pr_.number) + L".json"))
                          .wstring();
        if (const std::optional<Json> json = ParseJson(ReadFileBytes(draftsPath_))) {
            drafts_ = ParseDrafts(*json);
        }
    }
}

void PullReview::Attach(wxWindow* window, std::function<void()> changed) {
    window_  = window;
    changed_ = std::move(changed);
    loader_  = std::make_unique<BackgroundTask>(window);
    task_    = std::make_unique<BackgroundTask>(window);
    Load();
}

void PullReview::Detach() {
    if (loader_) loader_->Cancel();
    if (task_) task_->Cancel();
    loader_.reset();
    task_.reset();
    changed_ = {};
    window_  = nullptr;
    loading_ = false;
}

std::vector<DiffNote> PullReview::Notes() const {
    std::vector<DiffNote> notes;
    for (const ReviewThread& thread : threads_) {
        DiffNote note;
        note.key     = L"t:" + thread.id;
        note.path    = thread.path;
        note.oldSide = thread.side == DiffSide::Old;
        note.line    = thread.line;
        for (size_t i = 0; i < thread.comments.size(); ++i) {
            const ReviewComment& comment = thread.comments[i];
            std::wstring         lead;
            if (i == 0 && (thread.resolved || thread.outdated)) {
                lead = thread.resolved && thread.outdated ? L"Resolved, outdated: "
                       : thread.resolved                  ? L"Resolved: "
                                                          : L"Outdated: ";
            }
            lead += (comment.author.empty() ? L"ghost" : comment.author) +
                    (comment.pending ? L" (pending)" : L"") + L", " +
                    FormatForgeTime(comment.created) + L": ";
            AddBody(note.lines, lead, comment.body);
        }
        notes.push_back(std::move(note));
    }
    for (size_t i = 0; i < drafts_.size(); ++i) {
        const DraftComment& draft = drafts_[i];
        DiffNote            note;
        note.key     = L"d:" + std::to_wstring(i);
        note.path    = draft.path;
        note.oldSide = draft.side == DiffSide::Old;
        note.line    = draft.line;
        AddBody(note.lines, L"Draft: ", draft.body);
        notes.push_back(std::move(note));
    }
    return notes;
}

std::wstring PullReview::Status() const {
    std::wstring status = loading_ ? L"loading review threads"
                          : error_ ? L"review threads failed to load"
                                   : Plural(threads_.size(), L"thread");
    if (!drafts_.empty()) status += L", " + Plural(drafts_.size(), L"draft");
    return status;
}

const ReviewThread* PullReview::Thread(const std::wstring& key) const {
    if (!key.starts_with(L"t:")) return nullptr;
    const auto it = std::ranges::find(threads_, key.substr(2), &ReviewThread::id);
    return it == threads_.end() ? nullptr : &*it;
}

std::optional<size_t> PullReview::Draft(const std::wstring& key) const {
    if (!key.starts_with(L"d:")) return std::nullopt;
    const std::optional<std::uint64_t> index = ParseUnsigned(key.substr(2));
    if (!index || *index >= drafts_.size()) return std::nullopt;
    return static_cast<size_t>(*index);
}

MenuEntries PullReview::Entries(const std::optional<DiffLineRef>& line,
                                const std::wstring&               note) {
    const ReviewThread*         thread  = Thread(note);
    const std::optional<size_t> draft   = Draft(note);
    const auto                  self    = shared_from_this();
    const bool                  ready   = window_ != nullptr;
    MenuEntries                 entries = {
        {L"&Comment on this line...\tCtrl+M",
         [self, line] {
        if (line) self->Comment(*line, false);
    }, ready && line.has_value()      },
        {L"&Suggest a change...\tCtrl+Shift+M",
         [self, line] {
        if (line) self->Comment(*line, true);
    }, ready && line && !line->oldSide},
    };
    if (thread) {
        entries.push_back({L"&Reply...\tCtrl+R", [self, note] {
            if (const ReviewThread* found = self->Thread(note)) self->Reply(*found);
        }, ready});
        if (CanResolveThreads(client_.Target().kind) && thread->canResolve) {
            entries.push_back(
                {thread->resolved ? L"&Unresolve thread" : L"Re&solve thread",
                 [self, note] {
                if (const ReviewThread* found = self->Thread(note)) {
                    self->Resolve(*found, !found->resolved);
                }
            }, ready});
        }
        const bool suggestion = std::ranges::any_of(thread->comments, [](const auto& c) {
            return FindSuggestion(c.body).has_value();
        });
        if (suggestion) {
            entries.push_back({L"&Apply suggestion", [self, note] {
                if (const ReviewThread* found = self->Thread(note)) self->Apply(*found);
            }, ready && !repo_.workTree.empty()});
        }
    }
    if (draft) {
        entries.push_back({L"&Edit draft...",
                           [self, index = *draft] { self->EditDraft(index); }, ready});
        entries.push_back({L"&Delete draft",
                           [self, index = *draft] { self->DeleteDraft(index); }, ready});
    }
    entries.push_back(kMenuSeparator);
    entries.push_back({L"Su&bmit review...\tCtrl+Shift+R", [self] {
        if (self->window_ && self->task_) self->Submit(self->window_, *self->task_, {});
    }, ready});
    entries.push_back({L"Discard all dra&fts", [self] { self->DiscardDrafts(); },
                       ready && !drafts_.empty()});
    entries.push_back({L"Re&load threads\tF5", [self] { self->Load(); }, ready});
    return entries;
}

void PullReview::Load() {
    if (!loader_) return;
    loading_ = true;
    error_.reset();
    Changed();
    loader_->Run([client = client_, number = pr_.number](ProcessCanceller& cancel) {
        return LoadReviewThreads(client, number, &cancel);
    }, [self = shared_from_this()](GitResult<std::vector<ReviewThread>> threads) {
        self->loading_ = false;
        if (threads) {
            self->threads_ = std::move(*threads);
        } else {
            self->error_ = threads.error();
            if (self->window_) Announce(self->window_, threads.error().message);
        }
        self->Changed();
    });
}

void PullReview::Changed() {
    if (changed_) changed_();
}

void PullReview::SaveDrafts() {
    if (draftsPath_.empty()) return;
    std::error_code ignored;
    if (drafts_.empty()) {
        std::filesystem::remove(draftsPath_, ignored);
        return;
    }
    std::filesystem::create_directories(std::filesystem::path(draftsPath_).parent_path(),
                                        ignored);
    if (!WriteFileBytes(draftsPath_, DumpJson(DraftsJson(drafts_))) && window_) {
        ShowError(window_, L"Review", L"Failed to save the draft comments.");
    }
}

void PullReview::Finish(GitResult<> result, const wchar_t* failure,
                        const std::wstring& success) {
    if (!result) {
        if (window_) ReportError(window_, failure, result.error());
        return;
    }
    if (window_) Announce(window_, success);
    Load();
}

void PullReview::Comment(const DiffLineRef& line, bool suggest) {
    if (!window_ || !task_) return;
    const std::wstring title = (suggest ? L"Suggest a change on " : L"Comment on ") +
                               Where(line.path, line.line);
    FormDialog  dialog(window_, title);
    wxTextCtrl* code  = suggest ? AddFormText(dialog, L"Suggested &code:", line.text)
                                : nullptr;
    wxTextCtrl* text  = AddFormText(dialog, L"&Comment:", {});
    wxCheckBox* later = dialog.AddCheck(
        L"&Add to my review, to send when the review is submitted",
        ConfigGetBool(kReviewDraftKey, true));
    dialog.AcceptOnCtrlEnter();
    dialog.CheckBeforeOk([&] {
        if (suggest || !FieldText(text).empty()) return true;
        ShowError(&dialog, title, L"Write a comment.");
        text->SetFocus();
        return false;
    });
    if (!dialog.Run(suggest ? code : text)) return;
    (void)ConfigSetBool(kReviewDraftKey, later->GetValue());
    DraftComment draft{
        line.path, line.oldSide ? DiffSide::Old : DiffSide::New, line.line,
        suggest ? SuggestionBody(FieldText(text), code->GetValue().ToStdWstring())
                : FieldText(text)};
    if (later->GetValue()) {
        drafts_.push_back(std::move(draft));
        SaveDrafts();
        Changed();
        Announce(window_,
                 L"Added to the review, " + Plural(drafts_.size(), L"draft") + L".");
        return;
    }
    task_->Run(
        [client = client_, number = pr_.number, sha = pr_.headSha,
         draft = std::move(draft)](ProcessCanceller& cancel) {
        return CommentOnLine(client, number, sha, draft, &cancel);
    },
        [self = shared_from_this()](GitResult<> sent) {
        self->Finish(std::move(sent), L"Comment failed", L"Comment added.");
    });
}

void PullReview::Reply(const ReviewThread& thread) {
    if (!window_ || !task_) return;
    const std::optional<std::wstring> body = AskBody(
        window_, L"Reply on " + Where(thread.path, thread.line), {});
    if (!body) return;
    task_->Run(
        [client = client_, number = pr_.number, sha = pr_.headSha, thread,
         body = *body](ProcessCanceller& cancel) {
        return ReplyToThread(client, number, sha, thread, body, &cancel);
    },
        [self = shared_from_this()](GitResult<> sent) {
        self->Finish(std::move(sent), L"Reply failed", L"Reply added.");
    });
}

void PullReview::Resolve(const ReviewThread& thread, bool resolved) {
    if (!task_) return;
    task_->Run([client = client_, thread, resolved](ProcessCanceller& cancel) {
        return SetThreadResolved(client, thread, resolved, &cancel);
    }, [self = shared_from_this(), resolved](GitResult<> done) {
        self->Finish(std::move(done), resolved ? L"Resolve failed" : L"Unresolve failed",
                     resolved ? L"Thread resolved." : L"Thread unresolved.");
    });
}

void PullReview::Apply(const ReviewThread& thread) {
    if (!window_) return;
    if (!AskYesNo(window_, L"Apply suggestion",
                  L"Replace " + Where(thread.path, thread.line) +
                      L" in the working tree with the suggested change?")) {
        return;
    }
    if (GitResult<> applied = ApplySuggestion(thread, pr_.headSha, repo_.workTree);
        !applied) {
        ReportError(window_, L"Apply suggestion", applied.error());
        return;
    }
    Announce(window_, L"Applied the suggestion to " + thread.path + L".");
    MenuFrame::NotifyRepositoryChanged();
}

void PullReview::EditDraft(size_t index) {
    if (!window_ || index >= drafts_.size()) return;
    const std::optional<std::wstring> body = AskBody(
        window_, L"Edit draft on " + Where(drafts_[index].path, drafts_[index].line),
        drafts_[index].body);
    if (!body || index >= drafts_.size()) return;
    drafts_[index].body = *body;
    SaveDrafts();
    Changed();
}

void PullReview::DeleteDraft(size_t index) {
    if (index >= drafts_.size()) return;
    drafts_.erase(drafts_.begin() + static_cast<std::ptrdiff_t>(index));
    SaveDrafts();
    Changed();
    if (window_) Announce(window_, L"Draft deleted.");
}

void PullReview::DiscardDrafts() {
    if (drafts_.empty() || !window_) return;
    if (!AskYesNo(window_, L"Discard drafts",
                  L"Discard " + Plural(drafts_.size(), L"draft comment") + L"?", true)) {
        return;
    }
    drafts_.clear();
    SaveDrafts();
    Changed();
}

void PullReview::Submit(wxWindow* owner, BackgroundTask& task,
                        std::function<void()> done) {
    const std::wstring title = L"Submit review on #" + std::to_wstring(pr_.number);
    FormDialog         dialog(owner, title);
    dialog.Add(dialog.NewLabel(drafts_.empty()
                                   ? std::wstring(L"There are no draft comments.").c_str()
                                   : (Plural(drafts_.size(), L"draft comment") +
                                      L" will be sent with the review.")
                                         .c_str()));
    auto* action = dialog.AddLabeled(
        L"&Action:", [](wxWindow* parent) { return new wxChoice(parent, wxID_ANY); });
    for (ReviewEvent event :
         {ReviewEvent::Comment, ReviewEvent::Approve, ReviewEvent::RequestChanges}) {
        action->Append(ReviewEventName(event));
    }
    action->SetSelection(0);
    wxTextCtrl* summary = AddFormText(dialog, L"&Summary:", {});
    dialog.AcceptOnCtrlEnter();
    const auto event = [&] {
        return static_cast<ReviewEvent>(std::max(action->GetSelection(), 0));
    };
    dialog.CheckBeforeOk([&] {
        const bool empty = FieldText(summary).empty();
        if (event() == ReviewEvent::Comment && empty && drafts_.empty()) {
            ShowError(&dialog, title, L"Write a summary or add draft comments first.");
        } else if (event() == ReviewEvent::RequestChanges && empty) {
            ShowError(&dialog, title, L"Say what should change in the summary.");
        } else {
            return true;
        }
        summary->SetFocus();
        return false;
    });
    if (!dialog.Run(action)) return;
    task.Run(
        [client = client_, number = pr_.number, sha = pr_.headSha, kind = event(),
         body = FieldText(summary), drafts = drafts_](ProcessCanceller& cancel) {
        return std::pair(SubmitReview(client, number, sha, kind, body, drafts, &cancel),
                         drafts);
    },
        [self = shared_from_this(), owner,
         done = std::move(done)](std::pair<GitResult<>, std::vector<DraftComment>> sent) {
        if (!sent.first) {
            ReportError(owner, L"Review failed", sent.first.error());
            return;
        }
        for (const DraftComment& draft : sent.second) {
            if (const auto it = std::ranges::find(self->drafts_, draft);
                it != self->drafts_.end()) {
                self->drafts_.erase(it);
            }
        }
        self->SaveDrafts();
        Announce(owner, L"Review submitted.");
        self->Load();
        self->Changed();
        if (done) done();
    });
}

}
