#include "ui/ChecksWindow.hpp"

#include "audio/Audio.hpp"
#include "forge/Checks.hpp"
#include "forge/Dates.hpp"
#include "git/Config.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/Columns.hpp"
#include "ui/ForgeLogin.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/panel.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr int    kActivePollMs     = 15000;
constexpr int    kBackgroundPollMs = 60000;
constexpr int    kWaitPolls        = 8;
constexpr size_t kMaxLogChars      = 2'000'000;

struct Revision {
    std::wstring sha;
    std::wstring label;
    bool         pushed = true;
};

struct Loaded {
    std::optional<ForgeClient> client;
    std::optional<Revision>    revision;
    std::optional<GitError>    error;
    bool                       needsSignIn = false;
    std::vector<Check>         checks;
};

bool IsFullSha(std::wstring_view text) {
    return text.size() == 40 && std::ranges::all_of(text, [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
    });
}

GitResult<Revision> ResolveRevision(const std::wstring& rev, const std::wstring& label,
                                    const std::wstring& cwd) {
    if (rev.empty() || rev.starts_with(L'-')) {
        return std::unexpected(GitError{L"Name a commit, for example HEAD."});
    }
    Revision out;
    out.sha = GitOutput({L"rev-parse", L"--verify", L"--quiet", rev + L"^{commit}"}, cwd);
    if (out.sha.empty() && IsFullSha(rev)) {
        out.sha   = rev;
        out.label = (label.empty() ? std::wstring() : label + L" ") + L"(" +
                    rev.substr(0, 8) + L")";
        return out;
    }
    if (out.sha.empty()) {
        return std::unexpected(GitError{L"Unknown revision " + rev + L"."});
    }
    std::wstring name = rev;
    for (std::wstring_view prefix : {L"refs/heads/", L"refs/remotes/", L"refs/tags/"}) {
        if (name.starts_with(prefix)) name.erase(0, prefix.size());
    }
    if (rev == L"HEAD") {
        const std::wstring branch = GitOutput(
            {L"symbolic-ref", L"--quiet", L"--short", L"HEAD"}, cwd);
        if (!branch.empty()) name = branch;
    }
    out.label  = (label.empty() ? name : label) + L" (" + out.sha.substr(0, 8) + L")";
    out.pushed = !GitOutput({L"branch", L"-r", L"--contains", out.sha}, cwd).empty();
    return out;
}

std::wstring LogKey(const Check& check) {
    return std::to_wstring(check.id) + L":" + check.name;
}

void PlayStateSound(CheckState state) {
    switch (state) {
        case CheckState::Success: PlaySoundEffect(Sound::CheckPassed); break;
        case CheckState::Failure: PlaySoundEffect(Sound::CheckFailed); break;
        case CheckState::Pending:
        case CheckState::Running: PlaySoundEffect(Sound::CheckRunning); break;
        default:                  break;
    }
}

std::wstring LogNote(const CiLog& log) {
    std::wstring note;
    if (!log.errors.empty()) {
        note = L" The log has " + std::to_wstring(log.errors.size()) + L" error line" +
               (log.errors.size() == 1 ? L"." : L"s.");
    }
    if (log.truncated) note += L" Only the end of the long log is shown.";
    return note;
}

