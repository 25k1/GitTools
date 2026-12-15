#include "util/Text.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace git_tools;

TEST_CASE("ParseDigits accepts only non-empty digit strings") {
    long long value = -1;
    CHECK(ParseDigits(std::string_view("12345"), value));
    CHECK(value == 12345);
    CHECK_FALSE(ParseDigits(std::string_view(""), value));
    CHECK_FALSE(ParseDigits(std::string_view("12a"), value));
    CHECK_FALSE(ParseDigits(std::wstring_view(L"-1"), value));
}

TEST_CASE("ParseDigits caps huge values") {
    long long value = 0;
    CHECK(ParseDigits(std::string_view("99999999999999999999999"), value));
    CHECK(value == (1LL << 40));
}

TEST_CASE("Trim and TrimRight remove whitespace") {
    CHECK(TrimRight(std::string_view("abc \t\r\n")) == "abc");
    CHECK(TrimRight(std::wstring_view(L"   ")).empty());
    CHECK(Trim(L"  a b  ") == L"a b");
    CHECK(Trim(L"").empty());
}

TEST_CASE("ForEachLine strips CR and keeps a trailing empty line") {
    std::vector<std::wstring> lines;
    ForEachLine(L"one\r\ntwo\nthree\n",
                [&](std::wstring_view line) { lines.emplace_back(line); });
    CHECK(lines == std::vector<std::wstring>{L"one", L"two", L"three", L""});
}

TEST_CASE("ForEachLine stops when the callback returns false") {
    int calls = 0;
    ForEachLine(L"a\nb\nc", [&](std::wstring_view) { return ++calls < 2; });
    CHECK(calls == 2);
}

TEST_CASE("Split keeps empty fields") {
    CHECK(Split(L"a,,b,", L',') == std::vector<std::wstring>{L"a", L"", L"b", L""});
    CHECK(Split(L"", L',') == std::vector<std::wstring>{L""});
}

TEST_CASE("Join and Concat") {
    CHECK(Join({L"a", L"b", L"c"}, L", ") == L"a, b, c");
    CHECK(Join({}, L",").empty());
    CHECK(Concat({L"log"}, {L"-z", L"HEAD"}) ==
          std::vector<std::wstring>{L"log", L"-z", L"HEAD"});
}

TEST_CASE("WrapPoints breaks at spaces, or mid-word when it must") {
    CHECK(WrapPoints(L"hello world foo", 7) == std::vector<size_t>{0, 6, 12});
    CHECK(WrapPoints(L"abcdefghij", 4) == std::vector<size_t>{0, 4, 8});
    CHECK(WrapPoints(L"short", 0) == std::vector<size_t>{0});
    CHECK(WrapPoints(L"short", 80) == std::vector<size_t>{0});
}

TEST_CASE("Line ending normalisation") {
    CHECK(NormalizeCRLF(L"a\nb\r\nc") == L"a\r\nb\r\nc");
    CHECK(NormalizeLF(L"a\r\nb\rc") == L"a\nbc");
}

TEST_CASE("IsOneOf and StartsWithAny") {
    constexpr std::wstring_view set[] = {L"--oneline", L"--pretty"};
    CHECK(IsOneOf(L"--pretty", set));
    CHECK_FALSE(IsOneOf(L"--pretty=x", set));
    CHECK(StartsWithAny(L"--pretty=x", set));
    CHECK_FALSE(StartsWithAny(L"-p", set));
}
