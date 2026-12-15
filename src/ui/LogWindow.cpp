#include "ui/LogWindow.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "util/RowCache.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/ChangeList.hpp"
#include "ui/Columns.hpp"
#include "ui/DateFilterDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/panel.h>
#include <wx/timer.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

struct LogWindowParams {
    RepoContext                   repo;
    std::wstring                  query;
    std::vector<std::wstring>     logArgs;
    std::unique_ptr<CommitLoader> loader;
};

bool QueryMentions(const std::wstring& query, const std::wstring& name) {
    if (name.empty()) return false;
    for (size_t pos = query.find(name); pos != std::wstring::npos;
         pos        = query.find(name, pos + name.size())) {
        const size_t end = pos + name.size();
        if ((pos == 0 || query[pos - 1] == L' ') &&
            (end == query.size() || query[end] == L' ')) {
            return true;
        }
    }
    return false;
}

constexpr size_t  kCachedRows       = 2048;
constexpr wchar_t kLoadingSubject[] = L"loading...";

bool LineCountsShown() {
    return std::ranges::any_of(VisibleColumns(kCommitColumns), [](size_t column) {
        return column == kCommitInsertions || column == kCommitDeletions;
    });
}

int ClampedSum(long long value) {
    return static_cast<int>(std::min<long long>(value, std::numeric_limits<int>::max()));
}

std::wstring DescribeDates(const DateRange& dates) {
    std::vector<std::wstring> parts;
    if (!dates.since.empty()) parts.push_back(L"from " + dates.since);
    if (!dates.until.empty()) parts.push_back(L"to " + dates.until);
    return Join(parts, L" ");
}

std::wstring ComposeTitle(const LogWindowParams& p, const DateRange& dates,
                          const std::wstring& branch) {
    std::wstring t = L"gittools";
    if (!p.query.empty()) t += L" - " + p.query;
    if (!dates.empty()) t += L" - " + DescribeDates(dates);
    if (!branch.empty() && !QueryMentions(p.query, branch)) t += L" - " + branch;
    if (!p.repo.root.empty()) t += L" - " + p.repo.root;
    return t;
}

enum class CommitPart { Hash, Message, Author, Email };

class LogFrame : public ToolFrame {
public:
    explicit LogFrame(LogWindowParams params);
    ~LogFrame() override;

protected:
    std::vector<MenuSection> Menus() override;
    std::wstring             StatusText() const override;
    void                     OnOptionsChanged() override;

private:
    size_t CommitCount() const { return shown_; }

    long SelectedIndex() const {
        return RowWithin(commits_->SelectedRow(), CommitCount());
    }

    std::optional<Commit> SelectedCommit() const;
    std::wstring          SelectedSha() const;

    std::wstring              CommitCell(long row, long column) const;
    std::optional<CommitStat> LineCounts(long row, const Commit& c) const;
    std::wstring              KnownMessage(const Commit& c) const;
    const std::wstring*       LoadedMessage(const Commit& c) const;

    void RefreshBranchLabel();
    void UpdateTitle();
    void ShowCommitMessage();
    void ApplyCommitDetails(CommitDetails&& details);
    void ClearDetailPanes();

    void BeginDetailLoad();
    void ScheduleCommitLoad();
    void ReloadSelectedCommit();
    void OnDetailLoaded(int token, const std::shared_ptr<CommitDetails>& details);

    void AttachLoader();
    void OnPagesRestored();
    bool WantsCommitStats() const;
    void StartStats();
    void OnStatsLoaded();
    void AppendLoadedCommits();
    void RequestCommitsNear(long row);
    struct Reloaded {
        GitResult<CommitList>       log;
        std::optional<std::wstring> branch;
    };

    void StartReload(DateRange dates, bool refreshBranch);
    void FinishReload(Reloaded r, const DateRange& dates, const std::wstring& keepSha);

    void EditDateFilter();
    void ApplyDateFilter(DateRange dates);

    std::optional<ChangesDiff> DiffOfChanges(const std::vector<size_t>& rows) const;
    std::wstring               CommitText(const Commit& c, CommitPart part) const;
    void                       CopyCommitText(CommitPart part);
    MenuEntries                CommitEntries();
    void                       Reload();

    LogWindowParams                    params_;
    std::unique_ptr<CommitStatsLoader> stats_;
    mutable long                       statsBlankRow_ = -1;
    VirtualList*                       commits_       = nullptr;
    wxTextCtrl*                        message_       = nullptr;
    ChangeList*                        changes_       = nullptr;
    std::wstring                       messageShown_;
    size_t                             shown_ = 0;
    CommitDetails                      detail_;
    CommitStat                         detailStat_;
    wxTimer                            loadTimer_;
    int                                debounceMs_  = DebounceMs();
    bool                               loadPending_ = false;
    DateRange                          dates_;
    std::wstring                       branchLabel_;
    mutable RowCache<Commit>           rows_{kCachedRows};
    CommitDetailsLoader                detailLoader_;
    BackgroundTask                     reload_{this};
    BackgroundTask                     copier_{this};
};

