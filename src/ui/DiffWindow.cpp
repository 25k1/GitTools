#include "audio/Audio.hpp"
#include "git/Config.hpp"
#include "git/Diff.hpp"
#include "ui/Shell.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"
#include "util/TextSearch.hpp"

#include "ui/DiffWindow.hpp"

#include "ui/DiffReview.hpp"

#include "ui/Announce.hpp"
#include "ui/App.hpp"
#include "ui/BackgroundTask.hpp"
#include "ui/FindDialog.hpp"
#include "ui/ForgeBrowse.hpp"
#include "ui/FormDialog.hpp"
#include "ui/MenuFrame.hpp"
#include "ui/Widgets.hpp"

#include <wx/font.h>
#include <wx/sizer.h>
#include <wx/utils.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <limits>
#include <map>
#include <vector>

namespace git_tools {

namespace {

bool IsCaretMoveKey(int key) {
    switch (key) {
        case WXK_UP:
        case WXK_DOWN:
        case WXK_LEFT:
        case WXK_RIGHT:
        case WXK_HOME:
        case WXK_END:
        case WXK_PAGEUP:
        case WXK_PAGEDOWN: return true;
        default:           return false;
    }
}

std::vector<std::wstring> SourceLines(std::wstring_view text) {
    std::vector<std::wstring> lines;
    ForEachLine(text, [&](std::wstring_view line) {
        std::erase(lines.emplace_back(line), L'\r');
    });
    return lines;
}

struct DisplayLine {
    size_t source = 0;
    size_t start  = 0;
    size_t prefix = 0;
    size_t note   = 0;
};

constexpr wchar_t kContinuation[] = L"> ";
constexpr wchar_t kNoteIndent[]   = L"    ";
constexpr size_t  kNoteStart      = std::numeric_limits<size_t>::max();

struct SourcePos {
    size_t line   = 0;
    size_t column = 0;
};

class DiffFrame : public MenuFrame {
public:
    DiffFrame(wxWindow* owner, const DiffWindowParams& params);
    ~DiffFrame() override;

protected:
    std::vector<MenuSection> Menus() override;
    void                     OnOptionsChanged() override;

private:
    bool        CaretXY(long& column, long& line) const;
    long        CaretLine() const;
    bool        CaretSource(SourcePos& pos) const;
    size_t      Hidden(size_t line) const;
    bool        ToSource(long position, SourcePos& pos) const;
    long        FromSource(const SourcePos& pos) const;
    size_t      SourceColumn(const SourcePos& pos, bool withMarkers) const;
    bool        HasSelection() const;
    MenuEntries CopyEntries();
    MenuEntries EditorEntries();
    void        SetDiff(std::wstring_view text);
    void        ShowDiffText();
    void        Rerender(bool markers, size_t wrapWidth);
    void        ToggleMarkers();
    void        GoHome();
    void        UpdateLineStatus(long line);
    void        CheckCaretLineAndPlay();
    bool        FindInDiff(bool forward);
    void        FindAgain(bool forward);
    void        OpenFindDialog();
    bool        EditableFileAtCaret(DiffLocation& loc, std::wstring& path) const;
    void        OpenEditor(bool atLine);
    bool        BrowsableFileAtCaret(DiffLocation& loc) const;
    void        OpenFileInBrowser();
    void        CopyText(bool withMarkers);
    MenuEntries NavigateEntries();
    void        JumpTo(const std::vector<size_t>& marks, bool forward);
    void        GoToSourceLine(size_t line);
    void        GoToLine();
    void        ShowContextMenu(wxPoint at);
    void        OnKeyDown(wxKeyEvent& event);
    void        PlaceNotes();
    void        OnReviewChanged();
    std::optional<DiffLineRef> LineAtCaret() const;
    std::wstring               NoteAtCaret() const;
    MenuEntries                ReviewEntries();
    void                       JumpToNote(bool forward);