class ChecksFrame : public ToolFrame {
public:
    explicit ChecksFrame(ChecksWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;

private:
    const Check* Selected() const;
    std::wstring Cell(long row, long column) const;

    MenuEntries CheckEntries();
    MenuEntries CopyEntries();
    MenuEntries LogEntries();

    void Reload();
    void OnLoaded(Loaded loaded);
    void ShowChecks(const std::wstring& keep, size_t previousRows);
    void SchedulePoll();
    void OnActivated();
    void OnSelectionChanged();
    void LoadLog();
    void ShowLog(const std::wstring& key, CheckState state, const CiLog& log);
    void ClearLog(const std::wstring& key, CheckState state, const std::wstring& text);
    void Jump(const std::vector<size_t>& offsets, bool forward);
    void Control(CheckAction action);
    void OpenInBrowser();
    void Copy(bool link);
    void SignIn();
    void SwitchAccount();
    void Report(const std::wstring& text);

    ChecksWindowParams                    params_;
    std::optional<ForgeClient>            client_;
    std::optional<Revision>               revision_;
    std::vector<Check>                    checks_;
    CheckSummary                          summary_;
    bool                                  loaded_      = false;
    bool                                  askedSignIn_ = false;
    bool                                  waiting_     = false;
    int                                   waitPolls_   = 0;
    bool                                  quiet_       = false;
    std::chrono::steady_clock::time_point lastLoad_;
    std::map<std::wstring, CiLog>         logs_;
    std::wstring                          shownKey_;
    CheckState                            shownState_ = CheckState::None;
    CiLog                                 log_;
    VirtualList*                          list_    = nullptr;
    wxTextCtrl*                           logView_ = nullptr;
    wxTimer                               pollTimer_;
    wxTimer                               logTimer_;
    BackgroundTask                        loader_{this};
    BackgroundTask                        logTask_{this};
    BackgroundTask                        action_{this};
};

ChecksFrame::ChecksFrame(ChecksWindowParams params)
    : ToolFrame(L"gittools - checks - " + params.repo.root, wxSize(1000, 720),
                kChecksWindowKey),
      params_(std::move(params)) {
    AddLabel(L"&Checks");
    list_ = new VirtualList(Panel(), false, kCheckColumns,
                            [this](long row, long column) { return Cell(row, column); });
    AddPane(list_, 30);
    AddLabel(L"&Log");
    logView_ = CreateReadOnlyText(Panel(), wxTE_RICH2);
    AddPane(logView_, 52);
    FinishLayout(logView_, 18);
    PrepareAnnouncements(this);
    PrepareSounds({Sound::CheckPassed, Sound::CheckFailed, Sound::CheckRunning,
                   Sound::ChecksPassed, Sound::ChecksFailed});

    list_->WhenSelected([this] {
        if (const Check* check = Selected(); check && !quiet_)
            PlayStateSound(check->state);
        OnSelectionChanged();
    });
    list_->WhenActivated([this] { logView_->SetFocus(); });
    list_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(list_, at, AppendGroup(CheckEntries(), CopyEntries()));
    });
    pollTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Reload(); });
    logTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { LoadLog(); });
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
        event.Skip();
        if (event.GetActive()) OnActivated();
    });
    Track(logTask_);
    Track(action_);
    Finish(list_);
    SetStatusText(L"Loading checks...");
    Reload();
}

std::vector<MenuSection> ChecksFrame::Menus() {
    const bool ready = client_.has_value();
    return {
        {L"&File", FileMenu({
                       {L"&Sign in...", [this] { SignIn(); }, ready},
                       {L"S&witch account...", [this] { SwitchAccount(); }, ready},
                   })},
        {L"&Edit", CopyEntries()},
        {L"&Check", CheckEntries()},
        {L"&View",
         AppendGroup(LogEntries(), {{L"&Refresh\tF5", [this] { Reload(); }, ready}})},
    };
}

const Check* ChecksFrame::Selected() const {
    return RowAt(checks_, list_->SelectedRow());
}

std::wstring ChecksFrame::Cell(long row, long column) const {
    const Check* check = RowAt(checks_, row);
    if (!check) return {};
    switch (static_cast<CheckColumn>(column)) {
        case kCheckState:   return CheckStateText(check->state);
        case kCheckName:    return check->name;
        case kCheckSummary: return check->summary;
        case kCheckDuration:
            if (check->started <= 0) return {};
            if (check->completed > 0) {
                return FormatDuration(check->completed - check->started);
            }
            return CheckFinished(check->state)
                       ? L""
                       : FormatDuration(NowSeconds() - check->started);
        case kCheckStarted:     return FormatForgeTime(check->started);
        case kCheckColumnCount: break;
    }
    return {};
}

