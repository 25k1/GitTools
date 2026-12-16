#pragma once

#include "git/Config.hpp"
#include "git/Git.hpp"
#include "git/Rebase.hpp"
#include "git/WorkTree.hpp"
#include "util/RowCache.hpp"

#include "ui/BackgroundTask.hpp"
#include "ui/ChangeList.hpp"
#if GITTOOLS_FORGE
#include "ui/CheckCache.hpp"
#include "ui/ForgeRefs.hpp"
#endif
#include "ui/FindDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/LogTopRows.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/timer.h>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class wxTextCtrl;

namespace git_tools {

inline constexpr size_t kCachedRows = 2048;

struct LogWindowParams {
    RepoContext                   repo;
    std::wstring                  query;
    std::vector<std::wstring>     logArgs;
    std::shared_ptr<CommitLoader> loader;
};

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
    size_t TopCount() const { return top_.Count(); }
    size_t RowCount() const { return TopCount() + CommitCount(); }
    long   CommitRow(size_t index) const { return static_cast<long>(TopCount() + index); }

    long SelectedIndex() const;
    long SelectedTop() const { return RowWithin(commits_->SelectedRow(), TopCount()); }
    bool WorkSelected() const {
        return SelectedTop() >= 0 && top_.IsWork(static_cast<size_t>(SelectedTop()));
    }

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
    void                       OpenCommitInBrowser();
    MenuEntries                CommitEntries();
    MenuEntries                MessageEntries();
    void                       Reload();

    LogWindowParams                       params_;
    std::unique_ptr<CommitStatsLoader>    stats_;
    mutable long                          statsBlankRow_ = -1;
    VirtualList*                          commits_       = nullptr;
    wxTextCtrl*                           message_       = nullptr;
    ChangeList*                           changes_       = nullptr;
    std::wstring                          messageShown_;
    size_t                                shown_ = 0;
    CommitDetails                         detail_;
    CommitStat                            detailStat_;
    wxTimer                               loadTimer_;
    int                                   debounceMs_  = DebounceMs();
    bool                                  loadPending_ = false;
    LogFilter                             filter_;
    std::wstring                          branchLabel_;
    mutable RowCache<Commit>              rows_{kCachedRows};
    CommitDetailsLoader                   detailLoader_;
    BackgroundTask                        reload_{this};
    BackgroundTask                        copier_{this};
    FindParams                            find_;
    BackgroundTask                        finder_{this};
    TopRows                               top_;
    bool                                  topLoaded_ = false;
    bool                                  workShown_ = false;
    std::vector<StatusEntry>              shownEntries_;
    std::wstring                          selectionKey_;
    std::chrono::steady_clock::time_point topRequested_;
    BackgroundTask                        topLoader_{this};
    BackgroundTask                        workTask_{this};
    BackgroundTask                        browser_{this};
#if GITTOOLS_FORGE
    std::unique_ptr<CheckCache> checks_;
    std::unique_ptr<RefOpener>  refs_;
#endif
};

}