    std::wstring                          diff_;
    std::wstring                          workTree_;
    std::wstring                          revision_;
    std::vector<FileDiff>                 files_;
    std::vector<DiffLineNumber>           numbers_;
    std::shared_ptr<DiffReview>           review_;
    std::vector<DiffNote>                 notes_;
    std::map<size_t, std::vector<size_t>> notesAt_;
    wxTextCtrl*                           edit_      = nullptr;
    long                                  lastLine_  = -1;
    bool                                  markers_   = true;
    size_t                                wrapWidth_ = 0;
    std::vector<std::wstring>             source_;
    std::vector<size_t>                   markerWidths_;
    std::vector<DisplayLine>              layout_;
    DiffLandmarks                         landmarks_;
    std::wstring                          text_;
    FindParams                            find_;
    BackgroundTask                        task_{this};
    BackgroundTask                        browser_{this};
    std::chrono::steady_clock::time_point keyMenuClosed_;
};

DiffFrame::DiffFrame(wxWindow* owner, const DiffWindowParams& params)
    : MenuFrame(owner, params.title, wxSize(1030, 780), kDiffWindowKey),
      workTree_(params.workTree),
      revision_(params.revision),
      review_(params.review) {
    find_.wrapAround = ConfigGetBool(kWrapAroundKey, false);
    find_.matchCase  = ConfigGetBool(kMatchCaseKey, false);
    markers_         = ConfigGetBool(kDiffMarkersKey, true);
    wrapWidth_       = static_cast<size_t>(LineWrapWidth());
    PrepareSounds({Sound::LineInserted, Sound::LineDeleted, Sound::ReviewThread});

    edit_ = CreateReadOnlyText(this,
                               wxTE_DONTWRAP | wxHSCROLL | wxTE_PROCESS_TAB | wxTE_RICH2);
    wxFontInfo font(10.5);
    font.Family(wxFONTFAMILY_TELETYPE);
#ifdef _WIN32
    font.FaceName(L"Consolas");
#endif
    edit_->SetFont(wxFont(font));
    CreateStatusBar();
    if (params.load) {
        SetReadOnlyText(edit_, L"Loading...");
        task_.Run(params.load, [this](GitResult<std::wstring> diff) {
            if (!diff) {
                ReportError(this, L"Diff", diff.error());
                Close();
                return;
            }
            SetDiff(*diff);
        });
    } else {
        SetDiff(params.diffText);
    }
    Track(task_);
    Track(browser_);
    if (review_) {
        review_->Attach(this, [this] { OnReviewChanged(); });
        OnReviewChanged();
    }

    auto* sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(edit_, 1, wxEXPAND);
    SetSizer(sizer);

    PrepareAnnouncements(this);
    edit_->Bind(wxEVT_KEY_DOWN, &DiffFrame::OnKeyDown, this);
    DropNativeContextMenu(edit_);
    edit_->Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& event) {
        const bool fromKeyboard = event.GetPosition() == wxDefaultPosition;
        if (fromKeyboard && std::chrono::steady_clock::now() - keyMenuClosed_ <
                                std::chrono::milliseconds(500)) {
            return;
        }
        ShowContextMenu(event.GetPosition());
    });
    edit_->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& event) {
        event.Skip();
        CallAfter([this] { CheckCaretLineAndPlay(); });
    });
    Finish(edit_);
}

DiffFrame::~DiffFrame() {
    if (review_) review_->Detach();
    CloseAudio();
}

std::vector<MenuSection> DiffFrame::Menus() {
    std::vector<MenuSection> menus = {
        {L"&File", FileMenu(EditorEntries())},
        {L"&Edit",
         AppendGroup(CopyEntries(),
         {
                         {L"&Find...\tCtrl+F", [this] { OpenFindDialog(); }},
                         {L"Find &next\tF3", [this] { FindAgain(true); }},
                         {L"Find &previous\tShift+F3", [this] { FindAgain(false); }},
                     })},
        {L"&View",
         {
             {L"Show + and - &markers\tCtrl+I", [this] { ToggleMarkers(); }, true, true,
              markers_},
         }},
        {L"&Navigate", NavigateEntries()},
    };
    if (review_) menus.push_back({L"&Review", ReviewEntries()});
    return menus;
}

