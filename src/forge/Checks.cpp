#include "forge/Checks.hpp"

#include "forge/Dates.hpp"
#include "forge/Markdown.hpp"
#include "util/Encoding.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <array>
#include <cwctype>
#include <optional>
#include <utility>

namespace git_tools {

namespace {

std::int64_t JsonTime(const Json& object, std::string_view key) {
    return ParseIsoTime(JsonString(object, key)).value_or(0);
}

CheckState RunState(std::wstring_view status, std::wstring_view conclusion) {
    if (status == L"in_progress") return CheckState::Running;
    if (status != L"completed") return CheckState::Pending;
    if (conclusion == L"success") return CheckState::Success;
    if (conclusion == L"cancelled") return CheckState::Cancelled;
    if (conclusion == L"skipped") return CheckState::Skipped;
    if (conclusion == L"neutral" || conclusion == L"stale") return CheckState::Neutral;
    return CheckState::Failure;
}

CheckState StatusState(std::wstring_view state) {
    if (state == L"success") return CheckState::Success;
    if (state == L"failure" || state == L"error") return CheckState::Failure;
    if (state == L"warning") return CheckState::Neutral;
    return CheckState::Pending;
}

std::int64_t NumberAfter(std::wstring_view text, std::wstring_view marker) {
    const size_t at = text.find(marker);
    if (at == text.npos) return 0;
    std::int64_t value = 0;
    for (size_t i = at + marker.size(); i < text.size() && std::iswdigit(text[i]); ++i) {
        value = value * 10 + (text[i] - L'0');
    }
    return value;
}

std::wstring Origin(std::wstring_view webBase) {
    const size_t scheme = webBase.find(L"://");
    if (scheme == webBase.npos) return std::wstring(webBase);
    return std::wstring(webBase.substr(0, webBase.find(L'/', scheme + 3)));
}

int Rank(CheckState state) {
    switch (state) {
        case CheckState::Failure:   return 0;
        case CheckState::Running:   return 1;
        case CheckState::Pending:   return 2;
        case CheckState::Cancelled: return 3;
        case CheckState::Success:   return 4;
        case CheckState::Neutral:   return 5;
        case CheckState::Skipped:   return 6;
        case CheckState::None:      return 7;
    }
    return 7;
}

bool IsTimestamp(std::wstring_view line) {
    static constexpr std::wstring_view kShape = L"dddd-dd-ddTdd:dd:dd";
    if (line.size() < kShape.size()) return false;
    for (size_t i = 0; i < kShape.size(); ++i) {
        const bool digit = std::iswdigit(line[i]) != 0;
        if (kShape[i] == L'd' ? !digit : line[i] != kShape[i]) return false;
    }
    return true;
}

std::wstring_view StripTimestamp(std::wstring_view line) {
    if (!IsTimestamp(line)) return line;
    const size_t space = line.find(L' ');
    return space == line.npos ? std::wstring_view() : line.substr(space + 1);
}

std::wstring StripControls(std::wstring_view line) {
    std::wstring out;
    out.reserve(line.size());
    for (size_t i = 0; i < line.size(); ++i) {
        const wchar_t c = line[i];
        if (c == L'\x1b') {
            if (i + 1 >= line.size()) break;
            const wchar_t kind = line[++i];
            if (kind == L'[') {
                while (i + 1 < line.size() &&
                       !(line[i + 1] >= 0x40 && line[i + 1] <= 0x7e))
                    ++i;
                ++i;
            } else if (kind == L']') {
                while (i + 1 < line.size() && line[i + 1] != L'\a' &&
                       !(line[i + 1] == L'\x1b' && i + 2 < line.size() &&
                         line[i + 2] == L'\\')) {
                    ++i;
                }
                i += i + 1 < line.size() && line[i + 1] == L'\x1b' ? 2 : 1;
            }
            continue;
        }
        if (c == L'\t' || c >= 0x20) out.push_back(c);
    }
    return out;
}

struct Command {
    std::wstring_view name;
    std::wstring_view text;
};

std::optional<Command> ParseCommand(std::wstring_view line) {
    if (line.starts_with(L"##[")) {
        const size_t close = line.find(L']');
        if (close == line.npos) return std::nullopt;
        return Command{line.substr(3, close - 3), line.substr(close + 1)};
    }
    if (line.starts_with(L"::")) {
        const size_t close = line.find(L"::", 2);
        if (close == line.npos) return std::nullopt;
        std::wstring_view name = line.substr(2, close - 2);
        name                   = name.substr(0, name.find(L' '));
        return Command{name, line.substr(close + 2)};
    }
    return std::nullopt;
}

bool WordStart(std::wstring_view line, size_t at) {
    return at == 0 || !std::iswalnum(line[at - 1]);
}

bool ErrorCodeAt(std::wstring_view line, size_t at) {
    if (at < line.size() && line[at] == L':') return true;
    if (at < line.size() && line[at] == L'[') {
        const size_t close = line.find(L']', at);
        return close != line.npos && close + 1 < line.size() && line[close + 1] == L':';
    }
    if (at >= line.size() || line[at] != L' ') return false;
    size_t end   = at + 1;
    bool   digit = false;
    while (end < line.size() && std::iswalnum(line[end])) {
        digit = digit || std::iswdigit(line[end]);
        ++end;
    }
    return digit && end - at <= 12 && end < line.size() && line[end] == L':';
}

void AppendLine(CiLog& log, std::wstring_view line, bool step, bool error) {
    if (step) log.steps.push_back(log.text.size());
    if (error) log.errors.push_back(log.text.size());
    log.text.append(line);
    log.text.push_back(L'\n');
}

void KeepTail(CiLog& log, size_t maxChars) {
    if (maxChars == 0 || log.text.size() <= maxChars) return;
    size_t cut = log.text.find(L'\n', log.text.size() - maxChars);
    cut        = cut == std::wstring::npos ? log.text.size() - maxChars : cut + 1;
    log.text.erase(0, cut);
    for (std::vector<size_t>* offsets : {&log.errors, &log.steps}) {
        std::erase_if(*offsets, [cut](size_t at) { return at < cut; });
        for (size_t& at : *offsets) at -= cut;
    }
    log.truncated = true;
}

GitResult<> Post(const ForgeClient& client, const std::wstring& url,
                 ProcessCanceller* cancel) {
    GitResult<HttpResponse> sent = client.Send(client.Request(L"POST", url), cancel);
    if (!sent) return std::unexpected(sent.error());
    return {};
}

}

const wchar_t* CheckStateText(CheckState state) {
    switch (state) {
        case CheckState::None:      return L"no checks";
        case CheckState::Pending:   return L"pending";
        case CheckState::Running:   return L"running";
        case CheckState::Success:   return L"passed";
        case CheckState::Failure:   return L"failed";
        case CheckState::Cancelled: return L"cancelled";
        case CheckState::Skipped:   return L"skipped";
        case CheckState::Neutral:   return L"neutral";
    }
    return L"";
}

bool CheckFinished(CheckState state) {
    return state != CheckState::Pending && state != CheckState::Running;
}

std::vector<Check> ParseCheckRuns(const Json& json) {
    std::vector<Check> checks;
    const Json&        runs = JsonMember(json, "check_runs");
    if (!runs.is_array()) return checks;
    for (const Json& item : runs) {
        Check check;
        check.name         = JsonString(item, "name");
        check.state        = RunState(JsonString(item, "status"),
                                      JsonString(item, "conclusion"));
        const Json& output = JsonMember(item, "output");
        check.summary      = JsonString(output, "title");
        std::wstring text  = JsonString(output, "summary");
        if (const std::wstring more = JsonString(output, "text"); !more.empty()) {
            text += (text.empty() ? L"" : L"\n\n") + more;
        }
        check.details   = CleanMarkdown(text);
        check.started   = JsonTime(item, "started_at");
        check.completed = JsonTime(item, "completed_at");
        check.id        = JsonInt(item, "id").value_or(0);
        check.actions = JsonString(JsonMember(item, "app"), "slug") == L"github-actions";
        const std::wstring details = JsonString(item, "details_url");
        check.url = details.empty() ? JsonString(item, "html_url") : details;
        if (check.actions) check.runId = NumberAfter(check.url, L"/actions/runs/");
        checks.push_back(std::move(check));
    }
    return checks;
}

std::vector<Check> ParseCommitStatuses(const Json& json, ForgeKind kind,
                                       std::wstring_view webBase) {
    std::vector<Check> checks;
    const Json&        statuses = JsonMember(json, "statuses");
    if (!statuses.is_array()) return checks;
    const char* stateKey = kind == ForgeKind::GitHub ? "state" : "status";
    for (const Json& item : statuses) {
        Check check;
        check.name    = JsonString(item, "context");
        check.state   = StatusState(JsonString(item, stateKey));
        check.summary = JsonString(item, "description");
        check.details = check.summary;
        check.url     = JsonString(item, "target_url");
        if (check.url.starts_with(L'/')) check.url = Origin(webBase) + check.url;
        check.started   = JsonTime(item, "created_at");
        check.completed = CheckFinished(check.state) ? JsonTime(item, "updated_at") : 0;
        check.id        = JsonInt(item, "id").value_or(0);
        if (kind == ForgeKind::Gitea &&
            check.url.find(L"/actions/runs/") != std::wstring::npos) {
            check.actions = true;
            check.runId   = NumberAfter(check.url, L"/actions/runs/");
        }
        checks.push_back(std::move(check));
    }
    return checks;
}

std::vector<Check> SortChecks(std::vector<Check> checks) {
    std::ranges::stable_sort(checks, {}, [](const Check& c) { return Rank(c.state); });
    return checks;
}

CheckSummary Summarize(const std::vector<Check>& checks) {
    CheckSummary summary;
    summary.total    = checks.size();
    bool   cancelled = false;
    size_t pending   = 0;
    for (const Check& check : checks) {
        switch (check.state) {
            case CheckState::Failure: ++summary.failed; break;
            case CheckState::Running: ++summary.running; break;
            case CheckState::Pending:
                ++summary.running;
                ++pending;
                break;
            case CheckState::Success:   ++summary.passed; break;
            case CheckState::Cancelled: cancelled = true; break;
            default:                    break;
        }
    }
    if (checks.empty()) {
        summary.state = CheckState::None;
    } else if (summary.failed > 0) {
        summary.state = CheckState::Failure;
    } else if (summary.running > 0) {
        summary.state = summary.running == pending ? CheckState::Pending
                                                   : CheckState::Running;
    } else if (cancelled) {
        summary.state = CheckState::Cancelled;
    } else if (summary.passed > 0) {
        summary.state = CheckState::Success;
    } else {
        summary.state = CheckState::Neutral;
    }
    return summary;
}

std::wstring SummaryText(const CheckSummary& summary) {
    if (summary.total == 0) return L"No checks.";
    std::wstring text = L"Checks " + std::wstring(CheckStateText(summary.state));
    std::wstring parts;
    const auto   add = [&parts](size_t n, const wchar_t* word) {
        if (n == 0) return;
        parts += (parts.empty() ? L"" : L", ") + std::to_wstring(n) + L" " + word;
    };
    add(summary.failed, L"failed");
    add(summary.running, L"running");
    add(summary.passed, L"passed");
    const size_t rest = summary.total - summary.failed - summary.running - summary.passed;
    add(rest, L"other");
    return text + L": " + parts + L".";
}

bool IsErrorLine(std::wstring_view line) {
    static constexpr std::array<std::wstring_view, 4> kMarkers = {
        L"npm ERR!", L"Traceback (most recent call last)", L"panic: ", L"FAILED"};
    for (std::wstring_view marker : kMarkers) {
        const size_t at = line.find(marker);
        if (at != line.npos && WordStart(line, at)) return true;
    }
    std::wstring lower(line);
    for (wchar_t& c : lower) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    for (std::wstring_view word : {L"error", L"fatal"}) {
        for (size_t at = lower.find(word); at != lower.npos;
             at        = lower.find(word, at + 1)) {
            if (WordStart(lower, at) && ErrorCodeAt(lower, at + word.size())) return true;
        }
    }
    return false;
}

CiLog CleanCiLog(std::string_view raw, size_t maxChars) {
    CiLog             log;
    std::wstring      text = Utf8ToWide(raw);
    std::wstring_view rest = text;
    if (rest.starts_with(L'\xfeff')) rest.remove_prefix(1);
    while (!rest.empty()) {
        const size_t      end  = std::min(rest.find(L'\n'), rest.size());
        std::wstring_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        while (line.ends_with(L'\r')) line.remove_suffix(1);
        if (const size_t cr = line.rfind(L'\r'); cr != line.npos) {
            line = line.substr(cr + 1);
        }
        const std::wstring clean = StripControls(StripTimestamp(line));
        if (const std::optional<Command> command = ParseCommand(clean)) {
            const std::wstring_view name = command->name;
            const std::wstring_view body = command->text;
            if (name == L"endgroup") continue;
            if (name == L"group" || name == L"section") {
                AppendLine(log, body, true, false);
            } else if (name == L"error") {
                AppendLine(log, L"Error: " + std::wstring(body), false, true);
            } else if (name == L"warning") {
                AppendLine(log, L"Warning: " + std::wstring(body), false, false);
            } else if (name == L"notice") {
                AppendLine(log, L"Notice: " + std::wstring(body), false, false);
            } else if (name == L"debug") {
                AppendLine(log, L"Debug: " + std::wstring(body), false, false);
            } else if (name == L"command") {
                AppendLine(log, L"$ " + std::wstring(body), false, false);
            } else {
                AppendLine(log, clean, false, IsErrorLine(clean));
            }
            continue;
        }
        AppendLine(log, clean, false, IsErrorLine(clean));
    }
    KeepTail(log, maxChars);
    return log;
}

bool CanControlCheck(ForgeKind kind, const Check& check) {
    return kind == ForgeKind::GitHub && check.actions && check.runId > 0;
}

GitResult<std::vector<Check>> LoadChecks(const ForgeClient&  client,
                                         const std::wstring& sha,
                                         ProcessCanceller*   cancel) {
    const ForgeTarget& target = client.Target();
    const std::wstring commit = L"/commits/" + EncodeUrlComponent(sha);
    std::vector<Check> checks;
    if (target.kind == ForgeKind::GitHub) {
        GitResult<Json> runs = client.GetJson(
            client.RepoApiUrl(commit + L"/check-runs?per_page=100"), cancel);
        if (!runs) return std::unexpected(runs.error());
        checks = ParseCheckRuns(*runs);
    }
    GitResult<Json> statuses = client.GetJson(
        client.RepoApiUrl(commit + L"/status?" + client.PageQuery()), cancel);
    if (!statuses) return std::unexpected(statuses.error());
    for (Check& check :
         ParseCommitStatuses(*statuses, target.kind, target.repo.webBase)) {
        checks.push_back(std::move(check));
    }
    return SortChecks(std::move(checks));
}

GitResult<std::string> LoadCheckLog(const ForgeClient& client, const Check& check,
                                    ProcessCanceller* cancel) {
    const ForgeTarget& target = client.Target();
    const bool         hasLog = check.actions &&
                        (target.kind == ForgeKind::Gitea || check.id != 0);
    if (!hasLog) {
        if (check.details.empty() && check.summary.empty()) {
            return std::unexpected(
                GitError{L"This check has no log here. Open it in the browser."});
        }
        return WideToUtf8(check.details.empty() ? check.summary : check.details);
    }
    HttpRequest request     = target.kind == ForgeKind::GitHub
                                  ? client.Request(
                                    L"GET", client.RepoApiUrl(L"/actions/jobs/" +
                                                                  std::to_wstring(check.id) +
                                                                  L"/logs"))
                                  : client.Request(L"GET", check.url + L"/logs");
    request.followRedirects = false;
    request.timeoutSeconds  = 60;
    for (int hop = 0; hop < 5; ++hop) {
        GitResult<HttpResponse> response = HttpSend(request, cancel);
        if (!response) return std::unexpected(response.error());
        if (response->Ok()) return std::move(response->body);
        const std::string location = response->Header("location");
        if (response->status / 100 != 3 || location.empty()) {
            if (response->status == 410) {
                return std::unexpected(GitError{L"The log has expired."});
            }
            if (target.kind == ForgeKind::Gitea && response->status == 404) {
                return std::unexpected(
                    GitError{L"Gitea did not share this log. Open it in the browser."});
            }
            return std::unexpected(
                GitError{ForgeErrorMessage(*response, target.repo.host)});
        }
        const std::wstring next = Utf8ToWide(location);
        if (!next.starts_with(L"https://") && !next.starts_with(L"http://")) {
            request.url = Origin(request.url) + (next.starts_with(L'/') ? L"" : L"/") +
                          next;
        } else {
            if (Origin(next) != Origin(request.url)) {
                std::erase_if(request.headers, [](const auto& header) {
                    return header.first == "Authorization";
                });
            }
            request.url = next;
        }
    }
    return std::unexpected(GitError{L"Too many redirects while loading the log."});
}

GitResult<> ControlCheck(const ForgeClient& client, const Check& check,
                         CheckAction action, ProcessCanceller* cancel) {
    if (!CanControlCheck(client.Target().kind, check)) {
        return std::unexpected(GitError{
            L"This check cannot be re-run or cancelled from here. Open it in the "
            L"browser."});
    }
    const std::wstring run = L"/actions/runs/" + std::to_wstring(check.runId);
    switch (action) {
        case CheckAction::RerunFailed:
            return Post(client, client.RepoApiUrl(run + L"/rerun-failed-jobs"), cancel);
        case CheckAction::RerunAll:
            return Post(client, client.RepoApiUrl(run + L"/rerun"), cancel);
        case CheckAction::RerunJob:
            return Post(client,
                        client.RepoApiUrl(L"/actions/jobs/" + std::to_wstring(check.id) +
                                          L"/rerun"),
                        cancel);
        case CheckAction::Cancel:
            return Post(client, client.RepoApiUrl(run + L"/cancel"), cancel);
    }
    return {};
}

}
