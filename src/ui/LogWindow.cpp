#include "ui/LogWindow.hpp"

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "git/Rebase.hpp"
#include "git/WorkTree.hpp"
#include "util/RowCache.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/ChangeList.hpp"
#include "ui/Columns.hpp"
#include "ui/CommitWindow.hpp"
#include "ui/ConflictWindow.hpp"
#include "ui/FilterDialog.hpp"
#include "ui/FindDialog.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/RebaseWindow.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"
#include "ui/WorkTreeActions.hpp"

#include <wx/panel.h>
#include <wx/statusbr.h>
#include <wx/timer.h>
#include <wx/utils.h>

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
    std::shared_ptr<CommitLoader> loader;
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
constexpr int     kStatusWidths[]   = {-3, -1};
constexpr wchar_t kLoadingSubject[] = L"loading...";

bool LineCountsShown() {
    return std::ranges::any_of(VisibleColumns(kCommitColumns), [](size_t column) {
        return column == kCommitInsertions || column == kCommitDeletions;
    });
}

int ClampedSum(long long value) {
    return static_cast<int>(std::min<long long>(value, std::numeric_limits<int>::max()));
}

std::wstring DescribeFilter(const LogFilter& filter) {
    std::vector<std::wstring> parts;
    if (!filter.message.empty()) parts.push_back(L"message \"" + filter.message + L"\"");
    if (!filter.author.empty()) parts.push_back(L"author \"" + filter.author + L"\"");
    std::vector<std::wstring> dates;
    if (!filter.since.empty()) dates.push_back(L"from " + filter.since);
    if (!filter.until.empty()) dates.push_back(L"to " + filter.until);
    if (!dates.empty()) parts.push_back(Join(dates, L" "));
    return Join(parts, L", ");
}

std::wstring ComposeTitle(const LogWindowParams& p, const LogFilter& filter,
                          const std::wstring& branch) {
    std::wstring t = L"gittools";
    if (!p.query.empty()) t += L" - " + p.query;
    if (!filter.empty()) t += L" - " + DescribeFilter(filter);
    if (!branch.empty() && !QueryMentions(p.query, branch)) t += L" - " + branch;
    if (!p.repo.root.empty()) t += L" - " + p.repo.root;
    return t;
}

struct TopState {
    bool                      shows  = false;
    GitResult<WorkTreeStatus> status = WorkTreeStatus{};
    OperationState            operation;
    std::vector<StashEntry>   stashes;
};

TopState LoadTopState(const RepoContext& repo, const std::vector<std::wstring>& logArgs,
                      ProcessCanceller& cancel) {
    TopState top;
    if (repo.workTree.empty() || !LogShowsWorkTree(logArgs, repo.cwd, &cancel))
        return top;
    top.shows     = true;
    top.status    = LoadStatus(repo.workTree, &cancel);
    top.operation = LoadOperation(repo.gitDir);
    if (GitResult<std::vector<StashEntry>> stashes = LoadStashes(repo.workTree,
                                                                 &cancel)) {
        top.stashes = std::move(*stashes);
    }
    return top;
}

std::wstring Counted(size_t count, const wchar_t* one, const wchar_t* many) {
    return std::to_wstring(count) + L" " + (count == 1 ? one : many);
}

std::wstring ChangedFiles(const std::vector<StatusEntry>& entries) {
    if (entries.empty()) return L"no changes";
    std::wstring text      = Counted(entries.size(), L"changed file", L"changed files");
    const auto   conflicts = static_cast<size_t>(
        std::ranges::count_if(entries, &StatusEntry::conflicted));
    if (conflicts > 0) text += L", " + std::to_wstring(conflicts) + L" conflicted";
    return text;
}

std::wstring WorkSubject(const WorkTreeStatus& status, const OperationState& operation) {
    std::wstring text = L"Working tree: " + ChangedFiles(status.entries);
    if (operation.operation != Operation::None)
        text += L". " + DescribeOperation(operation);
    return text;
}

