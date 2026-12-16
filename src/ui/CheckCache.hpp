#pragma once

#include "forge/Checks.hpp"

#include "ui/BackgroundTask.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace git_tools {

class CheckCache {
public:
    CheckCache(wxEvtHandler* owner, std::wstring cwd, std::function<void()> changed);

    void UseClient(ForgeClient client);

    [[nodiscard]] std::wstring Text(const std::wstring& ref,
                                    const std::wstring& remote = {});

    void Clear();

private:
    struct Entry {
        CheckState                            state   = CheckState::None;
        bool                                  ready   = false;
        bool                                  loading = false;
        std::chrono::steady_clock::time_point at;
    };

    struct Wanted {
        std::wstring ref;
        std::wstring remote;
        std::wstring key;
    };

    struct Fetched {
        std::optional<ForgeClient>                       client;
        std::vector<std::pair<std::wstring, CheckState>> states;
        bool                                             stop = false;
    };

    void Start();
    void OnFetched(Fetched fetched);

    std::wstring                  cwd_;
    std::function<void()>         changed_;
    std::optional<ForgeClient>    client_;
    bool                          stopped_ = false;
    std::map<std::wstring, Entry> entries_;
    std::vector<Wanted>           wanted_;
    BackgroundTask                task_;
};

}
