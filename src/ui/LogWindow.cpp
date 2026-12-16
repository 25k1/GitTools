#include "ui/LogWindow.hpp"

#include "ui/LogFrame.hpp"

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
#include "ui/FilterDialog.hpp"
#include "ui/FindDialog.hpp"
#include "ui/ForgeBrowse.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/LogTopRows.hpp"
#include "ui/RebaseWindow.hpp"
#if GITTOOLS_FORGE
#include "ui/ChecksWindow.hpp"
#include "ui/PullRequestWindow.hpp"
#endif
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"
#include "ui/WorkTreeActions.hpp"

#include <wx/panel.h>
#include <wx/statusbr.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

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

constexpr auto    kTopRefreshGap    = std::chrono::seconds(2);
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

}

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
    Track(browser_);
    find_.wrapAround = ConfigGetBool(kWrapAroundKey, false);
    find_.matchCase  = ConfigGetBool(kMatchCaseKey, false);

    wxPanel* panel = Panel();
    AddLabel(L"&Commits");
    commits_ = new VirtualList(
        panel, false, kCommitColumns,
        [this](long row, long column) { return CommitCell(row, column); });
    AddPane(commits_, 36);
#if GITTOOLS_FORGE
    checks_ = std::make_unique<CheckCache>(this, params_.repo.root,
                                           [this] { commits_->Refresh(); });
    refs_   = std::make_unique<RefOpener>(this, params_.repo);
#endif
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
        if (event.GetActive() && topLoaded_ &&
            std::chrono::steady_clock::now() - topRequested_ >= kTopRefreshGap) {
            ReloadTop();
        }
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
         AppendGroup(
             AppendGroup(AppendGroup({{L"&Undo last rewrite...\tCtrl+Z",
                                       [this] { UndoLastRewrite(); },
                                       !params_.repo.workTree.empty()}},
         AppendGroup(CommitEntries(), MessageEntries())),
         changes_->EditEntries()),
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
#if GITTOOLS_FORGE
             kMenuSeparator,
             {L"&Pull requests",
              [this] { ShowPullRequestWindow({params_.repo, false}); }},
#endif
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
    const long top = SelectedTop();
    return top < 0 ? nullptr : top_.StashAt(static_cast<size_t>(top));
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
        case kCommitChecks:
#if GITTOOLS_FORGE
            return c.loading ? std::wstring() : checks_->Text(c.fullSha);
#else
            return {};
#endif
        case kCommitColumnCount: break;
    }
    return {};
}

std::wstring LogFrame::TopCell(size_t row, long column) const {
    const StashEntry* stash  = top_.StashAt(row);
    const bool        counts = column == kCommitInsertions || column == kCommitDeletions;
    if (!stash || !counts) return top_.Cell(row, column);
    if (stash->sha != detail_.sha || static_cast<long>(row) != commits_->SelectedRow()) {
        return {};
    }
    return std::to_wstring(column == kCommitInsertions ? detailStat_.insertions
                                                       : detailStat_.deletions);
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
        text = top_.Summary();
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
        commits_->SelectOnly(top_.ShowsWork() || shown_ == 0 ? 0 : CommitRow(0));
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
        return ChangesDiff{L"working tree",
                           {},
                           WorkTreeDiff(entries, top_.HasHead(), params_.repo.workTree),
                           {}};
    }
    std::wstring origin;
    std::wstring sha;
    std::wstring revision;
    if (const StashEntry* s = SelectedStash()) {
        origin = s->name;
        sha    = s->sha;
    } else if (const std::optional<Commit> c = SelectedCommit()) {
        origin   = c->shortSha;
        sha      = c->fullSha;
        revision = sha;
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
    },
                       revision};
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

void LogFrame::OpenCommitInBrowser() {
#if GITTOOLS_FORGE
    if (SelectedIndex() < 0) return;
    OpenForgePage(this, browser_, params_.repo.root, {},
                  [sha = SelectedSha()](const ForgeTarget& target, ProcessCanceller&) {
        return GitResult<std::wstring>(CommitUrl(target.kind, target.repo, sha));
    });
#endif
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
#if GITTOOLS_FORGE
    entries.push_back(kMenuSeparator);
    entries.push_back({L"Open commit in &browser\tCtrl+Shift+B",
                       [this] { OpenCommitInBrowser(); }, selected});
    entries.push_back({L"Show chec&ks\tCtrl+Shift+K", [this] {
        if (const std::wstring sha = SelectedSha(); !sha.empty() && SelectedIndex() >= 0)
            ShowChecksWindow({params_.repo, sha, {}});
    }, selected});
#endif
    return ScopedTo(commits_, std::move(entries));
}

MenuEntries LogFrame::MessageEntries() {
#if GITTOOLS_FORGE
    return refs_->Entries(message_);
#else
    return {};
#endif
}

void LogFrame::Reload() {
#if GITTOOLS_FORGE
    checks_->Clear();
#endif
    StartReload(filter_, true);
    ReloadTop();
}

int ShowLogWindow(const RepoContext& repo, std::wstring query,
                  std::vector<std::wstring> logArgs, CommitList log) {
    (new LogFrame({repo, std::move(query), std::move(logArgs), std::move(log.loader)}))
        ->Present();
    return 0;
}

}