LogFrame::LogFrame(LogWindowParams params)
    : ToolFrame(L"", wxSize(1100, 750), kLogWindowKey),
      params_(std::move(params)),
      detailLoader_(
          params_.repo.root, [this](int token, std::shared_ptr<CommitDetails> details) {
              CallAfter([this, token, details] { OnDetailLoaded(token, details); });
          }) {
    RefreshBranchLabel();
    UpdateTitle();
    Track(reload_);
    Track(copier_);

    wxPanel* panel = Panel();
    AddLabel(L"&Commits");
    commits_ = new VirtualList(
        panel, false, kCommitColumns,
        [this](long row, long column) { return CommitCell(row, column); });
    AddPane(commits_, 36);
    AddLabel(L"&Message");
    message_ = CreateReadOnlyText(panel);
    AddPane(message_, 18);
    AddLabel(L"C&hanges");
    changes_ = new ChangeList(
        panel, params_.repo.workTree,
        [this](const std::vector<size_t>& rows) { return DiffOfChanges(rows); });
    AddPane(changes_, 26);
    FinishLayout(changes_, 20);
    PrepareAnnouncements(this);

    commits_->WhenSelected([this] {
        if (const long row = SelectedIndex(); row >= 0) {
            RequestCommitsNear(row);
            ScheduleCommitLoad();
        }
    });
    commits_->WhenRowsNeeded([this](long lastRow) { RequestCommitsNear(lastRow); });
    commits_->WhenContextMenu(
        [this](const wxPoint& at) { ShowPopupMenu(commits_, at, CommitEntries()); });
    loadTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { ReloadSelectedCommit(); });

    if (params_.loader) AttachLoader();
    if (CommitCount() > 0) commits_->SelectOnly(0);
    Finish(commits_);
}

LogFrame::~LogFrame() {
    loadTimer_.Stop();
    stats_.reset();
    params_.loader.reset();
    detailLoader_.Stop();
}

std::vector<MenuSection> LogFrame::Menus() {
    return {
        {L"&File", FileMenu(changes_->FileEntries())},
        {L"&Edit", AppendGroup(CommitEntries(), changes_->EditEntries())},
        {L"&View",
         {
             {L"&Refresh\tF5", [this] { Reload(); }},
             kMenuSeparator,
             {L"Filter by &date...\tCtrl+D", [this] { EditDateFilter(); }},
             {L"&Clear date filter\tCtrl+Shift+D", [this] { ApplyDateFilter({}); },
              !dates_.empty()},
         }},
    };
}

std::wstring LogFrame::StatusText() const {
    return loadPending_ ? std::wstring(L"git show - running") : ToolFrame::StatusText();
}

void LogFrame::OnOptionsChanged() {
    debounceMs_ = DebounceMs();
    if (params_.loader) {
        params_.loader->SetUnloadFar(ConfigGetBool(kUnloadFarCommitsKey, false));
        if ((stats_ != nullptr) != WantsCommitStats()) StartStats();
        if (stats_) stats_->SetWaitLimit(std::chrono::milliseconds(StatsWaitMs()));
    }
}

std::optional<Commit> LogFrame::SelectedCommit() const {
    const long i = SelectedIndex();
    if (i < 0) return std::nullopt;
    return params_.loader->At(static_cast<size_t>(i));
}

std::wstring LogFrame::SelectedSha() const {
    const long i = SelectedIndex();
    return (i < 0) ? std::wstring() : params_.loader->Sha(static_cast<size_t>(i));
}

std::wstring LogFrame::CommitCell(long row, long column) const {
    if (row < 0 || static_cast<size_t>(row) >= CommitCount() || !params_.loader) {
        return {};
    }
    const Commit& c = rows_.Get(static_cast<size_t>(row), [&] {
        return params_.loader->At(static_cast<size_t>(row));
    });
    switch (static_cast<CommitColumn>(column)) {
        case kCommitSubject:
            return c.loading ? c.shortSha + L" " + kLoadingSubject : c.subject;
        case kCommitAuthor:     return c.author;
        case kCommitDate:       return c.date;
        case kCommitInsertions:
        case kCommitDeletions:  {
            const std::optional<CommitStat> stat = LineCounts(row, c);
            if (!stat) return {};
            return std::to_wstring(column == kCommitInsertions ? stat->insertions
                                                               : stat->deletions);
        }
        case kCommitColumnCount: break;
    }
    return {};
}

