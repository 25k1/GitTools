#pragma once

#include "git/Worker.hpp"

#include <wx/event.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace git_tools {

class BackgroundTask {
public:
    explicit BackgroundTask(wxEvtHandler* owner) : owner_(owner) {}
    ~BackgroundTask() { worker_.Stop(); }

    BackgroundTask(const BackgroundTask&)            = delete;
    BackgroundTask& operator=(const BackgroundTask&) = delete;

    template <typename Work, typename Done>
    void Run(Work work, Done done) {
        using Result = decltype(work(std::declval<ProcessCanceller&>()));
        Post([work = std::move(work),
              done = std::move(done)](ProcessCanceller& cancel) mutable {
            auto result = std::make_shared<Result>(work(cancel));
            return std::function<void()>(
                [done = std::move(done), result]() mutable { done(std::move(*result)); });
        });
    }

    void Cancel();
    void Stop() {
        Cancel();
        worker_.Stop();
    }
    bool Running() const { return generation_ != settled_; }

private:
    using Job = std::function<std::function<void()>(ProcessCanceller&)>;

    struct Pending {
        unsigned generation = 0;
        Job      job;
    };

    void Post(Job job);
    void Loop();
    void Settle(unsigned generation, const std::function<void()>& finish);

    wxEvtHandler*          owner_;
    unsigned               generation_ = 0;
    unsigned               settled_    = 0;
    bool                   started_    = false;
    std::optional<Pending> pending_;
    Worker                 worker_;
};

}
