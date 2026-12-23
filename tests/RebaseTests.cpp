#include "TempRepo.hpp"
#include "git/Rebase.hpp"
#include "git/WorkTree.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace git_tools;

namespace {

std::wstring CaptureEditor(const std::wstring& dest) {
    return L"f() { cp \"$1\" " + ShellQuote(dest) + L"; : > \"$1\"; }; f";
}

std::wstring WriteEditor(const std::wstring& todo) {
    return L"cp " + ShellQuote(todo);
}

TodoItem Item(TodoAction action, const wchar_t* sha, const wchar_t* message) {
    TodoItem item;
    item.action   = action;
    item.sha      = sha;
    item.subject  = message;
    item.message  = message;
    item.original = message;
    return item;
}

}

TEST_CASE("rebase todo lines are parsed into actions and kept lines") {
    const std::vector<TodoItem> items = ParseTodo(L"pick 1111111 first one\n"
                                                  L"  s 2222222 # second\r\n"
                                                  L"# comment\n"
                                                  L"\n"
                                                  L"fixup -C 3333333 third\n"
                                                  L"exec make test\n"
                                                  L"update-ref refs/heads/topic\n"
                                                  L"noop\n"
                                                  L"d 4444444\n");
    REQUIRE(items.size() == 6);
    CHECK(items[0].action == TodoAction::Pick);
    CHECK(items[0].sha == L"1111111");
    CHECK(items[0].subject == L"first one");
    CHECK(items[1].action == TodoAction::Squash);
    CHECK(items[1].subject == L"second");
    CHECK(items[2].action == TodoAction::Other);
    CHECK(items[2].raw == L"fixup -C 3333333 third");
    CHECK(items[3].action == TodoAction::Other);
    CHECK(items[3].raw == L"exec make test");
    CHECK(items[4].raw == L"update-ref refs/heads/topic");
    CHECK(items[5].action == TodoAction::Drop);
    CHECK(items[5].subject.empty());

    CHECK(ActionFromLetter(L'S') == TodoAction::Squash);
    CHECK(ActionFromLetter(L'x') == std::nullopt);
}

TEST_CASE("a squash or fixup needs an earlier commit") {
    CHECK(CheckTodo({}) == L"The list has no commits.");
    CHECK(CheckTodo({Item(TodoAction::Pick, L"a", L"one")}).empty());
    CHECK_FALSE(CheckTodo({Item(TodoAction::Fixup, L"a", L"one")}).empty());
    CHECK(CheckTodo({Item(TodoAction::Pick, L"a", L"one"),
                     Item(TodoAction::Drop, L"b", L"two"),
                     Item(TodoAction::Squash, L"c", L"three")})
              .empty());
}

TEST_CASE("edited messages become amend steps after their group") {
    std::vector<TodoItem> items = {
        Item(TodoAction::Reword, L"a", L"one"),   Item(TodoAction::Reword, L"b", L"two"),
        Item(TodoAction::Squash, L"c", L"three"), Item(TodoAction::Fixup, L"d", L"four"),
        Item(TodoAction::Pick, L"e", L"five"),
    };
    items[1].message = L"two edited";
    std::vector<std::wstring> stored;
    const std::wstring        todo = FormatTodo(items, [&](const std::wstring& message) {
        stored.push_back(message);
        return L"/tmp/it's";
    });
    CHECK(todo == L"pick a one\n"
                  L"pick b two\n"
                  L"fixup c three\n"
                  L"fixup d four\n"
                  L"exec git commit --amend --allow-empty -q -F '/tmp/it'\\''s' && rm -f "
                  L"'/tmp/it'\\''s'\n"
                  L"pick e five\n");
    CHECK(stored == std::vector<std::wstring>{L"two edited\n\nthree"});
    CHECK(GroupMessage(items, 0) == L"one");
}