MenuEntries DiffFrame::NavigateEntries() {
    const auto jump = [this](const std::vector<size_t> DiffLandmarks::*marks,
                             bool                                      forward) {
        return [this, marks, forward] { JumpTo(landmarks_.*marks, forward); };
    };
    MenuEntries entries = {
        {L"Next &hunk\tH",             jump(&DiffLandmarks::hunks,   true) },
        {L"Previous h&unk\tShift+H",   jump(&DiffLandmarks::hunks,   false)},
        {L"Next &file\tF",             jump(&DiffLandmarks::files,   true) },
        {L"Previous f&ile\tShift+F",   jump(&DiffLandmarks::files,   false)},
        {L"Next &change\tC",           jump(&DiffLandmarks::changes, true) },
        {L"Previous ch&ange\tShift+C", jump(&DiffLandmarks::changes, false)},
    };
    if (review_) {
        entries.push_back({L"Next &thread\tT", [this] { JumpToNote(true); }});
        entries.push_back({L"Previous thr&ead\tShift+T", [this] { JumpToNote(false); }});
    }
    entries.insert(entries.end(), {
                                      kMenuSeparator,
                                      {L"&Go to line...\tCtrl+G", [this] { GoToLine(); }},
    });
    return entries;
}

void DiffFrame::JumpTo(const std::vector<size_t>& marks, bool forward) {
    SourcePos                   pos;
    const size_t                line   = CaretSource(pos) ? pos.line : 0;
    const std::optional<size_t> target = NextLandmark(
        marks, line, forward, ConfigGetBool(kWrapAroundKey, false));
    if (!target) {
        wxBell();
        return;
    }
    GoToSourceLine(*target);
}

void DiffFrame::GoToSourceLine(size_t line) {
    const long at = FromSource({line, 0});
    if (at < 0) return;
    MoveCaret(edit_, at);
    CheckCaretLineAndPlay();
    const long         row  = CaretLine();
    const std::wstring text = row < 0 ? std::wstring()
                                      : edit_->GetLineText(row).ToStdWstring();
    Announce(edit_, Trim(text).empty() ? std::wstring(L"blank") : text);
}

void DiffFrame::GoToLine() {
    if (source_.empty()) return;
    SourcePos          pos;
    const std::wstring current = std::to_wstring((CaretSource(pos) ? pos.line : 0) + 1);
    const size_t       count   = source_.size();
    const std::wstring range   = L"Enter a line number from 1 to " +
                               std::to_wstring(count) + L".";
    const auto parse = [count](const std::wstring& text) -> std::optional<size_t> {
        const std::optional<std::uint64_t> n = ParseUnsigned(Trim(text));
        if (!n || *n == 0 || *n > count) return std::nullopt;
        return static_cast<size_t>(*n - 1);
    };
    const std::optional<std::wstring> answer = AskText(
        this, L"Go to line", L"&Line number:", current,
        [&](const std::wstring& text) { return parse(text) ? std::wstring() : range; });
    if (answer) GoToSourceLine(*parse(*answer));
}

void DiffFrame::OnOptionsChanged() {
    const bool   markers = ConfigGetBool(kDiffMarkersKey, true);
    const size_t wrap    = static_cast<size_t>(LineWrapWidth());
    if (markers != markers_ || wrap != wrapWidth_) Rerender(markers, wrap);
}

bool DiffFrame::HasSelection() const {
    const auto [from, to] = TextSelection(edit_);
    return from != to;
}

MenuEntries DiffFrame::CopyEntries() {
    return {
        {L"&Copy\tCtrl+C", [this] { CopyText(markers_); }, HasSelection()},
        {L"Copy with &markers\tCtrl+Shift+C", [this] { CopyText(true); }},
        {L"Select &all\tCtrl+A", [this] { edit_->SelectAll(); }},
    };
}

MenuEntries DiffFrame::EditorEntries() {
    DiffLocation loc;
    std::wstring path;
    const bool   canEdit = EditableFileAtCaret(loc, path);
    MenuEntries  entries = {
        {L"Open &file in editor\tCtrl+E",               [this] { OpenEditor(false); }, canEdit},
        {L"Open editor on current &line\tCtrl+Shift+E", [this] { OpenEditor(true); },
         canEdit                                                                              },
    };
#if GITTOOLS_FORGE
    entries.push_back({L"Open file in &browser\tCtrl+Shift+B", [this] {
        OpenFileInBrowser();
    }, !revision_.empty() && !workTree_.empty()});
#endif
    return entries;
}