std::wstring WorkSummary(const WorkTreeStatus& status, const OperationState& operation) {
    std::vector<std::wstring> lines{L"Working tree"};
    if (status.branch.empty()) {
        lines.push_back(L"HEAD is detached");
    } else {
        std::wstring branch = L"Branch " + status.branch;
        if (!status.upstream.empty()) branch += L", tracking " + status.upstream;
        if (status.ahead.value_or(0) > 0) {
            branch += L", " + std::to_wstring(*status.ahead) + L" ahead";
        }
        if (status.behind.value_or(0) > 0) {
            branch += L", " + std::to_wstring(*status.behind) + L" behind";
        }
        lines.push_back(std::move(branch));
    }
    if (status.entries.empty()) {
        lines.push_back(L"No changes");
    } else {
        const auto count = [&](auto pred) {
            return std::to_wstring(std::ranges::count_if(status.entries, pred));
        };
        lines.push_back(ChangedFiles(status.entries) + L": " +
                        count(&StatusEntry::IsStaged) + L" staged, " +
                        count(&StatusEntry::HasUnstaged) + L" not staged, " +
                        count(&StatusEntry::untracked) + L" untracked");
    }
    if (operation.operation != Operation::None)
        lines.push_back(DescribeOperation(operation));
    return Join(lines, L"\n");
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
    const wchar_t*           CloseText() const override { return L"E&xit\tEsc"; }
    void                     OnRepositoryChanged() override { Reload(); }

private:
    size_t CommitCount() const { return shown_; }
    size_t TopCount() const { return (showWork_ ? 1 : 0) + stashes_.size(); }
    size_t RowCount() const { return TopCount() + CommitCount(); }
    long   CommitRow(size_t index) const { return static_cast<long>(TopCount() + index); }

    long SelectedIndex() const;
    long SelectedTop() const { return RowWithin(commits_->SelectedRow(), TopCount()); }
    bool WorkSelected() const { return showWork_ && SelectedTop() == 0; }

    const StashEntry*     SelectedStash() const;
    std::optional<Commit> SelectedCommit() const;
    std::wstring          SelectedSha() const;
    std::wstring          SelectionKey() const;

    std::wstring              CommitCell(long row, long column) const;
    std::wstring              TopCell(size_t row, long column) const;
    std::optional<CommitStat> LineCounts(size_t index, const Commit& c) const;
    std::wstring              KnownMessage(const Commit& c) const;
    const std::wstring*       LoadedMessage(const Commit& c) const;

    void RefreshBranchLabel();
    void UpdateTitle();
    void ShowCommitMessage();
    void ApplyCommitDetails(CommitDetails&& details);
    void ClearDetailPanes();

    void OnSelectionChanged();
    void ShowSelection();
    void ShowWorkTree();
    void BeginDetailLoad();
    void ScheduleCommitLoad();
    void ReloadSelectedCommit();
    void OnDetailLoaded(int token, const std::shared_ptr<CommitDetails>& details);

    void AttachLoader();
    void UpdatePosition();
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

    struct Kept {
        std::wstring sha;
        long         top   = -1;
        long         index = -1;
    };

    void StartReload(LogFilter filter, bool refreshBranch);
    void FinishReload(Reloaded r, const LogFilter& filter, const Kept& kept);

    void OpenFindDialog();
    void FindAgain(bool forward);
    void StartFind(bool forward);
    void GoToCommit();
    void ShowFound(size_t row);

    void        RebaseFromHere();
    void        Rewrite(RewriteKind kind);
    void        ApplyPlannedRewrite(RewritePlan plan, std::wstring message);
    void        UndoLastRewrite();
    MenuEntries RebaseEntries();

    void ReloadTop();
    void ApplyTop(TopState top);
    long RowAfterTopChange(bool first, bool wasWork, const std::wstring& stashSha,
                           long index) const;

    std::vector<StatusEntry> SelectedEntries() const;
    void        RunWorkAction(const wchar_t* failure, std::function<GitResult<>()> action,
                              std::wstring done = {}, bool conflicts = false);
    void        CommitChanges();
    void        StageSelected(bool stage);
    void        ToggleStaged();
    void        DiscardSelected();
    void        IgnoreSelected();
    void        StashChanges(bool selected);
    void        ApplySelectedStash(bool pop);
    void        DropSelectedStash();
    MenuEntries FileEntries();
    MenuEntries TopEntries();

    void EditFilter();
    void ApplyFilter(LogFilter filter);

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
    LogFilter                          filter_;
    std::wstring                       branchLabel_;
    mutable RowCache<Commit>           rows_{kCachedRows};
    CommitDetailsLoader                detailLoader_;
    BackgroundTask                     reload_{this};
    BackgroundTask                     copier_{this};
    FindParams                         find_;
    BackgroundTask                     finder_{this};
    bool                               showWork_  = false;
    bool                               topLoaded_ = false;
    bool                               workShown_ = false;
    WorkTreeStatus                     work_;
    OperationState                     operation_;
    std::vector<StashEntry>            stashes_;
    std::vector<StatusEntry>           shownEntries_;
    std::wstring                       selectionKey_;
    BackgroundTask                     topLoader_{this};
    BackgroundTask                     workTask_{this};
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
    GetStatusBar()->SetFieldsCount(2, kStatusWidths);
    Track(reload_);
    Track(copier_);
    Track(finder_);
    Track(workTask_);
    find_.wrapAround = ConfigGetBool(kWrapAroundKey, false);
    find_.matchCase  = ConfigGetBool(kMatchCaseKey, false);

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

    changes_->WithContextEntries([this] { return FileEntries(); });

    commits_->WhenSelected([this] {
        if (std::wstring key = SelectionKey(); key != selectionKey_) {
            selectionKey_ = std::move(key);
            OnSelectionChanged();
        }
        UpdatePosition();
    });
    commits_->WhenRowsNeeded([this](long lastRow) {
        RequestCommitsNear(lastRow - static_cast<long>(TopCount()));
    });
    commits_->WhenContextMenu([this](const wxPoint& at) {
        ShowPopupMenu(
            commits_, at,
            AppendGroup(AppendGroup(CommitEntries(), RebaseEntries()), TopEntries()));
    });
    loadTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { ReloadSelectedCommit(); });
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
        event.Skip();
        if (event.GetActive() && topLoaded_) ReloadTop();
    });

    if (params_.loader) AttachLoader();
    if (CommitCount() > 0) commits_->SelectOnly(0);
    ReloadTop();
    Finish(commits_);
}