TEST_CASE("squashed messages follow git's autosquash rules") {
    CHECK(SquashMessage(L"Add feature\n", L"More work") == L"Add feature\n\nMore work");
    CHECK(SquashMessage(L"Add feature", L"fixup! Add feature") == L"Add feature");
    CHECK(SquashMessage(L"Add feature", L"fixup! Add feature\n\nignored") ==
          L"Add feature");
    CHECK(SquashMessage(L"Add feature", L"squash! Add feature") == L"Add feature");
    CHECK(SquashMessage(L"Add feature", L"squash! Add feature\n\n\nDetails\n") ==
          L"Add feature\n\nDetails");
    CHECK(SquashMessage(L"Add feature", L"amend! Add feature") == L"Add feature");
    CHECK(SquashMessage(L"Add feature", L"amend! Add feature\n\nAdd the feature") ==
          L"Add the feature");
    CHECK(SquashMessage(L"", L"Only") == L"Only");

    std::vector<TodoItem> items = {
        Item(TodoAction::Pick, L"a", L"one"),
        Item(TodoAction::Squash, L"b", L"fixup! one"),
        Item(TodoAction::Squash, L"c", L"two"),
    };
    CHECK(GroupMessage(items, 0) == L"one\n\ntwo");
}

TEST_CASE("groups with squashes take the combined message the user confirmed") {
    std::vector<TodoItem> items = {
        Item(TodoAction::Pick, L"a", L"one"),   Item(TodoAction::Squash, L"b", L"two"),
        Item(TodoAction::Pick, L"c", L"three"), Item(TodoAction::Fixup, L"d", L"four"),
        Item(TodoAction::Edit, L"e", L"five"),  Item(TodoAction::Squash, L"f", L"six"),
    };
    CHECK(SquashHeads(items) == std::vector<size_t>{0, 4});
    items[0].combined = L"one and two\n";
    CHECK(GroupMessage(items, 0) == L"one and two");
    CHECK(GroupMessage(items, 4) == L"five\n\nsix");
    std::vector<std::wstring> stored;
    const std::wstring        todo = FormatTodo(items, [&](const std::wstring& message) {
        stored.push_back(message);
        return L"m";
    });
    CHECK(todo == L"pick a one\nfixup b two\nexec git commit --amend --allow-empty -q -F "
                  L"'m' && rm -f 'm'\npick c three\nfixup d four\nedit e five\nfixup f "
                  L"six\nexec git commit --amend --allow-empty -q -F 'm' && rm -f 'm'\n");
    CHECK(stored == std::vector<std::wstring>{L"one and two", L"five\n\nsix"});
}

TEST_CASE("an interactive rebase runs the edited list without stopping") {
    const TempRepo repo("gittools-tests-rebase");
    for (const wchar_t* subject : {L"c1", L"c2", L"c3", L"c4", L"c5"}) {
        repo.Write(WideToUtf8(subject) + ".txt", "x\n");
        repo.Git({L"add", L"."});
        repo.Git({L"commit", L"-q", L"-m", subject});
    }
    const std::wstring gitDir = repo.Path() + L"/.git";
    const std::wstring before = repo.Output({L"rev-parse", L"HEAD"});

    RebaseOptions options;
    options.upstream                       = L"HEAD~4";
    GitResult<std::vector<TodoItem>> items = ProbeTodo(options, CaptureEditor,
                                                       repo.Path());
    REQUIRE(items);
    REQUIRE(items->size() == 4);
    CHECK(LoadOperation(gitDir).operation == Operation::None);
    CHECK((*items)[0].subject == L"c2");
    CHECK((*items)[0].original == L"c2");
    CHECK((*items)[0].fullSha.size() == 40);

    (*items)[0].action  = TodoAction::Reword;
    (*items)[0].message = L"c2 reworded\n\nwith a body";
    (*items)[2].action  = TodoAction::Squash;
    (*items)[2].message = L"c4 note";
    (*items)[3].action  = TodoAction::Drop;

    const GitResult<UndoRecord> undo = RecordHead(L"rebase", repo.Path());
    REQUIRE(undo);
    SaveUndo(gitDir, *undo);
    REQUIRE(StartRebase(options, *items, WriteEditor, repo.Path()));
    CHECK(LoadOperation(gitDir).operation == Operation::None);
    CHECK(repo.Output({L"log", L"--format=%s", L"-3"}) == L"c3\nc2 reworded\nc1");
    CHECK(repo.Output({L"log", L"-1", L"--format=%B"}) == L"c3\n\nc4 note");
    CHECK(repo.Output({L"log", L"-1", L"--format=%b", L"HEAD~1"}) == L"with a body");

    const std::optional<UndoRecord> loaded = LoadUndo(gitDir);
    REQUIRE(loaded);
    CHECK(loaded->branch == L"main");
    CHECK(loaded->before == before);
    REQUIRE(UndoRewrite(*loaded, repo.Path()));
    CHECK(repo.Output({L"rev-parse", L"HEAD"}) == before);
    ClearUndo(gitDir);
    CHECK_FALSE(LoadUndo(gitDir));
}

