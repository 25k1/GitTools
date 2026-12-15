#include "util/Placement.hpp"

#include <doctest/doctest.h>

using namespace git_tools;

TEST_CASE("window placement round-trips through its config text") {
    const Placement p{-1920, 40, 1100, 750, true};
    CHECK(FormatPlacement(p) == L"-1920,40,1100,750,1");
    CHECK(ParsePlacement(FormatPlacement(p)) == p);
    CHECK(ParsePlacement(L"10,20,300,200,0") == Placement{10, 20, 300, 200, false});
}

TEST_CASE("malformed window placements are rejected") {
    CHECK_FALSE(ParsePlacement(L""));
    CHECK_FALSE(ParsePlacement(L"10,20,300,200"));
    CHECK_FALSE(ParsePlacement(L"10,20,300,200,0,5"));
    CHECK_FALSE(ParsePlacement(L"10,20,0,200,0"));
    CHECK_FALSE(ParsePlacement(L"10,20,300,-1,0"));
    CHECK_FALSE(ParsePlacement(L"10,20,300,200,2"));
    CHECK_FALSE(ParsePlacement(L"a,20,300,200,0"));
}