bool DiffFrame::CaretXY(long& column, long& line) const {
    return edit_->PositionToXY(edit_->GetInsertionPoint(), &column, &line);
}

long DiffFrame::CaretLine() const {
    long column = 0;
    long line   = 0;
    return CaretXY(column, line) ? line : -1;
}

bool DiffFrame::CaretSource(SourcePos& pos) const {
    return ToSource(edit_->GetInsertionPoint(), pos);
}

size_t DiffFrame::Hidden(size_t line) const {
    return markers_ || line >= markerWidths_.size() ? 0 : markerWidths_[line];
}

bool DiffFrame::ToSource(long position, SourcePos& pos) const {
    long column = 0;
    long line   = 0;
    if (!edit_->PositionToXY(position, &column, &line) || line < 0 ||
        static_cast<size_t>(line) >= layout_.size()) {
        return false;
    }
    const DisplayLine& shown = layout_[static_cast<size_t>(line)];
    if (shown.note > 0) {
        pos = {shown.source, source_[shown.source].size()};
        return true;
    }
    const long text = std::max(column - static_cast<long>(shown.prefix), 0L);
    pos             = {shown.source, shown.start + static_cast<size_t>(text)};
    return true;
}

long DiffFrame::FromSource(const SourcePos& pos) const {
    auto it = std::ranges::lower_bound(layout_, pos.line, {}, &DisplayLine::source);
    if (it == layout_.end() || it->source != pos.line) return -1;
    while (it + 1 != layout_.end() && (it + 1)->source == pos.line &&
           (it + 1)->start <= pos.column) {
        ++it;
    }
    const long line  = static_cast<long>(it - layout_.begin());
    const long start = edit_->XYToPosition(0, line);
    if (start < 0) return -1;
    const long prefix = static_cast<long>(it->prefix);
    const long length = std::max<long>(edit_->GetLineLength(line) - prefix, 0);
    return start + prefix +
           std::clamp(static_cast<long>(pos.column - it->start), 0L, length);
}

size_t DiffFrame::SourceColumn(const SourcePos& pos, bool withMarkers) const {
    return withMarkers && pos.column == 0 ? 0 : pos.column + Hidden(pos.line);
}

void DiffFrame::SetDiff(std::wstring_view text) {
    diff_         = SeparateFileDiffs(text);
    files_        = SplitFileDiffs(diff_);
    source_       = SourceLines(diff_);
    markerWidths_ = MarkerWidths(source_);
    landmarks_    = FindLandmarks(source_);
    numbers_      = NumberDiffLines(source_);
    lastLine_     = -1;
    PlaceNotes();
    ShowDiffText();
    UpdateLineStatus(CaretLine());
}

void DiffFrame::ShowDiffText() {
    text_.clear();
    text_.reserve(diff_.size() + source_.size());
    layout_.clear();
    for (size_t i = 0; i < source_.size(); ++i) {
        const std::wstring_view line =
            std::wstring_view(source_[i]).substr(std::min(Hidden(i), source_[i].size()));
        const size_t marker     = markers_ && i < markerWidths_.size()
                                      ? std::min(markerWidths_[i], source_[i].size())
                                      : 0;
        const size_t prefixSize = marker + std::size(kContinuation) - 1;
        const size_t next       = wrapWidth_ > prefixSize ? wrapWidth_ - prefixSize : 1;
        const std::vector<size_t> starts = WrapPoints(line, wrapWidth_, next);
        const std::wstring        prefix = starts.size() > 1
                                               ? source_[i].substr(0, marker) + kContinuation
                                               : std::wstring();
        for (size_t s = 0; s < starts.size(); ++s) {
            const size_t end = s + 1 < starts.size() ? starts[s + 1] : line.size();
            if (!layout_.empty()) text_ += L'\n';
            if (s > 0) text_ += prefix;
            text_ += line.substr(starts[s], end - starts[s]);
            layout_.push_back({i, starts[s], s > 0 ? prefix.size() : 0, 0});
        }
        const auto at = notesAt_.find(i);
        if (at == notesAt_.end()) continue;
        for (size_t note : at->second) {
            for (const std::wstring& text : notes_[note].lines) {
                text_ += L'\n';
                text_ += kNoteIndent;
                text_ += text;
                layout_.push_back({i, kNoteStart, 0, note + 1});
            }
        }
    }
    SetReadOnlyText(edit_, text_);
}

