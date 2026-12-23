#include "ui/RebaseWindow.hpp"

#include "git/Config.hpp"
#include "git/WorkTree.hpp"
#include "util/Encoding.hpp"
#include "util/System.hpp"
#include "util/Text.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/Columns.hpp"
#include "ui/ConflictWindow.hpp"
#include "ui/DiffWindow.hpp"
#include "ui/FormDialog.hpp"
#include "ui/ListView.hpp"
#include "ui/ToolFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/statusbr.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace git_tools {

namespace {

constexpr int kStatusWidths[] = {-2, -1};

struct ActionCommand {
    TodoAction     action;
    const wchar_t* label;
};

constexpr std::array<ActionCommand, 6> kActionCommands = {
    {
     {TodoAction::Pick, L"&Pick\tCtrl+Shift+P"},
     {TodoAction::Reword, L"&Reword\tCtrl+Shift+R"},
     {TodoAction::Edit, L"&Edit (stop after it)\tCtrl+Shift+E"},
     {TodoAction::Squash, L"&Squash into previous\tCtrl+Shift+S"},
     {TodoAction::Fixup, L"&Fixup into previous\tCtrl+Shift+F"},
     {TodoAction::Drop, L"&Drop\tCtrl+Shift+D"},
     }
};

enum class Place { Up, Down, Top, Bottom };

std::wstring FirstWord(const std::wstring& raw) {
    return raw.substr(0, raw.find(L' '));
}

struct Started {
    GitResult<>    result;
    OperationState operation;
};

class RebaseFrame : public ToolFrame {
public:
    explicit RebaseFrame(RebaseWindowParams params);

protected:
    std::vector<MenuSection> Menus() override;
    std::wstring             StatusText() const override;
    void OnOptionsChanged() override { letterNav_ = ConfigGetBool(kLetterNavKey, true); }

private:
    bool EditorMode() const { return !params_.todoFile.empty(); }

    TodoItem*    SelectedItem();
    long         SelectedIndex() const;
    std::wstring Cell(long row, long column) const;
    MenuEntries  ListEntries();

    RebaseOptions CurrentOptions() const;
    void          Load();
    void          ShowItems(GitResult<std::vector<TodoItem>> items);
    void          OnOptionChanged(wxCheckBox* box, const wchar_t* key, bool rebuild);
    void          ShowMessage();
    void          UpdatePosition();

    void SetAction(TodoAction action);
    void MoveSelected(Place move);
    void ViewCommit();
    void ToggleLetterNavigation();
    void OnListKey(wxKeyEvent& event);

    void                                 Accept();
    std::optional<std::vector<TodoItem>> AskSquashMessages();
    void                                 FinishStart(Started started);
    void                                 WriteTodoFile(const std::wstring& text);

