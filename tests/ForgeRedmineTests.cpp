#include "TempRepo.hpp"
#include "forge/ForgeTracker.hpp"
#include "forge/PushNotes.hpp"
#include "forge/Redmine.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;

namespace {

Json Parsed(const char* text) {
    std::optional<Json> json = ParseJson(text);
    REQUIRE(json);
    return *json;
}

std::string Header(const HttpHeaders& headers, std::string_view name) {
    for (const auto& [key, value] : headers) {
        if (key == name) return value;
    }
    return {};
}

constexpr char kIssue[] = R"json({
  "id": 31, "project": {"id": 2, "name": "Tools"},
  "tracker": {"id": 1, "name": "Bug"}, "status": {"id": 2, "name": "In Progress", "is_closed": false},
  "priority": {"id": 4, "name": "High"}, "author": {"id": 5, "name": "Ann Lee"},
  "assigned_to": {"id": 6, "name": "Bo Chen"}, "fixed_version": {"id": 9, "name": "2.0"},
  "subject": "Crash on save", "description": "Steps *here*", "done_ratio": 30,
  "created_on": "2026-12-10T10:00:00Z", "updated_on": "2026-12-11T10:00:00Z",
  "closed_on": null
})json";

constexpr char kJournals[] = R"json([
  {"id": 1, "user": {"id": 6, "name": "Bo Chen"}, "notes": "", "created_on": "2026-12-11T09:00:00Z",
   "private_notes": false,
   "details": [{"property": "attr", "name": "status_id", "old_value": "1", "new_value": "2"},
               {"property": "attr", "name": "done_ratio", "old_value": "0", "new_value": "30"}]},
  {"id": 2, "user": {"id": 5, "name": "Ann Lee"}, "notes": "Thanks!",
   "created_on": "2026-12-11T10:00:00Z", "private_notes": true, "details": []},
  {"id": 3, "user": {"id": 5, "name": "Ann Lee"}, "notes": "", "details": []},
  {"id": 4, "user": {"id": 6, "name": "Bo Chen"}, "notes": "See log",
   "created_on": "2026-12-12T10:00:00Z",
   "details": [{"property": "attachment", "name": "7", "old_value": null, "new_value": "log.txt"}]}
])json";

RedmineNames Names() {
    RedmineNames names;
    names.byField["status_id"] = {
        {1, L"New"        },
        {2, L"In Progress"}
    };
    names.byField["assigned_to_id"] = {
        {6, L"Bo Chen"}
    };
    names.customFields = {
        {12, L"Severity"}
    };
    return names;
}

}

TEST_CASE("redmine addresses are normalised") {
    CHECK(NormalizeRedmineUrl(L" redmine.example.com/ ") ==
          L"https://redmine.example.com");
    CHECK(
        NormalizeRedmineUrl(L"http://r.example.com:3000/redmine/projects/tools/issues") ==
        L"http://r.example.com:3000/redmine");
    CHECK(NormalizeRedmineUrl(L"https://r.example.com/issues/12") ==
          L"https://r.example.com");
    CHECK(NormalizeRedmineUrl(L"https://r.example.com/my/account") ==
          L"https://r.example.com");
    CHECK(NormalizeRedmineUrl(L"https://r.example.com/projectsx") ==
          L"https://r.example.com/projectsx");
    CHECK(NormalizeRedmineUrl(L"").empty());
    const RemoteRepo repo = RedmineRepo(L"http://r.example.com:3000/redmine");
    CHECK(repo.host == L"r.example.com:3000");
    CHECK(CredentialRequest(repo, L"ann") ==
          "protocol=http\nhost=r.example.com:3000\nusername=ann\n\n");
}

TEST_CASE("redmine credentials choose the key header or basic auth") {
    const std::wstring key = L"0123456789abcdef0123456789abcdef01234567";
    CHECK(Header(RedmineAuthHeaders({{}, key, L"REDMINE_API_KEY"}),
                 "X-Redmine-API-Key") == WideToUtf8(key));
    CHECK(Header(RedmineAuthHeaders({L"ann", key, L"git credential"}),
                 "X-Redmine-API-Key") == WideToUtf8(key));
    CHECK(Header(RedmineAuthHeaders({L"ann", L"secret", L"git credential"}),
                 "Authorization") == "Basic " + Base64("ann:secret"));
    CHECK(Header(RedmineAuthHeaders({L"ann", L"pw", L"password"}), "Authorization") ==
          "Basic " + Base64("ann:pw"));
    CHECK(Header(RedmineAuthHeaders({L"ann", L"tok", L"gittools.r.token"}),
                 "X-Redmine-API-Key") == "tok");
}

