#include "git/CommitStore.hpp"

#include <doctest/doctest.h>

#include <cstdio>
#include <optional>
#include <string>

using namespace git_tools;

namespace {

std::string HashOf(size_t i) {
    char buf[41];
    std::snprintf(buf, sizeof(buf), "%040zx", i + 1);
    return buf;
}

std::string Record(size_t i) {
    const std::string hash = HashOf(i);
    return hash + '\x1f' + hash.substr(0, 7) + '\x1f' + "Ann Author" + '\x1f' +
           "ann@example.com" + '\x1f' + "2024-01-02 03:04:05" + '\x1f' + "Subject " +
           std::to_string(i);
}

std::wstring Wide(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

}

TEST_CASE("CommitStore returns appended commits") {
    CommitStore store;
    CHECK(store.Append(Record(0)));
    CHECK(store.Append("\n" + Record(1)));
    CHECK_FALSE(store.Append(""));
    CHECK_FALSE(store.Append("not a record"));
    REQUIRE(store.size() == 2);

    const Commit c = store.At(1);
    CHECK(c.fullSha == Wide(HashOf(1)));
    CHECK(c.shortSha == Wide(HashOf(1).substr(0, 7)));
    CHECK(c.author == L"Ann Author");
    CHECK(c.authorEmail == L"ann@example.com");
    CHECK(c.date == L"2024-01-02 03:04:05");
    CHECK(c.subject == L"Subject 1");

    CHECK(store.Sha(0) == Wide(HashOf(0)));
    CHECK(store.IndexOf(Wide(HashOf(1))) == 1);
    CHECK(store.IndexOf(Wide(HashOf(7))) == CommitStore::npos);
}

TEST_CASE("CommitStore keeps a date it cannot pack as text") {
    CommitStore       store;
    const std::string hash = HashOf(0);
    REQUIRE(store.Append(hash + '\x1f' + "abc1234" + '\x1f' + "A" + '\x1f' + "a@b" +
                         '\x1f' + "3 days ago" + '\x1f' + "Relative"));
    const Commit c = store.At(0);
    CHECK(c.date == L"3 days ago");
    CHECK(c.subject == L"Relative");
}

TEST_CASE("CommitStore unloads far pages and restores them") {
    constexpr size_t kCount = 3 * 4096 + 10;
    CommitStore      store;
    for (size_t i = 0; i < kCount; ++i) REQUIRE(store.Append(Record(i)));
    CHECK(store.At(5000).subject == L"Subject 5000");

    store.SetResidentLimit(1);
    REQUIRE(store.NeedsRestore(0));
    CHECK(store.Sha(10) == Wide(HashOf(10)));
    CHECK_FALSE(store.NeedsRestore(kCount - 1));

    const std::string revisions = store.Revisions(0);
    CHECK(revisions.starts_with(HashOf(0) + "\n" + HashOf(1) + "\n"));

    std::string output;
    for (size_t i = 0; i < 4096; ++i) output += Record(i) + '\0';
    CHECK(store.Restore(0, output));
    CHECK_FALSE(store.NeedsRestore(0));
    CHECK(store.At(42).subject == L"Subject 42");
}

TEST_CASE("CommitStore rejects a restore that does not match the page") {
    constexpr size_t kCount = 2 * 4096 + 1;
    CommitStore      store;
    for (size_t i = 0; i < kCount; ++i) REQUIRE(store.Append(Record(i)));
    store.SetResidentLimit(1);
    REQUIRE(store.NeedsRestore(0));
    CHECK_FALSE(store.Restore(0, Record(1) + '\0'));
    CHECK_FALSE(store.NeedsRestore(0));
    CHECK(store.At(0).fullSha == Wide(HashOf(0)));
}

TEST_CASE("commit dates pack to seconds since 1970 and format back") {
    CHECK(PackCommitDate("1970-01-01 00:00:00") == 0u);
    CHECK(PackCommitDate("1970-01-02 00:00:01") == 86401u);
    CHECK(PackCommitDate("2106-02-07 06:28:14") == 4294967294u);
    for (const char* text : {"1970-01-01 00:00:00", "2024-02-29 23:59:59",
                             "2000-03-01 12:00:00", "2106-02-07 06:28:14"}) {
        const std::optional<uint32_t> packed = PackCommitDate(text);
        REQUIRE(packed);
        CHECK(FormatCommitDate(*packed) == Wide(text));
    }
}

TEST_CASE("dates that cannot be packed are rejected") {
    for (const char* text :
         {"2023-02-29 00:00:00", "2024-13-01 00:00:00", "2024-01-01 24:00:00",
          "1969-12-31 23:59:59", "2106-02-07 06:28:15", "2024-01-02T03:04:05",
          "2024-01-02 03:04:5x", "2024-1-02 03:04:05", "3 days ago", ""}) {
        CHECK_FALSE(PackCommitDate(text));
    }
}

TEST_CASE("CommitStore can leave sealing full pages to the caller") {
    constexpr size_t kCount = 2 * 4096 + 1;
    CommitStore      store;
    store.DeferSealing();
    for (size_t i = 0; i < kCount; ++i) REQUIRE(store.Append(Record(i)));

    const std::optional<CommitStore::SealJob> first = store.NextSeal();
    REQUIRE(first);
    CHECK(first->page == 0);
    CHECK(first->text.find("Subject 4095") != std::string_view::npos);
    TextCodec packer;
    store.FinishSeal(first->page, packer.Pack(first->text));
    CHECK(store.At(17).subject == L"Subject 17");

    const std::optional<CommitStore::SealJob> second = store.NextSeal();
    REQUIRE(second);
    CHECK(second->page == 1);
    store.FinishSeal(second->page, std::nullopt);
    CHECK(store.At(4100).subject == L"Subject 4100");
    CHECK_FALSE(store.NextSeal());

    store.SetResidentLimit(1);
    CHECK(store.NeedsRestore(0) != store.NeedsRestore(4096));
}