TEST_CASE("an edit step stops the rebase until it is continued") {
    const TempRepo repo("gittools-tests-rebase-edit");
    repo.Commit(L"base");
    repo.Commit(L"first");
    repo.Commit(L"second");
    const std::wstring gitDir = repo.Path() + L"/.git";

    RebaseOptions options;
    options.upstream                       = L"HEAD~2";
    GitResult<std::vector<TodoItem>> items = ProbeTodo(options, CaptureEditor,
                                                       repo.Path());
    REQUIRE(items);
    REQUIRE(items->size() == 2);
    (*items)[0].action = TodoAction::Edit;
    REQUIRE(StartRebase(options, *items, WriteEditor, repo.Path()));
    const OperationState stopped = LoadOperation(gitDir);
    CHECK(stopped.operation == Operation::Rebase);
    CHECK(stopped.step == 1);
    CHECK(stopped.total == 2);
    REQUIRE(ContinueOperation(Operation::Rebase, repo.Path()));
    CHECK(LoadOperation(gitDir).operation == Operation::None);
    CHECK(repo.Output({L"log", L"--format=%s", L"-2"}) == L"second\nfirst");
}

TEST_CASE("a probe of a dirty tree reports git's error") {
    const TempRepo repo("gittools-tests-rebase-dirty");
    repo.Write("f.txt", "1\n");
    repo.Git({L"add", L"."});
    repo.Git({L"commit", L"-q", L"-m", L"base"});
    repo.Commit(L"next");
    repo.Write("f.txt", "2\n");
    RebaseOptions options;
    options.upstream = L"HEAD~1";
    CHECK_FALSE(ProbeTodo(options, CaptureEditor, repo.Path()));
    options.autostash                            = true;
    const GitResult<std::vector<TodoItem>> items = ProbeTodo(options, CaptureEditor,
                                                             repo.Path());
    REQUIRE(items);
    CHECK(items->size() == 1);
    CHECK(repo.Read("f.txt") == "2\n");
}

