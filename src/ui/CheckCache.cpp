#include "ui/CheckCache.hpp"

#include <algorithm>
#include <utility>

namespace git_tools {

namespace {

constexpr size_t kBatch      = 6;
constexpr size_t kMaxWanted  = 60;
constexpr auto   kRecheckAge = std::chrono::seconds(60);

bool StopsFetching(const GitError& error) {
    const std::wstring& m = error.message;
    return m.find(L"HTTP 401") != m.npos || m.find(L"rate limit") != m.npos ||
           m.starts_with(L"Request to ");
}

}

CheckCache::CheckCache(wxEvtHandler* owner, std::wstring cwd,
                       std::function<void()> changed)
    : cwd_(std::move(cwd)), changed_(std::move(changed)), task_(owner) {}

void CheckCache::UseClient(ForgeClient client) {
    client_  = std::move(client);
    stopped_ = !client_->HasCredential();
}

std::wstring CheckCache::Text(const std::wstring& ref, const std::wstring& remote) {
    if (stopped_ || ref.empty()) return {};
    if (client_ && !remote.empty() && remote != client_->Target().remote) return {};
    const std::wstring key   = remote.empty() ? ref : remote + L'\x1f' + ref;
    Entry&             entry = entries_[key];
    const std::wstring shown = entry.ready && entry.state != CheckState::None
                                   ? CheckStateText(entry.state)
                                   : L"";
    const bool         fresh = entry.ready &&
                       (CheckFinished(entry.state) ||
                        std::chrono::steady_clock::now() - entry.at < kRecheckAge);
    if (entry.loading || fresh) return shown;
    entry.loading = true;
    wanted_.push_back({ref, remote, key});
    if (wanted_.size() > kMaxWanted) {
        for (auto dropped = wanted_.begin();
             dropped != wanted_.end() - static_cast<std::ptrdiff_t>(kMaxWanted);
             ++dropped) {
            entries_.erase(dropped->key);
        }
        wanted_.erase(wanted_.begin(),
                      wanted_.end() - static_cast<std::ptrdiff_t>(kMaxWanted));
    }
    Start();
    return shown;
}

void CheckCache::Clear() {
    task_.Cancel();
    entries_.clear();
    wanted_.clear();
    if (client_) stopped_ = !client_->HasCredential();
}

void CheckCache::Start() {
    if (task_.Running() || wanted_.empty() || stopped_) return;
    const size_t        take = std::min(kBatch, wanted_.size());
    std::vector<Wanted> batch(wanted_.end() - static_cast<std::ptrdiff_t>(take),
                              wanted_.end());
    wanted_.resize(wanted_.size() - take);
    std::ranges::reverse(batch);
    task_.Run(
        [client = client_, cwd = cwd_,
         batch = std::move(batch)](ProcessCanceller& cancel) {
        Fetched out;
        if (!client) {
            GitResult<ForgeClient> connected = ForgeClient::Connect(cwd, &cancel);
            if (!connected) {
                out.stop = true;
                return out;
            }
            out.client = std::move(*connected);
        }
        const ForgeClient& use = client ? *client : *out.client;
        if (!use.HasCredential()) {
            out.stop = true;
            return out;
        }
        for (const Wanted& wanted : batch) {
            if (cancel.Cancelled()) break;
            if (!wanted.remote.empty() && wanted.remote != use.Target().remote) {
                out.states.emplace_back(wanted.key, CheckState::None);
                continue;
            }
            GitResult<std::vector<Check>> checks = LoadChecks(use, wanted.ref, &cancel);
            if (!checks && StopsFetching(checks.error())) {
                out.stop = true;
                break;
            }
            out.states.emplace_back(wanted.ref,
                                    checks ? Summarize(*checks).state : CheckState::None);
        }
        return out;
    },
        [this](Fetched fetched) { OnFetched(std::move(fetched)); });
}

void CheckCache::OnFetched(Fetched fetched) {
    if (fetched.client) client_ = std::move(fetched.client);
    const auto now     = std::chrono::steady_clock::now();
    bool       changed = false;
    for (auto& [key, state] : fetched.states) {
        Entry& entry = entries_[key];
        changed      = changed || !entry.ready || entry.state != state;
        entry        = {state, true, false, now};
    }
    if (fetched.stop) {
        stopped_ = true;
        wanted_.clear();
    }
    if (changed && changed_) changed_();
    Start();
}

}
