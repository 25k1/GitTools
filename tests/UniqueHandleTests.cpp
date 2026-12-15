#include "util/UniqueHandle.hpp"

#include <doctest/doctest.h>

#include <vector>

using namespace git_tools;

namespace {

std::vector<int> closed;

struct FakeTraits {
    using Handle = int;
    static Handle Invalid() noexcept { return -1; }
    static void   Close(Handle handle) noexcept { closed.push_back(handle); }
};

using FakeHandle = UniqueHandle<FakeTraits>;

}

TEST_CASE("UniqueHandle closes what it owns exactly once") {
    closed.clear();
    {
        FakeHandle empty;
        CHECK_FALSE(empty);
        FakeHandle a(3);
        CHECK(a);
        CHECK(a.Get() == 3);
        FakeHandle b(std::move(a));
        CHECK_FALSE(a);
        CHECK(b.Get() == 3);
        b = FakeHandle(4);
        CHECK(closed == std::vector<int>{3});
        b.Reset();
        CHECK(closed == std::vector<int>{3, 4});
        *b.Put() = 5;
        CHECK(b.Release() == 5);
        CHECK_FALSE(b);
        FakeHandle c(6);
    }
    CHECK(closed == std::vector<int>{3, 4, 6});
}
