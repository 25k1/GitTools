#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace git_tools {

template <typename T>
class RowCache {
public:
    explicit RowCache(size_t slots) : slots_(slots) {}

    template <typename Make>
    const T& Get(size_t row, Make&& make) {
        Slot& slot = slots_[row % slots_.size()];
        if (!slot.value || slot.row != row) {
            slot.row = row;
            slot.value.emplace(std::forward<Make>(make)());
        }
        return *slot.value;
    }

    void Clear() {
        for (Slot& slot : slots_) slot.value.reset();
    }

private:
    struct Slot {
        size_t           row = 0;
        std::optional<T> value;
    };

    std::vector<Slot> slots_;
};

}
