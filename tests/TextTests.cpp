#include "util/Text.hpp"

#include <doctest/doctest.h>

#include <climits>
#include <string>
#include <vector>

using namespace git_tools;

TEST_CASE("ParseUnsigned accepts only non-empty digit strings") {
    CHECK(ParseUnsigned(std::string_view("12345")) == 12345u);
    CHECK(ParseUnsigned(std::wstring_view(L"007")) == 7u);
    CHECK_FALSE(ParseUnsigned(std::string_view("")));
    CHECK_FALSE(ParseUnsigned(std::string_view("12a")));
    CHECK_FALSE(ParseUnsigned(std::string_view("+1")));
    CHECK_FALSE(ParseUnsigned(std::wstring_view(L"-1")));
    CHECK_FALSE(ParseUnsigned(std::wstring_view(L" 1")));
    CHECK_FALSE(ParseUnsigned(std::wstring_view(L"\uFF11")));
}

TEST_CASE("ParseUnsigned rejects values that do not fit") {
    CHECK(ParseUnsigned(std::string_view("18446744073709551615")) ==
          18446744073709551615u);
    CHECK_FALSE(ParseUnsigned(std::string_view("18446744073709551616")));
    CHECK_FALSE(ParseUnsigned(std::wstring_view(L"999999999999999999999")));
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
    CHECK(WrapPoints(L"ab cdef ghij", 7) == std::vector<size_t>{0, 8});
    CHECK(WrapPoints(L"abcd efgh", 4) == std::vector<size_t>{0, 5});
    CHECK(WrapPoints(L"aaaa bbbb cccc dddd", 9, 6) == std::vector<size_t>{0, 10, 15});
    CHECK(WrapPoints(L"abcdefghij", 4, 2) == std::vector<size_t>{0, 4, 6, 8});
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

TEST_CASE("FieldReader yields fields without a trailing empty one") {
    FieldReader<char> reader(std::string_view("a\0\0b\0", 5), '\0');
    CHECK(reader.Next() == std::optional<std::string_view>("a"));
    CHECK(reader.Next() == std::optional<std::string_view>(""));
    CHECK(reader.Next() == std::optional<std::string_view>("b"));
    CHECK_FALSE(reader.Next());
}

TEST_CASE("SplitFields needs exactly N fields and keeps the rest in the last") {
    const auto three = SplitFields<3>(std::wstring_view(L"a|b|c|d"), L'|');
    REQUIRE(three);
    CHECK((*three)[0] == L"a");
    CHECK((*three)[2] == L"c|d");
    CHECK_FALSE(SplitFields<3>(std::wstring_view(L"a|b"), L'|'));
    CHECK(SplitFields<1>(std::wstring_view(L""), L'|'));
}

TEST_CASE("JoinFormat puts the separator between fields") {
    constexpr std::array<std::wstring_view, 3> fields = {L"%H", L"%h", L"%s"};
    CHECK(JoinFormat(fields, L"%x1f") == L"%H%x1f%h%x1f%s");
}

TEST_CASE("ReplaceAll replaces every occurrence without rescanning replacements") {
    std::wstring text = L"%1 -n%L %1";
    CHECK(ReplaceAll(text, L"%1", L"a%1b"));
    CHECK(text == L"a%1b -n%L a%1b");
    CHECK(ReplaceAll(text, L"%L", L""));
    CHECK(text == L"a%1b -n a%1b");
    CHECK_FALSE(ReplaceAll(text, L"%X", L"y"));
    CHECK_FALSE(ReplaceAll(text, L"", L"y"));
}

TEST_CASE("ParseInt accepts the whole int range and nothing else") {
    CHECK(ParseInt(L"0") == 0);
    CHECK(ParseInt(L"-15") == -15);
    CHECK(ParseInt(L"2147483647") == 2147483647);
    CHECK(ParseInt(L"-2147483648") == INT_MIN);
    CHECK_FALSE(ParseInt(L"2147483648"));
    CHECK_FALSE(ParseInt(L"-2147483649"));
    CHECK_FALSE(ParseInt(L""));
    CHECK_FALSE(ParseInt(L"-"));
    CHECK_FALSE(ParseInt(L"+1"));
    CHECK_FALSE(ParseInt(L"--1"));
    CHECK_FALSE(ParseInt(L"1 "));
}