    RebaseWindowParams    params_;
    std::vector<TodoItem> items_;
    bool                  loaded_     = false;
    bool                  modified_   = false;
    bool                  busy_       = false;
    bool                  answered_   = false;
    bool                  letterNav_  = ConfigGetBool(kLetterNavKey, true);
    VirtualList*          list_       = nullptr;
    wxTextCtrl*           message_    = nullptr;
    wxCheckBox*           autosquash_ = nullptr;
    wxCheckBox*           autostash_  = nullptr;
    wxCheckBox*           updateRefs_ = nullptr;
    wxCheckBox*           keepBase_   = nullptr;
    BackgroundTask        loader_{this};
    BackgroundTask        task_{this};
};

RebaseFrame::RebaseFrame(RebaseWindowParams params)
    : ToolFrame(L"", wxSize(900, 700), kRebaseWindowKey), params_(std::move(params)) {
    SetTitle(L"gittools - rebase " + params_.description + L" - " + params_.repo.root);
    GetStatusBar()->SetFieldsCount(2, kStatusWidths);
    wxPanel* panel = Panel();

    AddLabel(L"&Commits (oldest first)");
    list_ = new VirtualList(panel, false, kTodoColumns,
                            [this](long row, long column) { return Cell(row, column); });
    AddPane(list_, 45);
    AddLabel(L"&Message");
    message_ = new wxTextCtrl(panel, wxID_ANY, wxEmptyString, wxDefaultPosition,
                              wxDefaultSize, wxTE_MULTILINE);
    AddPane(message_, 25);

    if (!EditorMode()) {
        auto*      options = new wxPanel(panel);
        auto*      row     = new wxBoxSizer(wxHORIZONTAL);
        const auto add     = [&](const wchar_t* label, const wchar_t* key) {
            wxCheckBox* box = CreateCheckBox(options, label, ConfigGetBool(key, false));
            row->Add(box, 0, wxRIGHT, FromDIP(12));
            return box;
        };
        autosquash_ = add(L"A&utosquash", kRebaseAutosquashKey);
        autostash_  = add(L"Autos&tash", kRebaseAutostashKey);
        updateRefs_ = add(L"Up&date refs", kRebaseUpdateRefsKey);
        keepBase_   = add(L"&Keep base", kRebaseKeepBaseKey);
        keepBase_->Enable(params_.from.empty() && !params_.options.root);
        options->SetSizer(row);
        AddPane(options, 0);
        autosquash_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            OnOptionChanged(autosquash_, kRebaseAutosquashKey, true);
        });
        autostash_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            OnOptionChanged(autostash_, kRebaseAutostashKey, false);
        });
        updateRefs_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            OnOptionChanged(updateRefs_, kRebaseUpdateRefsKey, true);
        });
        keepBase_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            OnOptionChanged(keepBase_, kRebaseKeepBaseKey, true);
        });
    }

    auto* buttons = new wxPanel(panel);
    auto* bar     = new wxBoxSizer(wxHORIZONTAL);
    auto* accept  = new wxButton(buttons, wxID_ANY, L"&Start rebase");
    bar->Add(accept);
    buttons->SetSizer(bar);
    AddPane(buttons, 0);
    FinishLayout(list_, 20);
    PrepareAnnouncements(this);

    accept->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Accept(); });
    list_->WhenSelected([this] {
        ShowMessage();
        UpdatePosition();
    });
    list_->WhenActivated([this] { ViewCommit(); });
    list_->WhenContextMenu(
        [this](const wxPoint& at) { ShowPopupMenu(list_, at, ListEntries()); });
    list_->Bind(wxEVT_KEY_DOWN, &RebaseFrame::OnListKey, this);
    message_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
        TodoItem* item = SelectedItem();
        if (!item || !TakesMessage(item->action)) return;
        item->message = NormalizeLF(message_->GetValue().ToStdWstring());
        modified_     = true;
    });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& event) {
        if (EditorMode() && !answered_) WriteTodoFile({});
        event.Skip();
    });
    Track(loader_);
    Track(task_);
    Load();
    Finish(list_);
}

std::vector<MenuSection> RebaseFrame::Menus() {
    MenuEntries file = {
        {L"&Start rebase\tCtrl+Enter", [this] { Accept(); }, !busy_},
    };
    MenuEntries view = {
        {L"&Letter navigation", [this] { ToggleLetterNavigation(); }, true, true,
         letterNav_},
        {L"Re&build list\tF5", [this] { Load(); }, !EditorMode()},
    };
    return {
        {L"&File",   FileMenu(std::move(file))},
        {L"&Rebase", ListEntries()            },
        {L"&View",   std::move(view)          },
    };
}

std::wstring RebaseFrame::StatusText() const {
    return busy_ ? std::wstring(L"Working...") : ToolFrame::StatusText();
}

long RebaseFrame::SelectedIndex() const {
    return RowWithin(list_->SelectedRow(), items_.size());
}

TodoItem* RebaseFrame::SelectedItem() {
    const long row = SelectedIndex();
    return row < 0 ? nullptr : &items_[static_cast<size_t>(row)];
}

std::wstring RebaseFrame::Cell(long row, long column) const {
    if (RowWithin(row, items_.size()) < 0) return {};
    const TodoItem& item = items_[static_cast<size_t>(row)];
    switch (static_cast<TodoColumn>(column)) {
        case kTodoAction:
            return item.IsCommit() ? ActionName(item.action) : FirstWord(item.raw);
        case kTodoSubject: {
            if (!item.IsCommit()) return item.subject;
            const std::wstring subject = item.original.empty()
                                             ? item.subject
                                             : item.original.substr(
                                                   0, item.original.find(L'\n'));
            return subject;
        }
        case kTodoHash:        return item.sha;
        case kTodoColumnCount: break;
    }
    return {};
}

MenuEntries RebaseFrame::ListEntries() {
    const long  row    = SelectedIndex();
    const bool  commit = row >= 0 && items_[static_cast<size_t>(row)].IsCommit();
    const bool  last   = row >= 0 && static_cast<size_t>(row) + 1 == items_.size();
    MenuEntries entries;
    for (const ActionCommand& command : kActionCommands) {
        entries.push_back({command.label, [this, action = command.action] {
            SetAction(action);
        }, commit});
    }
    entries.push_back(kMenuSeparator);
    entries.push_back(
        {L"Move &up\tAlt+Up", [this] { MoveSelected(Place::Up); }, row > 0});
    entries.push_back({L"Move do&wn\tAlt+Down", [this] { MoveSelected(Place::Down); },
                       row >= 0 && !last});
    entries.push_back(
        {L"Move to &top\tAlt+Home", [this] { MoveSelected(Place::Top); }, row > 0});
    entries.push_back({L"Move to &bottom\tAlt+End",
                       [this] { MoveSelected(Place::Bottom); }, row >= 0 && !last});
    entries.push_back(kMenuSeparator);
    entries.push_back({L"&View commit\tEnter", [this] { ViewCommit(); }, commit});
    return ScopedTo(list_, std::move(entries));
}

