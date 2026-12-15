#pragma once

#include "git/Process.hpp"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace git_tools {

class Worker {
public:
    Worker() = default;
    ~Worker() { Stop(); }

    Worker(const Worker&)            = delete;
    Worker& operator=(const Worker&) = delete;

    template <typename F>
    void Start(F&& body) {
        thread_ = std::thread(std::forward<F>(body));
    }

    void Stop() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        canceller.Cancel();
        wake.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    std::mutex              mutex;
    std::condition_variable wake;
    ProcessCanceller        canceller;
    bool                    stopping = false;

private:
    std::thread thread_;
};

}