MenuEntries ChecksFrame::CheckEntries() {
    const Check* check   = Selected();
    const bool   control = check && client_ &&
                         CanControlCheck(client_->Target().kind, *check);
    const bool  done    = control && CheckFinished(check->state);
    MenuEntries entries = ScopedTo(
        list_,
        {
            {L"&View log\tEnter", [this] { logView_->SetFocus(); }, check != nullptr},
    });
    entries.insert(
        entries.end(),
        {
            {L"Re-run &failed jobs\tCtrl+R",
             [this] { Control(CheckAction::RerunFailed); },                                 done},
            {L"Re-run &all jobs\tCtrl+Shift+R",
             [this] { Control(CheckAction::RerunAll); },                                    done},
            {L"Re-run this &job",               [this] { Control(CheckAction::RerunJob); }, done},
            {L"&Cancel run...",                 [this] { Control(CheckAction::Cancel); },
             control && !CheckFinished(check->state)                                            },
            kMenuSeparator,
            {L"Open in &browser\tCtrl+Shift+B", [this] { OpenInBrowser(); },
             check && !check->url.empty()                                                       },
    });
    return entries;
}

MenuEntries ChecksFrame::CopyEntries() {
    const bool selected = Selected() != nullptr;
    return ScopedTo(
        list_, {
                   {L"&Copy name and state\tCtrl+C", [this] { Copy(false); }, selected},
                   {L"Copy &link\tCtrl+Shift+C",     [this] { Copy(true); },  selected},
    });
}

MenuEntries ChecksFrame::LogEntries() {
    const bool errors = !log_.errors.empty();
    const bool steps  = !log_.steps.empty();
    return ScopedTo(
        logView_,
        {
            {L"Next &error\tF8",               [this] { Jump(log_.errors, true); },  errors},
            {L"Previous e&rror\tShift+F8",     [this] { Jump(log_.errors, false); }, errors},
            {L"Next &step\tCtrl+F8",           [this] { Jump(log_.steps, true); },   steps },
            {L"Previous s&tep\tCtrl+Shift+F8", [this] { Jump(log_.steps, false); },
             steps                                                                         },
    });
}

void ChecksFrame::Report(const std::wstring& text) {
    SetStatusText(text);
    Announce(list_, text);
}

void ChecksFrame::Reload() {
    pollTimer_.Stop();
    lastLoad_ = std::chrono::steady_clock::now();
    loader_.Run(
        [client = client_, revision = revision_, cwd = params_.repo.cwd,
         rev = params_.rev, label = params_.label,
         askSignIn = !askedSignIn_](ProcessCanceller& cancel) {
        Loaded out;
        if (revision) {
            out.revision = *revision;
        } else if (GitResult<Revision> resolved = ResolveRevision(rev, label, cwd)) {
            out.revision = std::move(*resolved);
        } else {
            out.error = resolved.error();
            return out;
        }
        if (client) {
            out.client = *client;
        } else if (GitResult<ForgeClient> connected = ForgeClient::Connect(cwd,
                                                                           &cancel)) {
            out.client = std::move(*connected);
        } else {
            out.error = connected.error();
            return out;
        }
        if (!out.client->HasCredential() && askSignIn) {
            out.needsSignIn = true;
            return out;
        }
        GitResult<std::vector<Check>> checks = LoadChecks(*out.client, out.revision->sha,
                                                          &cancel);
        if (!checks) {
            out.error = checks.error();
            return out;
        }
        out.checks = std::move(*checks);
        return out;
    },
        [this](Loaded loaded) { OnLoaded(std::move(loaded)); });
}