RebaseOptions RebaseFrame::CurrentOptions() const {
    RebaseOptions options = params_.options;
    if (EditorMode()) return options;
    options.autosquash = autosquash_->GetValue();
    options.autostash  = autostash_->GetValue();
    options.updateRefs = updateRefs_->GetValue();
    options.keepBase   = keepBase_->IsEnabled() && keepBase_->GetValue();
    return options;
}

void RebaseFrame::Load() {
    busy_ = true;
    RefreshStatus();
    if (EditorMode()) {
        loader_.Run([file = params_.todoFile, cwd = params_.repo.cwd](ProcessCanceller&) {
            std::vector<TodoItem> items = ParseTodo(Utf8ToWide(ReadFileBytes(file)));
            if (GitResult<> loaded = LoadTodoMessages(items, cwd); !loaded) {
                return GitResult<std::vector<TodoItem>>(std::unexpected(loaded.error()));
            }
            return GitResult<std::vector<TodoItem>>(std::move(items));
        }, [this](GitResult<std::vector<TodoItem>> items) {
            ShowItems(std::move(items));
        });
        return;
    }
    loader_.Run(
        [options = CurrentOptions(), from = params_.from,
         cwd = params_.repo.cwd](ProcessCanceller&) mutable {
        if (!from.empty()) {
            options.upstream = GitOutput({L"rev-parse", L"--verify", L"-q", from + L"^"},
                                         cwd);
            options.root     = options.upstream.empty();
        }
        return ProbeTodo(options, CaptureTodoEditor, cwd);
    },
        [this](GitResult<std::vector<TodoItem>> items) { ShowItems(std::move(items)); });
}

void RebaseFrame::ShowItems(GitResult<std::vector<TodoItem>> items) {
    busy_ = false;
    RefreshStatus();
    if (!items) {
        ReportError(this, L"Rebase", items.error());
        if (!loaded_) Close();
        return;
    }
    loaded_   = true;
    items_    = std::move(*items);
    modified_ = false;
    list_->ResetRows(items_.size());
    if (!items_.empty()) list_->SelectOnly(0);
    ShowMessage();
    UpdatePosition();
    if (items_.empty()) SetStatusText(L"Nothing to rebase", 1);
}

void RebaseFrame::OnOptionChanged(wxCheckBox* box, const wchar_t* key, bool rebuild) {
    ConfigSetBool(key, box->GetValue());
    if (!rebuild) return;
    if (modified_ &&
        !AskYesNo(this, L"Rebase",
                  L"Rebuild the list for the new option?\n\nYour changes to the "
                  L"list will be lost.")) {
        return;
    }
    Load();
}

void RebaseFrame::ShowMessage() {
    const TodoItem* item = SelectedItem();
    std::wstring    text;
    bool            editable = false;
    if (item) {
        editable = TakesMessage(item->action);
        text = !item->IsCommit() ? item->raw : editable ? item->message : item->original;
    }
    message_->ChangeValue(NativeLineEnds(text));
    message_->SetEditable(editable);
}

void RebaseFrame::UpdatePosition() {
    const long row = SelectedIndex();
    if (row < 0) {
        SetStatusText(std::to_wstring(items_.size()) + L" steps", 1);
        return;
    }
    std::wstring text = L"step " + std::to_wstring(row + 1) + L" of " +
                        std::to_wstring(items_.size());
    if (items_[static_cast<size_t>(row)].action == TodoAction::Squash) {
        text += L", combined with the commit above";
    }
    SetStatusText(text, 1);
}

void RebaseFrame::SetAction(TodoAction action) {
    TodoItem* item = SelectedItem();
    if (!item || !item->IsCommit()) return;
    if (item->action != action) {
        item->action = action;
        modified_    = true;
        list_->RefreshRow(SelectedIndex());
        ShowMessage();
        UpdatePosition();
    }
    Announce(list_, ActionName(action));
}