TEST_CASE("redmine errors are put in words") {
    HttpResponse response;
    response.status = 422;
    response.body   = R"({"errors": ["Subject cannot be blank", "Tracker is invalid"]})";
    CHECK(RedmineErrorMessage(response, L"r") ==
          L"r: Subject cannot be blank; Tracker is invalid.");
    response.status = 401;
    CHECK(RedmineErrorMessage(response, L"r").find(L"HTTP 401") != std::wstring::npos);
    response.status = 500;
    response.body.clear();
    CHECK(RedmineErrorMessage(response, L"r") == L"r answered HTTP 500.");
}

TEST_CASE("redmine issues parse") {
    const Issue issue = ParseRedmineIssue(Parsed(kIssue), L"https://r");
    CHECK(issue.number == 31);
    CHECK(issue.title == L"Crash on save");
    CHECK(issue.author == L"Ann Lee");
    CHECK(issue.url == L"https://r/issues/31");
    CHECK(issue.status == L"In Progress");
    CHECK(issue.open);
    CHECK(issue.labels == std::vector<std::wstring>{L"Bug", L"High"});
    CHECK(issue.assignees == std::vector<std::wstring>{L"Bo Chen"});
    CHECK(issue.milestone == L"2.0");
    CHECK(issue.milestoneId == 9);
    CHECK(issue.updated - issue.created == 86400);

    const Issue old = ParseRedmineIssue(
        Parsed(
            R"({"id": 3, "status": {"id": 5, "name": "Closed"}, "closed_on": "2026-01-01T00:00:00Z"})"),
        L"https://r");
    CHECK_FALSE(old.open);
    CHECK(
        ParseRedmineIssue(Parsed(R"({"id": 4, "status": {"name": "New"}})"), L"x").open);
}

TEST_CASE("redmine journals become a conversation") {
    const RedmineNames names = Names();
    CHECK(
        DescribeJournalDetail(
            Parsed(
                R"({"property": "attr", "name": "assigned_to_id", "old_value": null, "new_value": "6"})"),
            names) == L"Assignee set to Bo Chen");
    CHECK(
        DescribeJournalDetail(
            Parsed(
                R"({"property": "attr", "name": "assigned_to_id", "old_value": "8", "new_value": null})"),
            names) == L"Assignee deleted (8)");
    CHECK(
        DescribeJournalDetail(
            Parsed(
                R"({"property": "attr", "name": "description", "old_value": "a", "new_value": "b"})"),
            names) == L"Description changed");
    CHECK(
        DescribeJournalDetail(
            Parsed(
                R"({"property": "cf", "name": "12", "old_value": "Low", "new_value": "High"})"),
            names) == L"Severity changed from Low to High");
    CHECK(
        DescribeJournalDetail(
            Parsed(
                R"({"property": "cf", "name": "99", "old_value": "", "new_value": "x"})"),
            names) == L"Custom field 99 set to x");
    CHECK(DescribeJournalDetail(
              Parsed(R"({"property": "relation", "name": "blocks", "new_value": "40"})"),
              names) == L"Relation blocks added: #40");
    CHECK(DescribeJournalDetail(
              Parsed(R"({"property": "attr", "name": "parent_id", "new_value": "7"})"),
              names) == L"Parent task set to #7");

    const std::vector<PullEvent> events = ParseJournals(Parsed(kJournals), names);
    REQUIRE(events.size() == 3);
    CHECK(events[0].author == L"Bo Chen");
    CHECK(events[0].action == L"updated");
    CHECK(events[0].body ==
          L"Status changed from New to In Progress\n% Done changed from 0% to 30%");
    CHECK(events[1].action == L"commented privately");
    CHECK(events[1].body == L"Thanks!");
    CHECK(events[2].action == L"updated and commented");
    CHECK(events[2].body == L"File added: log.txt\n\nSee log");
}

TEST_CASE("redmine request bodies") {
    std::vector<IssueField> fields;
    fields.push_back(MakeField("status_id", L"", FieldKind::Choice, false, {}, {3}));
    fields.push_back(MakeField("assigned_to_id", L"", FieldKind::Choice, true));
    IssueField severity = MakeField("cf:12", L"", FieldKind::Text);
    severity.text       = L"High";
    fields.push_back(severity);
    IssueField tags = MakeField("cf:13", L"", FieldKind::Text);
    tags.text       = L"a, b ,";
    tags.multiple   = true;
    fields.push_back(tags);
    CHECK(DumpJson(RedmineFieldsBody(fields)) ==
          R"({"issue":{"assigned_to_id":"","custom_fields":[{"id":12,"value":"High"},)"
          R"({"id":13,"value":["a","b"]}],"status_id":3}})");

    TimeEntry entry;
    entry.hours    = 1.5;
    entry.activity = 9;
    entry.date     = L"2026-12-16";
    entry.comment  = L"Review";
    CHECK(DumpJson(RedmineTimeBody(31, entry)) ==
          R"({"time_entry":{"activity_id":9,"comments":"Review","hours":1.5,)"
          R"("issue_id":31,"spent_on":"2026-12-16"}})");
    CHECK(DumpJson(RedmineTimeBody(31, {2, 0, {}, {}})) ==
          R"({"time_entry":{"comments":"","hours":2.0,"issue_id":31}})");
}