void DiffFrame::Rerender(bool markers, size_t wrapWidth) {
    SourcePos    pos;
    const bool   located = CaretSource(pos);
    const size_t full    = located ? SourceColumn(pos, false) : 0;

    markers_   = markers;
    wrapWidth_ = wrapWidth;
    ShowDiffText();

    if (located) {
        pos.column = full - std::min(full, Hidden(pos.line));
        if (const long at = FromSource(pos); at >= 0) MoveCaret(edit_, at);
    }
    UpdateLineStatus(CaretLine());
}

void DiffFrame::ToggleMarkers() {
    ConfigSetBool(kDiffMarkersKey, !markers_);
    Rerender(!markers_, wrapWidth_);
    Announce(edit_, markers_ ? L"Diff markers shown" : L"Diff markers hidden");
}

void DiffFrame::GoHome() {
    long column = 0;
    long line   = 0;
    if (!CaretXY(column, line)) return;
    const long start = edit_->XYToPosition(0, line);
    if (start < 0) return;

    size_t target = 0;
    if (column == 0) {
        const std::wstring text = edit_->GetLineText(line).ToStdWstring();
        while (target < text.size() && (text[target] == L' ' || text[target] == L'\t')) {
            ++target;
        }
    }
    MoveCaret(edit_, start + static_cast<long>(target));
}

void DiffFrame::UpdateLineStatus(long line) {
    const size_t current = line >= 0 && static_cast<size_t>(line) < layout_.size()
                               ? layout_[static_cast<size_t>(line)].source + 1
                               : 0;
    std::wstring status  = L"ln " + std::to_wstring(current) + L" of " +
                          std::to_wstring(source_.size());
    if (review_) {
        if (const std::wstring extra = review_->Status(); !extra.empty()) {
            status += L", " + extra;
        }
    }
    SetStatusText(status);
}

void DiffFrame::CheckCaretLineAndPlay() {
    const long line = CaretLine();
    if (line < 0 || line == lastLine_) return;
    const long previous = lastLine_;
    lastLine_           = line;
    UpdateLineStatus(line);

    if (static_cast<size_t>(line) >= layout_.size()) return;
    if (const size_t note = layout_[static_cast<size_t>(line)].note; note > 0) {
        if (previous < 0 || static_cast<size_t>(previous) >= layout_.size() ||
            layout_[static_cast<size_t>(previous)].note != note) {
            PlaySoundEffect(Sound::ReviewThread);
        }
        return;
    }
    const std::wstring& source = source_[layout_[static_cast<size_t>(line)].source];
    const wchar_t       marker = source.empty() ? L' ' : source.front();
    if (marker == L'+') {
        PlaySoundEffect(Sound::LineInserted);
    } else if (marker == L'-') {
        PlaySoundEffect(Sound::LineDeleted);
    }
}

bool DiffFrame::FindInDiff(bool forward) {
    if (find_.what.empty()) return false;

    const bool matchCase          = find_.matchCase;
    const auto [selStart, selEnd] = TextSelection(edit_);
    const size_t from             = static_cast<size_t>(forward ? selEnd : selStart);
    size_t       pos              = FindText(text_, find_.what, from, forward, matchCase);
    if (pos == std::wstring::npos && find_.wrapAround) {
        pos = FindText(text_, find_.what, forward ? 0 : text_.size(), forward, matchCase);
    }

    if (pos == std::wstring::npos) {
        wxBell();
        return false;
    }

    edit_->SetSelection(static_cast<long>(pos),
                        static_cast<long>(pos + find_.what.size()));
    lastLine_ = -1;
    UpdateLineStatus(CaretLine());
    return true;
}

