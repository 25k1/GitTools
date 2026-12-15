#include "util/RowCache.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace git_tools;

TEST_CASE("RowCache makes each row once until it is evicted or cleared") {
    RowCache<std::string> cache(4);
    int                   made = 0;
    const auto            make = [&made](size_t row) {
        return [&made, row] {
            ++made;
            return std::to_string(row);
        };
    };

    CHECK(cache.Get(1, make(1)) == "1");
    CHECK(cache.Get(2, make(2)) == "2");
    CHECK(cache.Get(1, make(1)) == "1");
    CHECK(made == 2);

    CHECK(cache.Get(5, make(5)) == "5");
    CHECK(cache.Get(1, make(1)) == "1");
    CHECK(made == 4);

    cache.Clear();
    CHECK(cache.Get(2, make(2)) == "2");
    CHECK(made == 5);
}