LogFrame::~LogFrame() {
    loadTimer_.Stop();
    finder_.Stop();
    topLoader_.Stop();
    workTask_.Stop();
    stats_.reset();
    params_.loader.reset();
    detailLoader_.Stop();
}

std::vector<MenuSection> LogFrame::Menus() {
    return {
        {L"&File", FileMenu(changes_->FileEntries())},
        {L"&Edit",
         AppendGroup(AppendGroup(CommitEntries(), changes_->EditEntries()),
         {
                         {L"&Find...\tCtrl+F", [this] { OpenFindDialog(); }},
                         {L"Find &next\tF3", [this] { FindAgain(true); }},
                         {L"Find &previous\tShift+F3", [this] { FindAgain(false); }},
                         {L"&Go to commit...\tCtrl+G", [this] { GoToCommit(); }},
                     })},
        {L"&Working tree",
         AppendGroup(AppendGroup({{L"&Commit...\tCtrl+K", [this] { CommitChanges(); },
                                   !params_.repo.workTree.empty()}},
         FileEntries()),
         TopEntries())},
        {L"&Rebase", RebaseEntries()},
        {L"&View",
         {
             {L"&Refresh\tF5", [this] { Reload(); }},
             kMenuSeparator,
             {L"&Filter...\tCtrl+D", [this] { EditFilter(); }},
             {L"&Clear filter\tCtrl+Shift+D", [this] { ApplyFilter({}); },
              !filter_.empty()},
         }},
    };
}