std::optional<CommitStat> LogFrame::LineCounts(long row, const Commit& c) const {
    const bool selected = row == SelectedIndex();
    if (stats_) {
        if (std::optional<CommitStat> stat = stats_->At(static_cast<size_t>(row),
                                                        c.fullSha, selected)) {
            return stat;
        }
        if (statsBlankRow_ < 0 || row < statsBlankRow_) statsBlankRow_ = row;
    }
    if (!selected || c.fullSha != detail_.sha) return std::nullopt;
    return detailStat_;
}

const std::wstring* LogFrame::LoadedMessage(const Commit& c) const {
    return (c.fullSha == detail_.sha && !detail_.message.empty()) ? &detail_.message
                                                                  : nullptr;
}

std::wstring LogFrame::KnownMessage(const Commit& c) const {
    const std::wstring* loaded = LoadedMessage(c);
    return loaded ? *loaded : c.subject;
}

void LogFrame::RefreshBranchLabel() {
    branchLabel_ = QueryBranchLabel(params_.logArgs, params_.repo.cwd);
}

void LogFrame::UpdateTitle() {
    SetTitle(ComposeTitle(params_, dates_, branchLabel_));
}

void LogFrame::ShowCommitMessage() {
    const std::optional<Commit> c = SelectedCommit();
    std::wstring text = c ? c->fullSha + L"\n\n" + KnownMessage(*c) : std::wstring();
    if (text == messageShown_) return;
    messageShown_ = std::move(text);
    SetReadOnlyText(message_, messageShown_);
}

void LogFrame::ApplyCommitDetails(CommitDetails&& details) {
    detail_ = std::move(details);
    ShowCommitMessage();

    long long insertions = 0;
    long long deletions  = 0;
    for (const FileChange& fc : detail_.changes) {
        insertions += fc.insertions.value;
        deletions += fc.deletions.value;
    }
    detailStat_ = {ClampedSum(insertions), ClampedSum(deletions)};
    changes_->SetChanges(std::move(detail_.changes));
    if (const long row = SelectedIndex(); row >= 0) commits_->RefreshRow(row);
}

void LogFrame::ClearDetailPanes() {
    changes_->SetChanges({});
    ShowCommitMessage();
}

void LogFrame::BeginDetailLoad() {
    detailLoader_.Invalidate();
    loadPending_ = true;
    RefreshStatus();
}

void LogFrame::ScheduleCommitLoad() {
    ClearDetailPanes();
    if (debounceMs_ <= 0) {
        loadTimer_.Stop();
        ReloadSelectedCommit();
        return;
    }
    BeginDetailLoad();
    loadTimer_.StartOnce(debounceMs_);
}

void LogFrame::ReloadSelectedCommit() {
    ShowCommitMessage();
    if (const std::wstring sha = SelectedSha(); !sha.empty()) {
        BeginDetailLoad();
        detailLoader_.Load(sha);
    }
}

void LogFrame::OnDetailLoaded(int token, const std::shared_ptr<CommitDetails>& details) {
    if (!detailLoader_.IsCurrent(token)) return;
    ApplyCommitDetails(std::move(*details));
    loadPending_ = false;
    RefreshStatus();
}

void LogFrame::AttachLoader() {
    rows_.Clear();
    shown_ = params_.loader->AcknowledgeCount();
    params_.loader->Notify([this] { CallAfter([this] { AppendLoadedCommits(); }); });
    params_.loader->WhenRestored([this] { CallAfter([this] { OnPagesRestored(); }); });
    commits_->ResetRows(shown_);
    StartStats();
}

void LogFrame::OnPagesRestored() {
    rows_.Clear();
    commits_->Refresh();
}

bool LogFrame::WantsCommitStats() const {
    return debounceMs_ <= 0 && LineCountsShown();
}

void LogFrame::StartStats() {
    stats_.reset();
    statsBlankRow_ = -1;
    if (!WantsCommitStats()) return;
    stats_ = std::make_unique<CommitStatsLoader>(
        WithDateRange(params_.logArgs, dates_), params_.repo.cwd,
        std::chrono::milliseconds(StatsWaitMs()));
    if (const long row = SelectedIndex(); row >= 0) {
        stats_->Request(static_cast<size_t>(row) + 1 + kCommitPage);
    }
    stats_->Notify([this] { CallAfter([this] { OnStatsLoaded(); }); });
}

void LogFrame::OnStatsLoaded() {
    if (!stats_) return;
    stats_->Acknowledge();
    if (statsBlankRow_ < 0 || !stats_->Has(static_cast<size_t>(statsBlankRow_))) {
        return;
    }
    statsBlankRow_ = -1;
    commits_->Refresh();
}

void LogFrame::AppendLoadedCommits() {
    if (!params_.loader) return;
    const size_t count = params_.loader->AcknowledgeCount();
    if (count == shown_) return;
    shown_ = count;
    commits_->SetRowCount(shown_);
}

