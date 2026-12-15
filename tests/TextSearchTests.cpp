#include "util/TextSearch.hpp"

#include <doctest/doctest.h>

using namespace git_tools;

namespace {

constexpr size_t npos = std::wstring_view::npos;

}

TEST_CASE("FoldCase lowers ASCII and non-ASCII letters") {
    CHECK(FoldCase(L'A') == L'a');
    CHECK(FoldCase(L'z') == L'z');
    CHECK(FoldCase(L'1') == L'1');
    CHECK(FoldCase(std::wstring_view(L"MiXeD")) == L"mixed");
}

TEST_CASE("FindText searches forward from a position") {
    const std::wstring_view hay = L"one Two two TWO";
    CHECK(FindText(hay, L"two", 0, true, true) == 8);
    CHECK(FindText(hay, L"two", 0, true, false) == 4);
    CHECK(FindText(hay, L"two", 5, true, false) == 8);
    CHECK(FindText(hay, L"two", 9, true, false) == 12);
    CHECK(FindText(hay, L"two", 13, true, false) == npos);
    CHECK(FindText(hay, L"", 0, true, false) == npos);
    CHECK(FindText(L"ab", L"abc", 0, true, false) == npos);
}

TEST_CASE("FindText searches backward for matches starting before a position") {
    const std::wstring_view hay = L"one Two two TWO";
    CHECK(FindText(hay, L"two", hay.size(), false, false) == 12);
    CHECK(FindText(hay, L"two", 12, false, false) == 8);
    CHECK(FindText(hay, L"two", 8, false, false) == 4);
    CHECK(FindText(hay, L"two", 4, false, false) == npos);
    CHECK(FindText(hay, L"two", 0, false, false) == npos);
    CHECK(FindText(hay, L"two", 12, false, true) == 8);
    CHECK(FindText(hay, L"two", 8, false, true) == npos);
}
