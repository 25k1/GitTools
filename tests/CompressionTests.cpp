#include "git/Compression.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;

TEST_CASE("TextCodec round-trips text it can shrink") {
    TextCodec   codec;
    std::string text;
    for (int i = 0; i < 2000; ++i)
        text += "commit subject line " + std::to_string(i % 37) + "\n";
    const auto packed = codec.Pack(text);
    REQUIRE(packed);
    CHECK(packed->size() < text.size());
    CHECK(codec.Unpack(*packed, text.size()) == text);
    CHECK(codec.Pack(text) == packed);
}

TEST_CASE("TextCodec refuses empty input and wrong sizes") {
    TextCodec codec;
    CHECK_FALSE(codec.Pack(""));
    const std::string text(4096, 'a');
    const auto        packed = codec.Pack(text);
    REQUIRE(packed);
    CHECK_FALSE(codec.Unpack(*packed, text.size() - 1));
    CHECK_FALSE(codec.Unpack(*packed, text.size() + 1));
    CHECK_FALSE(codec.Unpack("not compressed data", 100));
}
