#pragma once

#include <mutex>
#include <utility>

namespace git_tools {

template <typename T>
class Guarded {
public:
    template <typename... Args>
    explicit Guarded(Args&&... args) : value_(std::forward<Args>(args)...) {}

    Guarded(const Guarded&)            = delete;
    Guarded& operator=(const Guarded&) = delete;

    template <typename F>
    decltype(auto) Locked(F&& f) {
        std::lock_guard lock(mu_);
        return std::forward<F>(f)(value_);
    }

    template <typename F>
    decltype(auto) Locked(F&& f) const {
        std::lock_guard lock(mu_);
        return std::forward<F>(f)(value_);
    }

private:
    mutable std::mutex mu_;
    T                  value_;
};

}