void ChecksFrame::OnLoaded(Loaded loaded) {
    const bool firstConnect = !client_ && loaded.client;
    if (loaded.client) client_ = std::move(loaded.client);
    if (loaded.revision && !revision_) revision_ = std::move(loaded.revision);
    if (loaded.needsSignIn) {
        askedSignIn_ = true;
        if (std::optional<ForgeCredential> credential = SignInToForge(
                this, client_->Target(), params_.repo.cwd)) {
            client_ = client_->WithCredential(std::move(*credential));
        }
        Reload();
        return;
    }
    if (loaded.error) {
        if (!client_ || !revision_) {
            ReportError(this, L"Checks", *loaded.error);
            Close();
            return;
        }
        SetStatusText(L"Loading failed. Press F5 to try again.");
        if (!loaded_) {
            ClearLog({}, CheckState::None, loaded.error->message);
            Announce(list_, loaded.error->message);
        } else {
            pollTimer_.StartOnce(kBackgroundPollMs);
        }
        return;
    }
    if (firstConnect) {
        SetTitle(L"gittools - checks - " + revision_->label + L" - " +
                 client_->Target().repo.WebUrl());
    }
    const Check*       selected = Selected();
    const std::wstring keep     = selected ? selected->name : std::wstring();
    const CheckState   before   = summary_.state;
    const size_t       previous = checks_.size();
    checks_                     = std::move(loaded.checks);
    summary_                    = Summarize(checks_);
    ShowChecks(keep, loaded_ ? previous : SIZE_MAX);

    std::wstring summary = SummaryText(summary_);
    if (summary_.state == CheckState::None && !revision_->pushed) {
        summary = L"No checks. " + revision_->label + L" has not been pushed.";
    }
    SetStatusText(summary);
    if (!loaded_) {
        loaded_  = true;
        waiting_ = summary_.state == CheckState::None && revision_->pushed;
        Announce(list_, summary);
    } else if (!CheckFinished(before) && CheckFinished(summary_.state) &&
               summary_.state != CheckState::None) {
        const bool passed = summary_.state == CheckState::Success ||
                            summary_.state == CheckState::Neutral;
        PlaySoundEffect(passed ? Sound::ChecksPassed : Sound::ChecksFailed);
        Announce(list_, summary);
        if (!IsActive()) RequestUserAttention();
    }
    if (!CheckFinished(summary_.state)) waiting_ = false;
    SchedulePoll();
}

void ChecksFrame::ShowChecks(const std::wstring& keep, size_t previousRows) {
    quiet_ = true;
    if (checks_.size() == previousRows) {
        for (long row = 0; row < static_cast<long>(checks_.size()); ++row) {
            list_->RefreshRow(row);
        }
    } else {
        list_->ResetRows(checks_.size());
    }
    if (!checks_.empty()) {
        const auto it  = std::ranges::find(checks_, keep, &Check::name);
        const long row = it == checks_.end() ? 0
                                             : static_cast<long>(it - checks_.begin());
        if (list_->SelectedRow() != row) list_->SelectOnly(row);
    }
    quiet_ = false;
    if (checks_.empty()) {
        ClearLog({}, CheckState::None, L"No checks.");
        return;
    }
    OnSelectionChanged();
}

void ChecksFrame::SchedulePoll() {
    pollTimer_.Stop();
    bool poll = !CheckFinished(summary_.state);
    if (!poll && waiting_ && waitPolls_ < kWaitPolls) {
        ++waitPolls_;
        poll = true;
    }
    if (poll) pollTimer_.StartOnce(IsActive() ? kActivePollMs : kBackgroundPollMs);
}

void ChecksFrame::OnActivated() {
    if (!pollTimer_.IsRunning()) return;
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - lastLoad_)
                           .count();
    pollTimer_.StartOnce(static_cast<int>(
        std::clamp<long long>(kActivePollMs - since, 1000, kActivePollMs)));
}

void ChecksFrame::OnSelectionChanged() {
    const Check* check = Selected();
    if (!check) return;
    const std::wstring key = LogKey(*check);
    if (key == shownKey_ && check->state == shownState_) return;
    if (const auto it = logs_.find(key); it != logs_.end()) {
        ShowLog(key, check->state, it->second);
        return;
    }
    if (check->actions && !CheckFinished(check->state)) {
        ClearLog(key, check->state,
                 check->name + L" is " + CheckStateText(check->state) +
                     L". Its log appears when it finishes.");
        return;
    }
    ClearLog({}, CheckState::None, L"Loading the log...");
    const int wait = DebounceMs();
    if (wait <= 0) {
        LoadLog();
    } else {
        logTimer_.StartOnce(wait);
    }
}

void ChecksFrame::LoadLog() {
    const Check* check = Selected();
    if (!check || !client_) return;
    const std::wstring key = LogKey(*check);
    if (logs_.contains(key)) return;
    logTask_.Run(
        [client = *client_,
         check  = *check](ProcessCanceller& cancel) -> GitResult<CiLog> {
        GitResult<std::string> raw = LoadCheckLog(client, check, &cancel);
        if (!raw) return std::unexpected(raw.error());
        return CleanCiLog(*raw, kMaxLogChars);
    },
        [this, key, state = check->state](GitResult<CiLog> log) {
        const Check* now     = Selected();
        const bool   current = now && LogKey(*now) == key;
        if (!log) {
            if (current) ClearLog(key, state, log.error().message);
            return;
        }
        const CiLog& kept = CheckFinished(state) ? (logs_[key] = std::move(*log)) : *log;
        if (current) ShowLog(key, state, kept);
    });
}