std::wstring LogFrame::StatusText() const {
    if (finder_.Running()) return L"Searching...";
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

long LogFrame::SelectedIndex() const {
    const long row = commits_->SelectedRow();
    if (row < static_cast<long>(TopCount())) return -1;
    return RowWithin(row - static_cast<long>(TopCount()), CommitCount());
}

const StashEntry* LogFrame::SelectedStash() const {
    const long top = SelectedTop() - (showWork_ ? 1 : 0);
    return (SelectedTop() < 0 || top < 0) ? nullptr : &stashes_[static_cast<size_t>(top)];
}

std::wstring LogFrame::SelectionKey() const {
    if (WorkSelected()) return L"w";
    if (const StashEntry* s = SelectedStash()) return L"s" + s->sha;
    const long i = SelectedIndex();
    return i < 0 ? std::wstring() : L"c" + std::to_wstring(i);
}

std::optional<Commit> LogFrame::SelectedCommit() const {
    const long i = SelectedIndex();
    if (i < 0) return std::nullopt;
    return params_.loader->At(static_cast<size_t>(i));
}

std::wstring LogFrame::SelectedSha() const {
    if (const StashEntry* s = SelectedStash()) return s->sha;
    const long i = SelectedIndex();
    return (i < 0) ? std::wstring() : params_.loader->Sha(static_cast<size_t>(i));
}

std::wstring LogFrame::CommitCell(long row, long column) const {
    if (row < 0) return {};
    if (static_cast<size_t>(row) < TopCount())
        return TopCell(static_cast<size_t>(row), column);
    const size_t index = static_cast<size_t>(row) - TopCount();
    if (index >= CommitCount() || !params_.loader) return {};
    const Commit& c = rows_.Get(index, [&] { return params_.loader->At(index); });
    switch (static_cast<CommitColumn>(column)) {
        case kCommitSubject:
            return c.loading ? c.shortSha + L" " + kLoadingSubject : c.subject;
        case kCommitAuthor:     return c.author;
        case kCommitDate:       return c.date;
        case kCommitInsertions:
        case kCommitDeletions:  {
            const std::optional<CommitStat> stat = LineCounts(index, c);
            if (!stat) return {};
            return std::to_wstring(column == kCommitInsertions ? stat->insertions
                                                               : stat->deletions);
        }
        case kCommitColumnCount: break;
    }
    return {};
}

std::wstring LogFrame::TopCell(size_t row, long column) const {
    const bool        work  = showWork_ && row == 0;
    const StashEntry* stash = work ? nullptr : &stashes_[row - (showWork_ ? 1 : 0)];
    const auto        sum   = [&](LineCount StatusEntry::*field) {
        long long total = 0;
        for (const StatusEntry& e : work_.entries) total += (e.*field).value;
        return std::to_wstring(ClampedSum(total));
    };
    const bool stashLoaded = stash && stash->sha == detail_.sha &&
                             static_cast<long>(row) == commits_->SelectedRow();
    switch (static_cast<CommitColumn>(column)) {
        case kCommitSubject:
            return work ? WorkSubject(work_, operation_)
                        : stash->name + L": " + stash->subject;
        case kCommitAuthor: return {};
        case kCommitDate:   return work ? std::wstring() : stash->date;
        case kCommitInsertions:
            if (work) return sum(&StatusEntry::insertions);
            return stashLoaded ? std::to_wstring(detailStat_.insertions) : std::wstring();
        case kCommitDeletions:
            if (work) return sum(&StatusEntry::deletions);
            return stashLoaded ? std::to_wstring(detailStat_.deletions) : std::wstring();
        case kCommitColumnCount: break;
    }
    return {};
}

std::optional<CommitStat> LogFrame::LineCounts(size_t index, const Commit& c) const {
    const bool selected = static_cast<long>(index) == SelectedIndex();
    if (stats_) {
        if (std::optional<CommitStat> stat = stats_->At(index, c.fullSha, selected)) {
            return stat;
        }
        const long row = static_cast<long>(index);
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
    SetTitle(ComposeTitle(params_, filter_, branchLabel_));
}

void LogFrame::ShowCommitMessage() {
    std::wstring text;
    if (WorkSelected()) {
        text = WorkSummary(work_, operation_);
    } else if (const StashEntry* s = SelectedStash()) {
        const bool loaded = s->sha == detail_.sha && !detail_.message.empty();
        text              = s->name + L" " + s->sha + L"\n\n" +
               (loaded ? detail_.message : s->subject);
    } else if (const std::optional<Commit> c = SelectedCommit()) {
        text = c->fullSha + L"\n\n" + KnownMessage(*c);
    }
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
    workShown_  = false;
    changes_->SetChanges(std::move(detail_.changes));
    if (const long row = commits_->SelectedRow(); row >= 0) commits_->RefreshRow(row);
}

void LogFrame::ClearDetailPanes() {
    workShown_ = false;
    changes_->SetChanges({});
    ShowCommitMessage();
}

void LogFrame::OnSelectionChanged() {
    if (const long index = SelectedIndex(); index >= 0) RequestCommitsNear(index);
    if (selectionKey_.empty()) return;
    if (!WorkSelected()) {
        ScheduleCommitLoad();
        return;
    }
    loadTimer_.Stop();
    detailLoader_.Invalidate();
    loadPending_ = false;
    ShowWorkTree();
    RefreshStatus();
}

void LogFrame::ShowSelection() {
    if (WorkSelected())
        ShowWorkTree();
    else
        ReloadSelectedCommit();
}

void LogFrame::ShowWorkTree() {
    ShowCommitMessage();
    if (workShown_ && shownEntries_ == work_.entries) return;
    std::wstring keep;
    if (workShown_) {
        if (const std::vector<size_t> rows = changes_->SelectedChangeRows();
            !rows.empty() && rows.front() < shownEntries_.size()) {
            keep = shownEntries_[rows.front()].path;
        }
    }
    shownEntries_ = work_.entries;
    workShown_    = true;
    std::vector<FileChange> changes;
    for (const StatusEntry& e : shownEntries_) changes.push_back(ToFileChange(e));
    changes_->SetChanges(std::move(changes));
    if (keep.empty()) return;
    const auto found = std::ranges::find(shownEntries_, keep, &StatusEntry::path);
    if (found != shownEntries_.end()) {
        changes_->SelectOnly(static_cast<long>(found - shownEntries_.begin()));
    }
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
    loadTimer_.Stop();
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
    commits_->ResetRows(RowCount());
    UpdatePosition();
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
        WithFilter(params_.logArgs, filter_), params_.repo.cwd,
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
    if (count != shown_) {
        shown_ = count;
        commits_->SetRowCount(RowCount());
    }
    UpdatePosition();
}

void LogFrame::UpdatePosition() {
    const std::wstring total = std::to_wstring(shown_) +
                               (params_.loader && !params_.loader->Finished() ? L"+"
                                                                              : L"");
    const long   row  = SelectedIndex();
    std::wstring text = total + L" commits";
    if (WorkSelected())
        text = L"working tree, " + text;
    else if (const StashEntry* s = SelectedStash())
        text = s->name + L", " + text;
    else if (row >= 0)
        text = L"commit " + std::to_wstring(row + 1) + L" of " + total;
    SetStatusText(text, 1);
}

void LogFrame::RequestCommitsNear(long row) {
    if (!params_.loader || row < 0) return;
    const size_t next = static_cast<size_t>(row) + 1;
    if (stats_) stats_->Request(next + kCommitPage);
    if (next + kCommitPage / 2 >= CommitCount()) {
        params_.loader->Request(next + kCommitPage);
    }
}

void LogFrame::StartReload(LogFilter filter, bool refreshBranch) {
    const size_t first = static_cast<size_t>(SelectedIndex() + 1) + kCommitPage;
    Kept         kept{SelectedSha(), SelectedTop(), SelectedIndex()};
    reload_.Run(
        [args = WithFilter(params_.logArgs, filter), logArgs = params_.logArgs,
         cwd = params_.repo.cwd, first, refreshBranch](ProcessCanceller& cancel) {
        Reloaded r{StartCommitLog(args, cwd, first, &cancel), std::nullopt};
        if (refreshBranch && r.log) r.branch = QueryBranchLabel(logArgs, cwd);
        return r;
    },
        [this, filter, kept = std::move(kept)](Reloaded r) {
        FinishReload(std::move(r), filter, kept);
    });
}

void LogFrame::FinishReload(Reloaded r, const LogFilter& filter, const Kept& kept) {
    if (!r.log) {
        ReportError(this, L"Reload failed", r.log.error());
        return;
    }
    const bool filterChanged = filter != filter_;
    filter_                  = filter;
    if (r.branch) branchLabel_ = std::move(*r.branch);
    UpdateTitle();
    finder_.Cancel();
    RefreshStatus();
    params_.loader = std::move(r.log->loader);
    AttachLoader();

    if (shown_ == 0 && filterChanged) Announce(commits_, L"No commits match the filter");
    if (RowCount() == 0) {
        ClearDetailPanes();
        return;
    }
    const size_t found = kept.sha.empty() ? shown_ : params_.loader->IndexOf(kept.sha);
    if (found < shown_)
        commits_->SelectOnly(CommitRow(found));
    else if (kept.top >= 0 && static_cast<size_t>(kept.top) < TopCount())
        commits_->SelectOnly(kept.top);
    else if (!filterChanged && kept.index >= 0 && shown_ > 0)
        commits_->SelectOnly(
            CommitRow(std::min(static_cast<size_t>(kept.index), shown_ - 1)));
    else
        commits_->SelectOnly(showWork_ || shown_ == 0 ? 0 : CommitRow(0));
    selectionKey_ = SelectionKey();
    ShowSelection();
    UpdatePosition();
}

void LogFrame::OpenFindDialog() {
    if (ShowFindDialog(this, find_)) StartFind(true);
}

void LogFrame::FindAgain(bool forward) {
    if (find_.what.empty())
        OpenFindDialog();
    else
        StartFind(forward);
}

void LogFrame::StartFind(bool forward) {
    if (!params_.loader) return;
    const long   row = SelectedIndex();
    CommitSearch search{row < 0 ? std::nullopt : std::optional<size_t>(row),
                        forward,
                        find_.wrapAround,
                        {}};
    finder_.Run(
        [loader = params_.loader, search, what = find_.what,
         matchCase = find_.matchCase](ProcessCanceller& cancel) mutable {
        search.match = [&](size_t i) {
            return CommitMatches(loader->Fetch(i, cancel), what, matchCase);
        };
        return SearchCommits(*loader, search, cancel);
    },
        [this](std::optional<size_t> found) {
        RefreshStatus();
        if (found)
            ShowFound(*found);
        else
            wxBell();
    });
    RefreshStatus();
}

void LogFrame::GoToCommit() {
    if (!params_.loader) return;
    const std::optional<std::wstring> revision = AskText(
        this, L"Go to commit", L"&Revision:", {}, [](const std::wstring& text) {
        return Trim(text).empty() ? std::wstring(L"Enter a revision.") : std::wstring();
    });
    if (!revision) return;
    finder_.Run(
        [loader = params_.loader, revision = Trim(*revision),
         cwd = params_.repo.cwd](ProcessCanceller& cancel) -> GitResult<size_t> {
        const GitResult<std::wstring> sha = ResolveCommit(revision, cwd, &cancel);
        if (!sha) return std::unexpected(sha.error());
        const std::optional<size_t> found = SearchCommits(
            *loader,
            {std::nullopt, true, false, [&](size_t i) { return loader->Sha(i) == *sha; }},
            cancel);
        if (!found) {
            return std::unexpected(
                GitError{L"Commit " + revision + L" is not in this log."});
        }
        return *found;
    },
        [this](const GitResult<size_t>& found) {
        RefreshStatus();
        if (found)
            ShowFound(*found);
        else
            ReportError(this, L"Go to commit", found.error());
    });
    RefreshStatus();
}

void LogFrame::ShowFound(size_t row) {
    if (row >= shown_) AppendLoadedCommits();
    if (row < shown_) commits_->SelectOnly(CommitRow(row));
}

void LogFrame::RebaseFromHere() {
    const std::optional<Commit> c = SelectedCommit();
    if (!c || params_.repo.workTree.empty()) return;
    RebaseWindowParams params;
    params.repo        = params_.repo;
    params.from        = c->fullSha;
    params.description = L"from " + c->shortSha;
    ShowRebaseWindow(params);
}

void LogFrame::EditFilter() {
    LogFilter filter = filter_;
    if (ShowFilterDialog(this, filter)) ApplyFilter(std::move(filter));
}

void LogFrame::ApplyFilter(LogFilter filter) {
    if (filter != filter_) StartReload(std::move(filter), false);
}

std::optional<ChangesDiff> LogFrame::DiffOfChanges(
    const std::vector<size_t>& rows) const {
    if (WorkSelected() && workShown_) {
        std::vector<StatusEntry> entries;
        for (size_t row : rows) {
            if (row < shownEntries_.size()) entries.push_back(shownEntries_[row]);
        }
        return ChangesDiff{
            L"working tree",
            {},
            WorkTreeDiff(entries, !work_.headSha.empty(), params_.repo.workTree)};
    }
    std::wstring origin;
    std::wstring sha;
    if (const StashEntry* s = SelectedStash()) {
        origin = s->name;
        sha    = s->sha;
    } else if (const std::optional<Commit> c = SelectedCommit()) {
        origin = c->shortSha;
        sha    = c->fullSha;
    } else {
        return std::nullopt;
    }

    std::vector<std::wstring> paths;
    for (size_t row : rows) {
        const FileChange& fc = changes_->Changes()[row];
        paths.push_back(fc.path);
        if (!fc.oldPath.empty() && fc.oldPath != fc.path) {
            paths.push_back(fc.oldPath);
        }
    }
    return ChangesDiff{origin,
                       {},
                       [sha, paths = std::move(paths),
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

void LogFrame::Rewrite(RewriteKind kind) {
    const std::optional<Commit> c = SelectedCommit();
    if (!c || params_.repo.workTree.empty() || workTask_.Running()) return;
    if (kind == RewriteKind::Drop &&
        !AskYesNo(this, L"Drop commit",
                  L"Remove " + c->shortSha + L" " + c->subject +
                      L" from the branch?\n\nUndo last rewrite (Ctrl+Z) brings it back.",
                  true)) {
        return;
    }
    workTask_.Run(
        [kind, sha = c->fullSha, cwd = params_.repo.workTree](ProcessCanceller&) {
        return PlanRewrite(kind, sha, CaptureTodoEditor, cwd);
    }, [this](GitResult<RewritePlan> plan) {
        RefreshStatus();
        if (!plan) {
            ReportError(this, L"Rewrite failed", plan.error());
            return;
        }
        std::wstring message;
        if (plan->kind == RewriteKind::Reword || plan->kind == RewriteKind::Squash) {
            const std::optional<std::wstring> edited = AskMessage(
                this,
                plan->kind == RewriteKind::Reword ? L"Reword commit"
                                                  : L"Squash into previous commit",
                L"&Message:", plan->message);
            if (!edited) return;
            if (plan->kind == RewriteKind::Reword &&
                TrimRight(*edited) == plan->message) {
                return;
            }
            message = *edited;
        }
        ApplyPlannedRewrite(std::move(*plan), std::move(message));
    });
    RefreshStatus();
}

void LogFrame::ApplyPlannedRewrite(RewritePlan plan, std::wstring message) {
    struct Applied {
        GitResult<>    result;
        OperationState operation;
    };
    workTask_.Run(
        [plan = std::move(plan), message = std::move(message),
         cwd    = params_.repo.workTree,
         gitDir = params_.repo.gitDir](ProcessCanceller&) mutable {
        if (const GitResult<UndoRecord> undo = RecordHead(RewriteName(plan.kind), cwd)) {
            SaveUndo(gitDir, *undo);
        }
        GitResult<> result = ApplyRewrite(std::move(plan), message, WriteTodoEditor, cwd);
        return Applied{std::move(result), LoadOperation(gitDir)};
    },
        [this](Applied applied) {
        RefreshStatus();
        if (applied.operation.operation != Operation::None)
            ShowConflictWindow(params_.repo);
        else if (!applied.result)
            ReportError(this, L"Rewrite failed", applied.result.error());
        NotifyRepositoryChanged();
    });
    RefreshStatus();
}

void LogFrame::UndoLastRewrite() {
    if (params_.repo.workTree.empty() || workTask_.Running()) return;
    const std::optional<UndoRecord> undo = LoadUndo(params_.repo.gitDir);
    if (!undo) {
        ShowError(this, L"Undo last rewrite", L"There is no rewrite to undo.");
        return;
    }
    if (LoadOperation(params_.repo.gitDir).operation != Operation::None) {
        ShowError(this, L"Undo last rewrite",
                  L"Finish or abort the operation in progress first.");
        return;
    }
    const std::wstring branch = undo->branch.empty() ? std::wstring(L"HEAD")
                                                     : undo->branch;
    if (!AskYesNo(this, L"Undo last rewrite",
                  L"Undo the last " + undo->action + L"? " + branch + L" returns to " +
                      undo->before.substr(0, 10) +
                      L".\n\nUncommitted changes are kept unless they conflict.",
                  true)) {
        return;
    }
    RunWorkAction(
        L"Undo failed",
        [record = *undo, cwd = params_.repo.workTree, gitDir = params_.repo.gitDir] {
        GitResult<> result = UndoRewrite(record, cwd);
        if (result) ClearUndo(gitDir);
        return result;
    }, L"Undone");
}

MenuEntries LogFrame::RebaseEntries() {
    const bool selected = SelectedIndex() >= 0;
    const bool rewrite  = selected && !params_.repo.workTree.empty() &&
                         !workTask_.Running();
    MenuEntries entries{
        {L"Rebase &interactively from here...\tCtrl+R", [this] { RebaseFromHere(); },
         selected                                                                                        },
        kMenuSeparator,
        {L"Re&word...\tCtrl+Shift+R",                   [this] { Rewrite(RewriteKind::Reword); }, rewrite},
        {L"&Squash into previous...\tCtrl+Shift+S",
         [this] { Rewrite(RewriteKind::Squash); },                                                rewrite},
        {L"&Fix up with staged changes\tCtrl+Shift+F",
         [this] { Rewrite(RewriteKind::Fixup); },                                                 rewrite},
        {L"&Drop...\tCtrl+Shift+Del",                   [this] { Rewrite(RewriteKind::Drop); },   rewrite},
        kMenuSeparator,
        {L"&Undo last rewrite...\tCtrl+Z",              [this] { UndoLastRewrite(); },
         !params_.repo.workTree.empty()                                                                  },
    };
    return entries;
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
    StartReload(filter_, true);
    ReloadTop();
}

void LogFrame::ReloadTop() {
    if (params_.repo.workTree.empty()) return;
    topLoader_.Run(
        [repo = params_.repo, args = params_.logArgs](ProcessCanceller& cancel) {
        return LoadTopState(repo, args, cancel);
    }, [this](TopState top) { ApplyTop(std::move(top)); });
}

void LogFrame::ApplyTop(TopState top) {
    if (!top.status) return;
    const bool         first    = !topLoaded_;
    const bool         wasWork  = WorkSelected();
    const StashEntry*  stash    = SelectedStash();
    const std::wstring stashSha = stash ? stash->sha : std::wstring();
    const long         index    = SelectedIndex();
    const bool         selected = commits_->SelectedRow() >= 0;
    const size_t       oldTop   = TopCount();
    const bool         oldWork  = showWork_;
    topLoaded_                  = true;
    showWork_                   = top.shows && (!top.status->entries.empty() ||
                              top.operation.operation != Operation::None);
    work_                       = std::move(*top.status);
    operation_                  = top.operation;
    stashes_                    = std::move(top.stashes);

    if (TopCount() == oldTop && showWork_ == oldWork) {
        for (size_t row = 0; row < TopCount(); ++row) {
            commits_->RefreshRow(static_cast<long>(row));
        }
    } else {
        commits_->ResetRows(RowCount());
        if (selected) {
            commits_->SelectOnly(RowAfterTopChange(first, wasWork, stashSha, index));
        }
    }
    if (std::wstring key = SelectionKey(); key != selectionKey_) {
        selectionKey_ = std::move(key);
        OnSelectionChanged();
    } else if (WorkSelected()) {
        ShowWorkTree();
    }
    ShowCommitMessage();
    UpdatePosition();
}

long LogFrame::RowAfterTopChange(bool first, bool wasWork, const std::wstring& stashSha,
                                 long index) const {
    if (wasWork || (first && index == 0 && showWork_)) return 0;
    if (!stashSha.empty()) {
        const auto found = std::ranges::find(stashes_, stashSha, &StashEntry::sha);
        if (found != stashes_.end()) {
            return static_cast<long>(found - stashes_.begin()) + (showWork_ ? 1 : 0);
        }
        return 0;
    }
    return index >= 0 ? CommitRow(static_cast<size_t>(index)) : 0;
}

std::vector<StatusEntry> LogFrame::SelectedEntries() const {
    std::vector<StatusEntry> entries;
    if (!WorkSelected() || !workShown_) return entries;
    for (size_t row : changes_->SelectedChangeRows()) {
        if (row < shownEntries_.size()) entries.push_back(shownEntries_[row]);
    }
    return entries;
}

void LogFrame::RunWorkAction(const wchar_t* failure, std::function<GitResult<>()> action,
                             std::wstring done, bool conflicts) {
    struct Outcome {
        GitResult<> result;
        bool        conflicted = false;
    };
    workTask_.Run(
        [action = std::move(action), conflicts,
         cwd    = params_.repo.workTree](ProcessCanceller& cancel) {
        Outcome outcome{action()};
        if (!outcome.result && conflicts) {
            const GitResult<WorkTreeStatus> status = LoadStatus(cwd, &cancel);
            outcome.conflicted = status && std::ranges::any_of(status->entries,
                                                               &StatusEntry::conflicted);
        }
        return outcome;
    },
        [this, failure, done = std::move(done)](Outcome outcome) {
        RefreshStatus();
        if (outcome.conflicted)
            ShowConflictWindow(params_.repo);
        else if (!outcome.result)
            ReportError(this, failure, outcome.result.error());
        else if (!done.empty())
            Announce(changes_, done);
        NotifyRepositoryChanged();
    });
    RefreshStatus();
}

void LogFrame::CommitChanges() {
    CommitWindowParams params{params_.repo, {}};
    if (FocusWithin(changes_)) {
        for (const StatusEntry& e : SelectedEntries()) params.checked.push_back(e.path);
    }
    ShowCommitWindow(params);
}

void LogFrame::StageSelected(bool stage) {
    std::vector<std::wstring> paths;
    for (const StatusEntry& e : SelectedEntries()) {
        if (stage ? e.HasUnstaged() : e.IsStaged()) {
            std::ranges::copy(EntryPaths(e), std::back_inserter(paths));
        }
    }
    if (paths.empty()) return;
    RunWorkAction(
        stage ? L"Stage failed" : L"Unstage failed",
        [paths, stage, hasHead = !work_.headSha.empty(), cwd = params_.repo.workTree] {
        return stage ? StagePaths(paths, cwd) : UnstagePaths(paths, hasHead, cwd);
    }, stage ? L"staged" : L"unstaged");
}

void LogFrame::ToggleStaged() {
    const std::vector<StatusEntry> entries = SelectedEntries();
    if (!entries.empty())
        StageSelected(std::ranges::any_of(entries, &StatusEntry::HasUnstaged));
}

void LogFrame::DiscardSelected() {
    std::vector<StatusEntry> entries = SelectedEntries();
    if (!AskDiscard(this, entries)) return;
    RunWorkAction(L"Discard failed",
                  [entries = std::move(entries), cwd = params_.repo.workTree] {
        return DiscardEntries(entries, cwd);
    });
}

void LogFrame::IgnoreSelected() {
    std::vector<std::wstring> paths;
    for (const StatusEntry& e : SelectedEntries()) {
        if (e.untracked) paths.push_back(e.path);
    }
    if (paths.empty()) return;
    RunWorkAction(L"Ignore failed", [paths, cwd = params_.repo.workTree] {
        return IgnorePaths(paths, cwd);
    });
}

void LogFrame::StashChanges(bool selected) {
    std::vector<std::wstring> paths;
    if (selected) {
        for (const StatusEntry& e : SelectedEntries()) {
            std::ranges::copy(EntryPaths(e), std::back_inserter(paths));
        }
        if (paths.empty()) return;
    }
    std::optional<StashRequest> request = AskStash(this, std::move(paths));
    if (!request) return;
    RunWorkAction(L"Stash failed",
                  [request = std::move(*request), cwd = params_.repo.workTree] {
        return PushStash(request, cwd);
    });
}

void LogFrame::ApplySelectedStash(bool pop) {
    const StashEntry* s = SelectedStash();
    if (!s) return;
    RunWorkAction(pop ? L"Pop stash failed" : L"Apply stash failed",
                  [name = s->name, pop, cwd = params_.repo.workTree] {
        return ApplyStash(name, pop, cwd);
    }, {}, true);
}

void LogFrame::DropSelectedStash() {
    const StashEntry* s = SelectedStash();
    if (!s ||
        !AskYesNo(this, L"Drop stash",
                  L"Drop " + s->name + L": " + s->subject + L"?\n\nIts changes are lost.",
                  true)) {
        return;
    }
    RunWorkAction(L"Drop stash failed", [name = s->name, cwd = params_.repo.workTree] {
        return DropStash(name, cwd);
    });
}

MenuEntries LogFrame::FileEntries() {
    const std::vector<StatusEntry> entries = SelectedEntries();
    const bool                     idle    = !workTask_.Running();
    const bool                     any     = idle && !entries.empty();
    const bool unstaged = idle && std::ranges::any_of(entries, &StatusEntry::HasUnstaged);
    const bool staged   = idle && std::ranges::any_of(entries, &StatusEntry::IsStaged);
    const bool untracked = idle && std::ranges::any_of(entries, &StatusEntry::untracked);
    return ScopedTo(
        changes_, {
                      {L"&Stage\tCtrl+S",           [this] { StageSelected(true); },  unstaged },
                      {L"&Unstage\tCtrl+U",         [this] { StageSelected(false); }, staged   },
                      {L"&Toggle staged\tSpace",    [this] { ToggleStaged(); },       any      },
                      {L"&Discard changes...\tDel", [this] { DiscardSelected(); },    any      },
                      {L"&Ignore",                  [this] { IgnoreSelected(); },     untracked},
                      {L"Stash selected &files...", [this] { StashChanges(true); },   any      },
    });
}

MenuEntries LogFrame::TopEntries() {
    const bool idle    = !workTask_.Running();
    const bool changes = idle && showWork_ && !work_.entries.empty();
    const bool stash   = idle && SelectedStash() != nullptr;
    const bool pending = operation_.operation != Operation::None ||
                         std::ranges::any_of(work_.entries, &StatusEntry::conflicted);
    MenuEntries entries{
        {L"Stash a&ll changes...", [this] { StashChanges(false); },              changes},
        {L"Appl&y stash",          [this] { ApplySelectedStash(false); },        stash  },
        {L"&Pop stash",            [this] { ApplySelectedStash(true); },         stash  },
        {L"Dr&op stash...\tDel",   [this] { DropSelectedStash(); },              stash  },
        {L"&Resolve conflicts...", [this] { ShowConflictWindow(params_.repo); },
         showWork_ && pending                                                           },
    };
    entries[3].scope = commits_;
    return entries;
}

}

int ShowLogWindow(const RepoContext& repo, std::wstring query,
                  std::vector<std::wstring> logArgs, CommitList log) {
    (new LogFrame({repo, std::move(query), std::move(logArgs), std::move(log.loader)}))
        ->Present();
    return 0;
}

}
