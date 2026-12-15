#include "util/Encoding.hpp"

#include <doctest/doctest.h>

using namespace git_tools;

TEST_CASE("UTF-8 and wide text round trip") {
    CHECK(Utf8ToWide("plain") == L"plain");
    CHECK(Utf8ToWide("caf\xC3\xA9") == L"caf\u00E9");
    CHECK(WideToUtf8(L"caf\u00E9") == "caf\xC3\xA9");
    CHECK(WideToUtf8(Utf8ToWide("\xF0\x9F\x98\x80")) == "\xF0\x9F\x98\x80");
    CHECK(Utf8ToWide("").empty());
    CHECK(WideToUtf8(L"").empty());
}

TEST_CASE("Invalid UTF-8 becomes U+FFFD without losing following text") {
    CHECK(Utf8ToWide("x\xE2"
                     "a") == L"x\uFFFDa");
    CHECK(Utf8ToWide("x\xE2\x82"
                     "a") == L"x\uFFFDa");
    CHECK(Utf8ToWide("end\xF0\x9F") == L"end\uFFFD");
    CHECK(Utf8ToWide("\xFF"
                     "b") == L"\uFFFDb");
}

TEST_CASE("ToLower folds ASCII") {
    CHECK(ToLower(L"MiXeD Case 123") == L"mixed case 123");
}