void ChecksFrame::ShowLog(const std::wstring& key, CheckState state, const CiLog& log) {
    shownKey_   = key;
    shownState_ = state;
    log_        = log;
    SetReadOnlyText(logView_, log_.text);
    const bool atError = state == CheckState::Failure && !log_.errors.empty();
    MoveCaret(logView_, atError ? static_cast<long>(log_.errors.front()) : 0);
    SetStatusText(SummaryText(summary_) + LogNote(log_));
}

void ChecksFrame::ClearLog(const std::wstring& key, CheckState state,
                           const std::wstring& text) {
    shownKey_   = key;
    shownState_ = state;
    log_        = {};
    SetReadOnlyText(logView_, text);
}

void ChecksFrame::Jump(const std::vector<size_t>& offsets, bool forward) {
    if (offsets.empty()) return;
    const size_t at = static_cast<size_t>(std::max(logView_->GetInsertionPoint(), 0L));
    std::optional<size_t> target;
    if (forward) {
        const auto it = std::ranges::upper_bound(offsets, at);
        if (it != offsets.end()) target = *it;
    } else {
        auto it = std::ranges::upper_bound(offsets, at);
        if (it != offsets.begin() && *std::prev(it) == at) --it;
        if (it != offsets.begin()) target = *std::prev(it);
    }
    if (!target && ConfigGetBool(kWrapAroundKey, false)) {
        target = forward ? offsets.front() : offsets.back();
    }
    if (!target) {
        wxBell();
        return;
    }
    MoveCaret(logView_, static_cast<long>(*target));
    Announce(logView_,
             log_.text.substr(*target, log_.text.find(L'\n', *target) - *target));
}

void ChecksFrame::Control(CheckAction action) {
    const Check* check = Selected();
    if (!check || !client_ || !CanControlCheck(client_->Target().kind, *check)) return;
    if (action == CheckAction::Cancel &&
        !AskYesNo(this, L"Cancel run",
                  L"Cancel the workflow run that " + check->name + L" belongs to?",
                  true)) {
        return;
    }
    const wchar_t* done = action == CheckAction::Cancel ? L"Cancel requested."
                                                        : L"Re-run requested.";
    SetStatusText(action == CheckAction::Cancel ? L"Cancelling..."
                                                : L"Requesting a re-run...");
    action_.Run([client = *client_, check = *check, action](ProcessCanceller& cancel) {
        return ControlCheck(client, check, action, &cancel);
    }, [this, done](GitResult<> result) {
        if (!result) {
            SetStatusText(L"The request failed.");
            ReportError(this, L"Checks", result.error());
            return;
        }
        Report(done);
        waiting_   = true;
        waitPolls_ = 0;
        Reload();
    });
}

void ChecksFrame::OpenInBrowser() {
    const Check* check = Selected();
    if (check && !check->url.empty() && !wxLaunchDefaultBrowser(check->url)) wxBell();
}

void ChecksFrame::Copy(bool link) {
    const Check* check = Selected();
    if (!check) return;
    SetClipboardText(link ? check->url
                          : check->name + L": " + CheckStateText(check->state));
}

void ChecksFrame::SignIn() {
    if (!client_) return;
    if (std::optional<ForgeCredential> credential = SignInToForge(this, client_->Target(),
                                                                  params_.repo.cwd)) {
        client_ = client_->WithCredential(std::move(*credential));
        Reload();
    }
}

void ChecksFrame::SwitchAccount() {
    if (!client_) return;
    if (SwitchForgeAccount(this, client_->Target(), params_.repo.cwd)) {
        client_.reset();
        askedSignIn_ = true;
        Reload();
    }
}

}

int ShowChecksWindow(const ChecksWindowParams& params) {
    (new ChecksFrame(params))->Present();
    return 0;
}

}