TEST_CASE("one-shot rewrites reword, squash, drop and fix up a commit") {
    const TempRepo repo("gittools-tests-rewrite");
    for (const wchar_t* subject : {L"c1", L"c2", L"c3", L"c4"}) {
        repo.Write(WideToUtf8(subject) + ".txt", "x\n");
        repo.Git({L"add", L"."});
        repo.Git({L"commit", L"-q", L"-m", subject});
    }
    const auto sha = [&](const wchar_t* revision) {
        return repo.Output({L"rev-parse", revision});
    };
    const auto subjects = [&] { return repo.Output({L"log", L"--format=%s"}); };

    GitResult<RewritePlan> plan = PlanRewrite(RewriteKind::Reword, sha(L"HEAD~2"),
                                              CaptureEditor, repo.Path());
    REQUIRE(plan);
    CHECK(plan->message == L"c2");
    CHECK(plan->items.size() == 3);
    REQUIRE(ApplyRewrite(std::move(*plan), L"c2 new", WriteEditor, repo.Path()));
    CHECK(subjects() == L"c4\nc3\nc2 new\nc1");

    plan = PlanRewrite(RewriteKind::Squash, sha(L"HEAD~1"), CaptureEditor, repo.Path());
    REQUIRE(plan);
    CHECK(plan->message == L"c2 new\n\nc3");
    REQUIRE(ApplyRewrite(std::move(*plan), L"c2 and c3", WriteEditor, repo.Path()));
    CHECK(subjects() == L"c4\nc2 and c3\nc1");
    CHECK(repo.Output({L"show", L"--format=", L"--name-only", L"HEAD~1"}) ==
          L"c2.txt\nc3.txt");

    repo.Write("dirty.txt", "keep\n");
    plan = PlanRewrite(RewriteKind::Drop, sha(L"HEAD"), CaptureEditor, repo.Path());
    REQUIRE(plan);
    REQUIRE(ApplyRewrite(std::move(*plan), {}, WriteEditor, repo.Path()));
    CHECK(subjects() == L"c2 and c3\nc1");
    CHECK(repo.Read("dirty.txt") == "keep\n");

    CHECK_FALSE(
        PlanRewrite(RewriteKind::Fixup, sha(L"HEAD~1"), CaptureEditor, repo.Path()));
    CHECK(subjects() == L"c2 and c3\nc1");
    repo.Write("c1.txt", "fixed\n");
    repo.Git({L"add", L"c1.txt"});
    repo.Write("c2.txt", "unstaged\n");
    plan = PlanRewrite(RewriteKind::Fixup, sha(L"HEAD~1"), CaptureEditor, repo.Path());
    REQUIRE(plan);
    REQUIRE(ApplyRewrite(std::move(*plan), {}, WriteEditor, repo.Path()));
    CHECK(subjects() == L"c2 and c3\nc1");
    CHECK(repo.Output({L"show", L"HEAD~1:c1.txt"}) == L"fixed");
    CHECK(repo.Read("c2.txt") == "unstaged\n");

    CHECK_FALSE(
        PlanRewrite(RewriteKind::Squash, sha(L"HEAD~1"), CaptureEditor, repo.Path()));
    plan = PlanRewrite(RewriteKind::Reword, sha(L"HEAD~1"), CaptureEditor, repo.Path());
    REQUIRE(plan);
    CHECK(plan->options.root);

    repo.Write("c1.txt", "fixed again\n");
    repo.Git({L"add", L"c1.txt"});
    repo.Git({L"commit", L"-q", L"--fixup=HEAD"});
    plan = PlanRewrite(RewriteKind::Squash, sha(L"HEAD"), CaptureEditor, repo.Path());
    REQUIRE(plan);
    CHECK(plan->message == L"c2 and c3");
}

TEST_CASE("rewrites refuse commits off the branch and histories with merges") {
    const TempRepo repo("gittools-tests-rewrite-merges");
    repo.Commit(L"base");
    repo.Git({L"branch", L"side"});
    repo.Commit(L"main work");
    repo.Git({L"checkout", L"-q", L"side"});
    repo.Commit(L"side work");
    const std::wstring side = repo.Output({L"rev-parse", L"HEAD"});
    repo.Git({L"checkout", L"-q", L"main"});
    CHECK_FALSE(PlanRewrite(RewriteKind::Drop, side, CaptureEditor, repo.Path()));
    repo.Git({L"merge", L"-q", L"--no-ff", L"-m", L"merge", L"side"});
    CHECK_FALSE(PlanRewrite(RewriteKind::Reword, side, CaptureEditor, repo.Path()));
    CHECK_FALSE(PlanRewrite(RewriteKind::Reword, repo.Output({L"rev-parse", L"HEAD"}),
                            CaptureEditor, repo.Path()));
    repo.Commit(L"after merge");
    CHECK(PlanRewrite(RewriteKind::Reword, repo.Output({L"rev-parse", L"HEAD"}),
                      CaptureEditor, repo.Path()));
}
