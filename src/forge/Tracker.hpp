#pragma once

#include "forge/Issues.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace git_tools {

enum class FieldKind { Text, Choice, MultiChoice };

struct FieldChoice {
    std::int64_t id = 0;
    std::wstring name;

    bool operator==(const FieldChoice&) const = default;
};

struct IssueField {
    std::string               key;
    std::wstring              label;
    FieldKind                 kind     = FieldKind::Text;
    bool                      optional = true;
    std::vector<FieldChoice>  choices;
    std::vector<std::int64_t> selected;
    std::wstring              text;
    bool                      multiple = false;
};

struct TimeEntry {
    double       hours    = 0;
    std::int64_t activity = 0;
    std::wstring date;
    std::wstring comment;
};

enum class TrackerKind { Forge, Redmine };

class IssueTracker {
public:
    virtual ~IssueTracker() = default;

    [[nodiscard]] virtual TrackerKind  Kind() const                        = 0;
    [[nodiscard]] virtual std::wstring Title() const                       = 0;
    [[nodiscard]] virtual bool         HasCredential() const               = 0;
    [[nodiscard]] virtual std::wstring IssueUrl(std::int64_t number) const = 0;
    [[nodiscard]] virtual bool         IsLocal(const IssueRef& ref) const  = 0;
    [[nodiscard]] virtual std::wstring RefUrl(const IssueRef& ref) const   = 0;
    [[nodiscard]] virtual std::wstring Reference(std::int64_t        number,
                                                 const std::wstring& keyword) const;

    [[nodiscard]] virtual GitResult<std::vector<Issue>> ListIssues(
        PullFilter filter, ProcessCanceller* cancel) const = 0;
    [[nodiscard]] virtual GitResult<std::vector<Issue>> ListReferences(
        ProcessCanceller* cancel) const;
    [[nodiscard]] virtual GitResult<Issue>                  LoadIssue(std::int64_t      number,
                                                                      ProcessCanceller* cancel) const = 0;
    [[nodiscard]] virtual GitResult<std::vector<PullEvent>> LoadConversation(
        const Issue& issue, ProcessCanceller* cancel) const = 0;
    [[nodiscard]] virtual GitResult<std::vector<IssueField>> LoadFields(
        const Issue* issue, ProcessCanceller* cancel) const = 0;
    [[nodiscard]] virtual GitResult<Issue> CreateIssue(
        const std::wstring& title, const std::wstring& body,
        const std::vector<IssueField>& fields, ProcessCanceller* cancel) const    = 0;
    [[nodiscard]] virtual GitResult<> UpdateIssue(std::int64_t                   number,
                                                  const std::vector<IssueField>& fields,
                                                  ProcessCanceller* cancel) const = 0;
    [[nodiscard]] virtual GitResult<> Comment(std::int64_t        number,
                                              const std::wstring& text,
                                              ProcessCanceller*   cancel) const     = 0;
    [[nodiscard]] virtual GitResult<> SetOpen(std::int64_t number, bool open,
                                              ProcessCanceller* cancel) const     = 0;

    [[nodiscard]] virtual bool LogsTime() const { return false; }
    [[nodiscard]] virtual GitResult<std::vector<FieldChoice>> TimeActivities(
        ProcessCanceller* cancel) const;
    [[nodiscard]] virtual GitResult<> LogTime(std::int64_t number, const TimeEntry& entry,
                                              ProcessCanceller* cancel) const;
};

using TrackerPtr = std::shared_ptr<const IssueTracker>;

[[nodiscard]] IssueField MakeField(std::string key, std::wstring label, FieldKind kind,
                                   bool                      optional = true,
                                   std::vector<FieldChoice>  choices  = {},
                                   std::vector<std::int64_t> selected = {});

[[nodiscard]] const IssueField* FindField(const std::vector<IssueField>& fields,
                                          std::string_view               key);

[[nodiscard]] std::optional<double> ParseHours(std::wstring_view text);

}
