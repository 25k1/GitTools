#include "forge/ForgeTracker.hpp"

#include <algorithm>
#include <utility>

namespace git_tools {

namespace {

std::vector<std::int64_t> SelectedIds(const std::vector<FieldChoice>&  choices,
                                      const std::vector<std::wstring>& names) {
    std::vector<std::int64_t> ids;
    for (const FieldChoice& choice : choices) {
        if (std::ranges::find(names, choice.name) != names.end())
            ids.push_back(choice.id);
    }
    return ids;
}

std::vector<std::wstring> SelectedNames(const IssueField* field) {
    std::vector<std::wstring> names;
    if (!field) return names;
    for (const FieldChoice& choice : field->choices) {
        if (std::ranges::find(field->selected, choice.id) != field->selected.end()) {
            names.push_back(choice.name);
        }
    }
    return names;
}

}

std::vector<IssueField> ForgeIssueFields(const IssueFields& fields, const Issue* issue) {
    std::vector<IssueField> out;
    if (!fields.labels.empty()) {
        IssueField labels = MakeField("labels", L"&Labels:", FieldKind::MultiChoice);
        for (const IssueLabel& label : fields.labels) {
            labels.choices.push_back({label.id, label.name});
        }
        if (issue) labels.selected = SelectedIds(labels.choices, issue->labels);
        out.push_back(std::move(labels));
    }
    if (!fields.assignees.empty()) {
        IssueField assignees = MakeField("assignees", L"A&ssignees:",
                                         FieldKind::MultiChoice);
        for (size_t i = 0; i < fields.assignees.size(); ++i) {
            assignees.choices.push_back(
                {static_cast<std::int64_t>(i) + 1, fields.assignees[i]});
        }
        if (issue) assignees.selected = SelectedIds(assignees.choices, issue->assignees);
        out.push_back(std::move(assignees));
    }
    const bool hasMilestone = issue && issue->milestoneId > 0;
    if (!fields.milestones.empty() || hasMilestone) {
        IssueField milestone = MakeField("milestone", L"&Milestone:", FieldKind::Choice);
        for (const IssueMilestone& m : fields.milestones) {
            milestone.choices.push_back({m.id, m.title});
        }
        if (hasMilestone) {
            if (std::ranges::find(milestone.choices, issue->milestoneId,
                                  &FieldChoice::id) == milestone.choices.end()) {
                milestone.choices.push_back({issue->milestoneId, issue->milestone});
            }
            milestone.selected = {issue->milestoneId};
        }
        out.push_back(std::move(milestone));
    }
    return out;
}

IssueEdit ForgeIssueEdit(const std::vector<IssueField>& fields, IssueFields* lookup) {
    IssueEdit edit;
    edit.labels    = SelectedNames(FindField(fields, "labels"));
    edit.assignees = SelectedNames(FindField(fields, "assignees"));
    if (const IssueField* m = FindField(fields, "milestone"); m && !m->selected.empty()) {
        edit.milestone = m->selected.front();
    }
    if (lookup) {
        if (const IssueField* labels = FindField(fields, "labels")) {
            for (const FieldChoice& choice : labels->choices) {
                lookup->labels.push_back({choice.id, choice.name});
            }
        }
    }
    return edit;
}

std::wstring ForgeTracker::Title() const {
    return client_.Target().repo.WebUrl();
}

std::wstring ForgeTracker::IssueUrl(std::int64_t number) const {
    return client_.Target().repo.WebUrl() + L"/issues/" + std::to_wstring(number);
}

bool ForgeTracker::IsLocal(const IssueRef& ref) const {
    return IsLocalIssueRef(ref, client_.Target().repo);
}

std::wstring ForgeTracker::RefUrl(const IssueRef& ref) const {
    return IssueRefUrl(ref, client_.Target().repo);
}

GitResult<std::vector<Issue>> ForgeTracker::ListIssues(PullFilter        filter,
                                                       ProcessCanceller* cancel) const {
    return git_tools::ListIssues(client_, filter, cancel);
}

GitResult<std::vector<Issue>> ForgeTracker::ListReferences(
    ProcessCanceller* cancel) const {
    return git_tools::ListIssues(client_, PullFilter::Open, cancel, true);
}

GitResult<Issue> ForgeTracker::LoadIssue(std::int64_t      number,
                                         ProcessCanceller* cancel) const {
    return git_tools::LoadIssue(client_, number, cancel);
}

GitResult<std::vector<PullEvent>> ForgeTracker::LoadConversation(
    const Issue& issue, ProcessCanceller* cancel) const {
    return LoadIssueConversation(client_, issue, cancel);
}

GitResult<std::vector<IssueField>> ForgeTracker::LoadFields(
    const Issue* issue, ProcessCanceller* cancel) const {
    GitResult<IssueFields> fields = LoadIssueFields(client_, cancel);
    if (!fields) return std::unexpected(fields.error());
    return ForgeIssueFields(*fields, issue);
}

GitResult<Issue> ForgeTracker::CreateIssue(const std::wstring&            title,
                                           const std::wstring&            body,
                                           const std::vector<IssueField>& fields,
                                           ProcessCanceller*              cancel) const {
    IssueFields lookup;
    NewIssue    issue{title, body, ForgeIssueEdit(fields, &lookup)};
    return git_tools::CreateIssue(client_, issue, lookup, cancel);
}

GitResult<> ForgeTracker::UpdateIssue(std::int64_t                   number,
                                      const std::vector<IssueField>& fields,
                                      ProcessCanceller*              cancel) const {
    IssueFields     lookup;
    const IssueEdit edit = ForgeIssueEdit(fields, &lookup);
    return git_tools::UpdateIssue(client_, number, edit, lookup, cancel);
}

GitResult<> ForgeTracker::Comment(std::int64_t number, const std::wstring& text,
                                  ProcessCanceller* cancel) const {
    return AddPullComment(client_, number, text, cancel);
}

GitResult<> ForgeTracker::SetOpen(std::int64_t number, bool open,
                                  ProcessCanceller* cancel) const {
    return SetIssueOpen(client_, number, open, cancel);
}

}
