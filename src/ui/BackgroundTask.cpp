#include "ui/BackgroundTask.hpp"

namespace git_tools {

void BackgroundTask::Post(Job job) {
    const unsigned generation = ++generation_;
    {
        std::lock_guard lock(worker_.mutex);
        pending_ = Pending{generation, std::move(job)};
        worker_.canceller.Cancel();
    }
    if (!std::exchange(started_, true)) worker_.Start([this] { Loop(); });
    worker_.wake.notify_one();
}

void BackgroundTask::Cancel() {
    settled_ = ++generation_;
    std::lock_guard lock(worker_.mutex);
    pending_.reset();
    worker_.canceller.Cancel();
}

void BackgroundTask::Loop() {
    for (;;) {
        Pending next;
        {
            std::unique_lock lock(worker_.mutex);
            worker_.wake.wait(
                lock, [this] { return worker_.stopping || pending_.has_value(); });
            if (worker_.stopping) return;
            next = std::move(*pending_);
            pending_.reset();
            worker_.canceller.Reset();
        }
        std::function<void()> finish = next.job(worker_.canceller);
        std::lock_guard       lock(worker_.mutex);
        if (worker_.stopping) return;
        owner_->CallAfter([this, generation = next.generation,
                           finish = std::move(finish)] { Settle(generation, finish); });
    }
}

void BackgroundTask::Settle(unsigned generation, const std::function<void()>& finish) {
    if (generation != generation_) return;
    settled_ = generation;
    finish();
}

}