void DiffFrame::FindAgain(bool forward) {
    if (find_.what.empty())
        OpenFindDialog();
    else
        FindInDiff(forward);
}

void DiffFrame::OpenFindDialog() {
    if (ShowFindDialog(this, find_)) FindInDiff(true);
}

bool DiffFrame::EditableFileAtCaret(DiffLocation& loc, std::wstring& path) const {
    SourcePos pos;
    if (FindEditor().empty() || !CaretSource(pos)) return false;
    loc  = LocateInDiff(diff_, files_, pos.line);
    path = loc.path.empty() ? std::wstring() : RepoFilePath(workTree_, loc.path);
    return PathExists(path);
}

void DiffFrame::OpenEditor(bool atLine) {
    DiffLocation loc;
    std::wstring full;
    if (!EditableFileAtCaret(loc, full)) {
        wxBell();
        return;
    }

    EditFile(this, full, atLine ? LineInFile(loc, full) : 0);
}

bool DiffFrame::BrowsableFileAtCaret(DiffLocation& loc) const {
    SourcePos pos;
    if (revision_.empty() || workTree_.empty() || !CaretSource(pos)) return false;
    loc = LocateInDiff(diff_, files_, pos.line);
    return !loc.path.empty();
}

void DiffFrame::OpenFileInBrowser() {
#if GITTOOLS_FORGE
    DiffLocation loc;
    if (!BrowsableFileAtCaret(loc)) {
        wxBell();
        return;
    }
    OpenForgePage(this, browser_, workTree_, {},
                  [revision = revision_, path = loc.path,
                   line = static_cast<size_t>(std::max(loc.line, 0))](
                      const ForgeTarget& target, ProcessCanceller&) {
        return GitResult<std::wstring>(
            FileUrl(target.kind, target.repo, revision, path, line));
    });
#endif
}

void DiffFrame::CopyText(bool withMarkers) {
    const auto [from, to] = TextSelection(edit_);
    if (from == to) {
        if (withMarkers) SetClipboardText(NativeLineEnds(diff_));
        return;
    }

    SourcePos first;
    SourcePos last;
    if (!ToSource(from, first) || !ToSource(to, last)) return;

    std::wstring out;
    for (size_t line = first.line; line <= last.line && line < source_.size(); ++line) {
        const std::wstring& text  = source_[line];
        size_t              begin = line == first.line ? SourceColumn(first, withMarkers)
                                    : withMarkers      ? 0
                                                       : Hidden(line);
        size_t end = line == last.line ? SourceColumn(last, withMarkers) : text.size();
        begin      = std::min(begin, text.size());
        end        = std::clamp(end, begin, text.size());
        if (line != first.line) out += L'\n';
        out.append(text, begin, end - begin);
    }
    SetClipboardText(NativeLineEnds(out));
}

void DiffFrame::ShowContextMenu(wxPoint at) {
    if (at == wxDefaultPosition) {
        at = edit_->PositionToCoords(edit_->GetInsertionPoint());
        at = at == wxDefaultPosition ? wxPoint(0, 0)
                                     : wxPoint(at.x, at.y + edit_->GetCharHeight());
    } else {
        at = edit_->ScreenToClient(at);
    }

    MenuEntries entries = AppendGroup(CopyEntries(), EditorEntries());
    if (review_) entries = AppendGroup(entries, ReviewEntries());
    ShowPopupMenu(edit_, at, entries);
}

void DiffFrame::PlaceNotes() {
    notesAt_.clear();
    for (size_t n = 0; n < notes_.size(); ++n) {
        const DiffNote& note = notes_[n];
        size_t          file = files_.size();
        for (size_t f = 0; f < files_.size() && file == files_.size(); ++f) {
            const FileChange& change = files_[f].change;
            if (change.path == note.path ||
                (note.oldSide && change.oldPath == note.path)) {
                file = f;
            }
        }
        if (file == files_.size()) continue;
        size_t at = files_[file].line;
        for (size_t i = at; note.line > 0 && i < numbers_.size() &&
                            numbers_[i].file == static_cast<int>(file);
             ++i) {
            if ((note.oldSide ? numbers_[i].oldLine : numbers_[i].newLine) == note.line) {
                at = i;
                break;
            }
        }
        notesAt_[at].push_back(n);
    }
}