void LogFrame::RequestCommitsNear(long row) {
    if (!params_.loader || row < 0) return;
    const size_t next = static_cast<size_t>(row) + 1;
    if (stats_) stats_->Request(next + kCommitPage);
    if (next + kCommitPage / 2 >= CommitCount()) {
        params_.loader->Request(next + kCommitPage);
    }
}

void LogFrame::StartReload(DateRange dates, bool refreshBranch) {
    const size_t first = static_cast<size_t>(SelectedIndex() + 1) + kCommitPage;
    reload_.Run(
        [args = WithDateRange(params_.logArgs, dates), logArgs = params_.logArgs,
         cwd = params_.repo.cwd, first, refreshBranch](ProcessCanceller& cancel) {
        Reloaded r{StartCommitLog(args, cwd, first, &cancel), std::nullopt};
        if (refreshBranch && r.log) r.branch = QueryBranchLabel(logArgs, cwd);
        return r;
    },
        [this, dates, keepSha = SelectedSha()](Reloaded r) {
        FinishReload(std::move(r), dates, keepSha);
    });
}

void LogFrame::FinishReload(Reloaded r, const DateRange& dates,
                            const std::wstring& keepSha) {
    if (!r.log) {
        ReportError(this, L"Reload failed", r.log.error());
        return;
    }
    const bool filterChanged = dates != dates_;
    dates_                   = dates;
    if (r.branch) branchLabel_ = std::move(*r.branch);
    UpdateTitle();
    params_.loader = std::move(r.log->loader);
    AttachLoader();

    if (shown_ == 0) {
        ClearDetailPanes();
        if (filterChanged) Announce(commits_, L"No commits in the selected date range");
        return;
    }
    const size_t found = params_.loader->IndexOf(keepSha);
    commits_->SelectOnly(found < shown_ ? static_cast<long>(found) : 0);
    ReloadSelectedCommit();
}

void LogFrame::EditDateFilter() {
    DateRange dates = dates_;
    if (ShowDateFilterDialog(this, dates)) ApplyDateFilter(std::move(dates));
}

void LogFrame::ApplyDateFilter(DateRange dates) {
    if (dates != dates_) StartReload(std::move(dates), false);
}

std::optional<ChangesDiff> LogFrame::DiffOfChanges(
    const std::vector<size_t>& rows) const {
    const std::optional<Commit> c = SelectedCommit();
    if (!c) return std::nullopt;

    std::vector<std::wstring> paths;
    for (size_t row : rows) {
        const FileChange& fc = changes_->Changes()[row];
        paths.push_back(fc.path);
        if (!fc.oldPath.empty() && fc.oldPath != fc.path) {
            paths.push_back(fc.oldPath);
        }
    }
    return ChangesDiff{c->shortSha,
                       {},
                       [sha = c->fullSha, paths = std::move(paths),
                        root = params_.repo.root](ProcessCanceller& cancel) {
        return LoadFilesDiff(sha, paths, root, &cancel);
    }};
}

std::wstring LogFrame::CommitText(const Commit& c, CommitPart part) const {
    switch (part) {
        case CommitPart::Hash:    return c.fullSha;
        case CommitPart::Message: return KnownMessage(c);
        case CommitPart::Author:
            return c.authorEmail.empty() ? c.author
                                         : c.author + L" <" + c.authorEmail + L">";
        case CommitPart::Email: return c.authorEmail;
    }
    return {};
}

void LogFrame::CopyCommitText(CommitPart part) {
    const std::optional<Commit> c = SelectedCommit();
    if (!c) return;
    if (part != CommitPart::Message || LoadedMessage(*c)) {
        SetClipboardText(CommitText(*c, part));
        return;
    }
    copier_.Run([sha = c->fullSha, root = params_.repo.root](ProcessCanceller&) {
        return LoadCommitMessage(sha, root);
    }, [subject = c->subject](const std::wstring& message) {
        SetClipboardText(message.empty() ? subject : message);
    });
}

MenuEntries LogFrame::CommitEntries() {
    const bool selected = SelectedIndex() >= 0;
    const auto copy     = [this](CommitPart part) {
        return [this, part] { CopyCommitText(part); };
    };
    MenuEntries entries{
        {L"Copy &hash\tCtrl+C",   copy(CommitPart::Hash),    selected},
        {L"Copy commit &message", copy(CommitPart::Message), selected},
        {L"Copy &author",         copy(CommitPart::Author),  selected},
        {L"Copy author &email",   copy(CommitPart::Email),   selected},
    };
    return ScopedTo(commits_, std::move(entries));
}

void LogFrame::Reload() {
    StartReload(dates_, true);
}

}

int ShowLogWindow(const RepoContext& repo, std::wstring query,
                  std::vector<std::wstring> logArgs, CommitList log) {
    (new LogFrame({repo, std::move(query), std::move(logArgs), std::move(log.loader)}))
        ->Present();
    return 0;
}

}