TEST_CASE("a closed or open status is picked") {
    const Json statuses = Parsed(R"([{"id": 1, "name": "New", "is_closed": false},
        {"id": 2, "name": "Doing", "is_closed": false}, {"id": 5, "name": "Closed", "is_closed": true},
        {"id": 6, "name": "Rejected", "is_closed": true}])");
    const std::vector<Json> list(statuses.begin(), statuses.end());
    CHECK(PickStatus(list, true, 0) == 5);
    CHECK(PickStatus(list, true, 6) == 6);
    CHECK(PickStatus(list, false, 2) == 2);
    CHECK(PickStatus(list, false, 5) == 1);
    CHECK_FALSE(PickStatus({}, true, 0));
}

TEST_CASE("redmine projects parse") {
    const Json json     = Parsed(R"([{"id": 1, "identifier": "tools", "name": "Tools"},
        {"id": 2, "identifier": "cli", "name": "CLI", "parent": {"id": 1, "name": "Tools"}},
        {"id": 3, "name": "No identifier"}])");
    const auto projects = ParseRedmineProjects(
        std::vector<Json>(json.begin(), json.end()));
    REQUIRE(projects.size() == 2);
    CHECK(projects[1].identifier == L"cli");
    CHECK(projects[1].parent == L"Tools");
}

TEST_CASE("hours are read in several forms") {
    CHECK(ParseHours(L"1.5") == 1.5);
    CHECK(ParseHours(L" 1,25 ") == 1.25);
    CHECK(ParseHours(L"1:30") == 1.5);
    CHECK(ParseHours(L"90m") == 1.5);
    CHECK(ParseHours(L"2h") == 2.0);
    CHECK(ParseHours(L"2 h") == 2.0);
    CHECK_FALSE(ParseHours(L"0"));
    CHECK_FALSE(ParseHours(L"1:75"));
    CHECK_FALSE(ParseHours(L"abc"));
    CHECK_FALSE(ParseHours(L""));
    CHECK_FALSE(ParseHours(L"1.2.3"));
}

TEST_CASE("forge issue fields round trip") {
    IssueFields fields;
    fields.labels = {
        {11, L"bug"},
        {12, L"ui" }
    };
    fields.assignees  = {L"ann", L"bo"};
    fields.milestones = {
        {7, L"1.0"}
    };
    Issue issue;
    issue.labels                 = {L"ui"};
    issue.assignees              = {L"bo"};
    issue.milestoneId            = 8;
    issue.milestone              = L"old";
    std::vector<IssueField> list = ForgeIssueFields(fields, &issue);
    REQUIRE(list.size() == 3);
    CHECK(list[0].selected == std::vector<std::int64_t>{12});
    CHECK(list[1].selected == std::vector<std::int64_t>{2});
    CHECK(list[2].choices.size() == 2);
    CHECK(list[2].selected == std::vector<std::int64_t>{8});

    list[0].selected = {11, 12};
    list[2].selected.clear();
    IssueFields     lookup;
    const IssueEdit edit = ForgeIssueEdit(list, &lookup);
    CHECK(edit.labels == std::vector<std::wstring>{L"bug", L"ui"});
    CHECK(edit.assignees == std::vector<std::wstring>{L"bo"});
    CHECK(edit.milestone == 0);
    REQUIRE(lookup.labels.size() == 2);
    CHECK(lookup.labels[0].id == 11);
    CHECK(ForgeIssueFields({}, nullptr).empty());
}

TEST_CASE("a repository links a redmine project in its own config") {
    const TempRepo repo("gittools-tests-redmine-link");
    CHECK_FALSE(LoadRedmineLink(repo.Path()));
    CHECK(IssueSource(repo.Path()).empty());
    REQUIRE(SaveRedmineLink({L"https://r.example.com", L"tools"}, repo.Path()));
    const std::optional<RedmineLink> link = LoadRedmineLink(repo.Path());
    REQUIRE(link);
    CHECK(link->url == L"https://r.example.com");
    CHECK(link->project == L"tools");
    CHECK(IssueSource(repo.Path()) == L"redmine");
    CHECK(repo.Output({L"config", L"--local", L"--get", L"gittools.redmine.project"}) ==
          L"tools");
    REQUIRE(SetIssueSource(L"forge", repo.Path()));
    CHECK(IssueSource(repo.Path()) == L"forge");

    const GitResult<TrackerPtr> tracker = OpenTracker(repo.Path(), nullptr);
    CHECK_FALSE(tracker);
    REQUIRE(SetIssueSource(L"redmine", repo.Path()));
    const GitResult<TrackerPtr> redmine = OpenTracker(repo.Path(), nullptr);
    REQUIRE(redmine);
    CHECK((*redmine)->Kind() == TrackerKind::Redmine);
    CHECK((*redmine)->IssueUrl(4) == L"https://r.example.com/issues/4");
    CHECK((*redmine)->Reference(4, L"refs") == L"refs #4");
    CHECK((*redmine)->Reference(4, {}) == L"#4");
    CHECK((*redmine)->LogsTime());
}