void DiffFrame::OnReviewChanged() {
    notes_ = review_->Notes();
    PlaceNotes();
    const long line   = CaretLine();
    const bool onNote = line >= 0 && static_cast<size_t>(line) < layout_.size() &&
                        layout_[static_cast<size_t>(line)].note > 0;
    Rerender(markers_, wrapWidth_);
    if (onNote && static_cast<size_t>(line) < layout_.size()) {
        const long at = edit_->XYToPosition(0, line);
        if (at >= 0) MoveCaret(edit_, at);
    }
    lastLine_ = CaretLine();
    UpdateLineStatus(lastLine_);
}

std::optional<DiffLineRef> DiffFrame::LineAtCaret() const {
    SourcePos pos;
    if (!CaretSource(pos) || pos.line >= numbers_.size()) return std::nullopt;
    const DiffLineNumber& number = numbers_[pos.line];
    if (number.file < 0 || static_cast<size_t>(number.file) >= files_.size() ||
        (number.oldLine == 0 && number.newLine == 0)) {
        return std::nullopt;
    }
    DiffLineRef ref;
    ref.path    = files_[static_cast<size_t>(number.file)].change.path;
    ref.oldSide = number.newLine == 0;
    ref.line    = ref.oldSide ? number.oldLine : number.newLine;
    ref.text    = source_[pos.line].substr(std::min<size_t>(1, source_[pos.line].size()));
    return ref;
}

std::wstring DiffFrame::NoteAtCaret() const {
    const long line = CaretLine();
    if (line < 0 || static_cast<size_t>(line) >= layout_.size()) return {};
    const DisplayLine& shown = layout_[static_cast<size_t>(line)];
    if (shown.note > 0) return notes_[shown.note - 1].key;
    const auto at = notesAt_.find(shown.source);
    return at == notesAt_.end() || at->second.empty() ? std::wstring()
                                                      : notes_[at->second.front()].key;
}

MenuEntries DiffFrame::ReviewEntries() {
    return review_ ? review_->Entries(LineAtCaret(), NoteAtCaret()) : MenuEntries();
}

void DiffFrame::JumpToNote(bool forward) {
    std::vector<size_t> starts;
    for (size_t i = 0; i < layout_.size(); ++i) {
        if (layout_[i].note > 0 && (i == 0 || layout_[i - 1].note != layout_[i].note)) {
            starts.push_back(i);
        }
    }
    const long                  line   = CaretLine();
    const std::optional<size_t> target = NextLandmark(
        starts, static_cast<size_t>(std::max(line, 0L)), forward,
        ConfigGetBool(kWrapAroundKey, false));
    if (!target) {
        wxBell();
        Announce(edit_, starts.empty() ? L"No review threads." : L"No more threads.");
        return;
    }
    const long at = edit_->XYToPosition(0, static_cast<long>(*target));
    if (at < 0) return;
    MoveCaret(edit_, at);
    CheckCaretLineAndPlay();
    Announce(edit_, Trim(edit_->GetLineText(static_cast<long>(*target)).ToStdWstring()));
}

void DiffFrame::OnKeyDown(wxKeyEvent& event) {
    const int key = event.GetKeyCode();
    if (key == WXK_TAB) return;
#ifdef _WIN32
    if (key == WXK_WINDOWS_MENU ||
        (key == WXK_F10 && event.GetModifiers() == wxMOD_SHIFT)) {
        ShowContextMenu(wxDefaultPosition);
        keyMenuClosed_ = std::chrono::steady_clock::now();
        return;
    }
#endif
    if (IsKey(event, WXK_HOME)) {
        GoHome();
        return;
    }
    event.Skip();
    if (IsCaretMoveKey(key)) CallAfter([this] { CheckCaretLineAndPlay(); });
}

}

void ShowDiffWindow(wxWindow* owner, const DiffWindowParams& params) {
    auto* frame = new DiffFrame(owner, params);
    if (owner) {
        frame->RunModal();
    } else {
        frame->Present();
    }
}

}