void RebaseFrame::MoveSelected(Place move) {
    const long row = SelectedIndex();
    if (row < 0) return;
    const size_t from = static_cast<size_t>(row);
    const size_t last = items_.size() - 1;
    size_t       to   = from;
    switch (move) {
        case Place::Up:     to = from == 0 ? 0 : from - 1; break;
        case Place::Down:   to = std::min(from + 1, last); break;
        case Place::Top:    to = 0; break;
        case Place::Bottom: to = last; break;
    }
    if (to == from) return;
    const auto at = [this](size_t i) {
        return items_.begin() + static_cast<std::ptrdiff_t>(i);
    };
    if (to < from)
        std::rotate(at(to), at(from), at(from + 1));
    else
        std::rotate(at(from), at(from + 1), at(to + 1));
    modified_ = true;
    for (size_t i = std::min(from, to); i <= std::max(from, to); ++i) {
        list_->RefreshRow(static_cast<long>(i));
    }
    list_->SelectOnly(static_cast<long>(to));
}

void RebaseFrame::ViewCommit() {
    const TodoItem* item = SelectedItem();
    if (!item || !item->IsCommit()) return;
    DiffWindowParams p;
    p.title    = L"Diff: " + item->sha + L" " + item->subject;
    p.workTree = params_.repo.workTree;
    p.load     = [sha = item->fullSha.empty() ? item->sha : item->fullSha,
              cwd = params_.repo.cwd](ProcessCanceller& cancel) {
        return LoadCommitDiff(sha, cwd, &cancel);
    };
    ShowDiffWindow(this, p);
}

void RebaseFrame::ToggleLetterNavigation() {
    letterNav_ = !letterNav_;
    ConfigSetBool(kLetterNavKey, letterNav_);
    Announce(list_, letterNav_ ? L"Letter navigation on" : L"Letter navigation off");
}

void RebaseFrame::OnListKey(wxKeyEvent& event) {
    if (!letterNav_ && event.GetModifiers() == wxMOD_NONE) {
        const int key = event.GetKeyCode();
        if (key >= 'A' && key <= 'Z') {
            if (const std::optional<TodoAction> action = ActionFromLetter(
                    static_cast<wchar_t>(key))) {
                SetAction(*action);
                return;
            }
        }
    }
    event.Skip();
}

void RebaseFrame::Accept() {
    if (busy_) return;
    if (const std::wstring problem = CheckTodo(items_); !problem.empty()) {
        ShowError(this, L"Rebase", problem);
        list_->SetFocus();
        return;
    }
    std::optional<std::vector<TodoItem>> items = AskSquashMessages();
    if (!items) return;
    if (EditorMode()) {
        WriteTodoFile(FormatTodo(*items, TempMessageStore));
        answered_ = true;
        Close();
        return;
    }
    busy_ = true;
    RefreshStatus();
    task_.Run(
        [options = CurrentOptions(), items = std::move(*items), from = params_.from,
         cwd    = params_.repo.cwd,
         gitDir = params_.repo.gitDir](ProcessCanceller&) mutable {
        if (!from.empty()) {
            options.upstream = GitOutput({L"rev-parse", L"--verify", L"-q", from + L"^"},
                                         cwd);
            options.root     = options.upstream.empty();
        }
        if (const GitResult<UndoRecord> undo = RecordHead(L"rebase", cwd))
            SaveUndo(gitDir, *undo);
        GitResult<> result = StartRebase(options, items, WriteTodoEditor, cwd);
        return Started{std::move(result), LoadOperation(gitDir)};
    },
        [this](Started started) { FinishStart(std::move(started)); });
}

std::optional<std::vector<TodoItem>> RebaseFrame::AskSquashMessages() {
    std::vector<TodoItem> items = items_;
    for (size_t head : SquashHeads(items)) {
        const std::optional<std::wstring> message = AskMessage(
            this, L"Squash into " + items[head].sha + L" " + items[head].subject,
            L"&Message:", GroupMessage(items, head));
        if (!message) return std::nullopt;
        items[head].combined = NormalizeLF(*message);
    }
    return items;
}

void RebaseFrame::FinishStart(Started started) {
    busy_ = false;
    RefreshStatus();
    NotifyRepositoryChanged();
    if (started.operation.operation != Operation::None) {
        ShowConflictWindow(params_.repo);
        Close();
        return;
    }
    if (!started.result) {
        ReportError(this, L"Rebase failed", started.result.error());
        return;
    }
    Close();
}

void RebaseFrame::WriteTodoFile(const std::wstring& text) {
    if (!WriteFileBytes(params_.todoFile, WideToUtf8(text))) {
        ShowError(this, L"Rebase", L"Could not write " + params_.todoFile + L".");
    }
}

}

void ShowRebaseWindow(const RebaseWindowParams& params) {
    (new RebaseFrame(params))->Present();
}

}