TEST_CASE("redmine and forge trackers tell their own references apart") {
    const RedmineTracker redmine(RedmineClient(L"https://r.example.com", {}, {}),
                                 L"tools");
    CHECK(redmine.IsLocal({4, {}, {}}));
    CHECK(redmine.IsLocal({4, {}, L"https://R.example.com/issues/4"}));
    CHECK_FALSE(redmine.IsLocal({4, {}, L"https://github.com/o/r/issues/4"}));
    CHECK_FALSE(redmine.IsLocal({4, L"o/r", {}}));
    CHECK(redmine.RefUrl({4, {}, {}}) == L"https://r.example.com/issues/4");
    CHECK(redmine.RefUrl({4, L"o/r", {}}).empty());

    const ForgeTracker forge(ForgeClient(
        {ForgeKind::GitHub, *ParseRemoteUrl(L"https://github.com/o/r.git"), L"origin"},
        {}, {}));
    CHECK(forge.IsLocal({4, {}, {}}));
    CHECK(forge.IsLocal({4, L"O/R", {}}));
    CHECK_FALSE(forge.IsLocal({4, L"x/y", {}}));
    CHECK(forge.RefUrl({4, L"x/y", {}}) == L"https://github.com/x/y/issues/4");
}

TEST_CASE("issue numbers are found in commit messages") {
    CHECK(IssueNumbersIn(L"Fix the crash, refs #12 and fixes #7.") ==
          std::vector<std::int64_t>{12, 7});
    CHECK(IssueNumbersIn(L"(#3) #3 #4x a#5 o/r#6 &#38; ##7 #0 #") ==
          std::vector<std::int64_t>{3});
}

TEST_CASE("pushed commits keep the ones that mention issues, oldest first") {
    const std::wstring log = L"bbb\x1f"
                             L"Second\x1f"
                             L"Second\n\nrefs #4\x1e\n"
                             L"aaa\x1f"
                             L"First\x1f"
                             L"First #4 #5\n\x1e\n"
                             L"ccc\x1f"
                             L"Plain\x1f"
                             L"Plain\n\x1e";
    const std::vector<PushedCommit> commits = ParsePushedCommits(log);
    REQUIRE(commits.size() == 2);
    CHECK(commits[0].sha == L"aaa");
    CHECK(commits[0].issues == std::vector<std::int64_t>{4, 5});
    CHECK(commits[1].subject == L"Second");

    PushNotes notes;
    notes.commits    = commits;
    notes.commitBase = L"https://g/o/r/commit/";
    CHECK(PushNoteText(notes, 4, L" Pushed to main. ") ==
          L"Pushed to main.\n\n* aaa First - https://g/o/r/commit/aaa\n"
          L"* bbb Second - https://g/o/r/commit/bbb");
    notes.commitBase.clear();
    CHECK(PushNoteText(notes, 5, {}) == L"* aaa First");
}

TEST_CASE("push notes are planned only for a redmine repository") {
    const TempRepo repo("gittools-tests-redmine-push");
    repo.Write("a.txt", "a\n");
    repo.Commit(L"first refs #9");
    CHECK_FALSE(PlanPushNotes(L"main", false, L"origin", repo.Path()));
    REQUIRE(SaveRedmineLink({L"https://r.example.com", L"tools"}, repo.Path()));
    repo.Git({L"remote", L"add", L"origin", L"https://github.com/o/r.git"});
    const std::optional<PushNotes> notes = PlanPushNotes(L"main", false, L"origin",
                                                         repo.Path());
    REQUIRE(notes);
    REQUIRE(notes->commits.size() == 1);
    CHECK(notes->commits[0].issues == std::vector<std::int64_t>{9});
    CHECK(notes->commitBase == L"https://github.com/o/r/commit/");
    CHECK(notes->tracker->Project() == L"tools");
    REQUIRE(SetIssueSource(L"forge", repo.Path()));
    CHECK_FALSE(PlanPushNotes(L"main", false, L"origin", repo.Path()));
}
