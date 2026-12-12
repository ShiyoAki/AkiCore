#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "core/Event.hpp"
#include "core/Log.hpp"

namespace core {
namespace {

struct Listener {
    ListenerId id = 0;
    int priority = 0;
    bool receiveCancelled = false;
    std::shared_ptr<const detail::RawCallback> callback;
    std::shared_ptr<std::atomic_bool> active;
};

using ListenerList = std::vector<Listener>;

struct Bus {
    std::mutex mutex;
    // Copy-on-write: publish() takes a snapshot and never holds the lock while
    // running callbacks, so callbacks may subscribe / unsubscribe freely.
    std::map<std::string, std::shared_ptr<const ListenerList>, std::less<>> lists;
    std::unordered_map<ListenerId, std::pair<std::string, std::shared_ptr<std::atomic_bool>>> index;
    ListenerId nextId = 1;
};

Bus& bus() {
    static Bus instance;
    return instance;
}

}  // namespace

namespace detail {

ListenerId subscribeRaw(std::string_view eventName, RawCallback callback, SubscribeOptions options) {
    if (!callback || eventName.empty()) return 0;
    auto& b = bus();
    ListenerId id = 0;
    {
        std::lock_guard lock(b.mutex);
        id = b.nextId++;
        Listener listener{id, static_cast<int>(options.priority), options.receiveCancelled,
                          std::make_shared<const RawCallback>(std::move(callback)),
                          std::make_shared<std::atomic_bool>(true)};
        auto it = b.lists.find(eventName);
        auto next = it != b.lists.end() && it->second ? std::make_shared<ListenerList>(*it->second)
                                                     : std::make_shared<ListenerList>();
        // Stable: equal priorities keep subscription order.
        const auto pos = std::upper_bound(next->begin(), next->end(), listener.priority,
                                          [](int p, const Listener& l) { return p < l.priority; });
        b.index.emplace(id, std::make_pair(std::string(eventName), listener.active));
        next->insert(pos, std::move(listener));
        if (it != b.lists.end()) {
            it->second = std::move(next);
        } else {
            b.lists.emplace(std::string(eventName), std::move(next));
        }
    }
    // Outside the lock: may install a hook or scan memory.
    try {
        backend::onEventDemand(eventName);
    } catch (...) {
        coreLog().error("event source for '{}' threw during installation", eventName);
    }
    return id;
}

void publishRaw(std::string_view eventName, Event& event) {
    std::shared_ptr<const ListenerList> snapshot;
    {
        auto& b = bus();
        std::lock_guard lock(b.mutex);
        const auto it = b.lists.find(eventName);
        if (it == b.lists.end()) return;
        snapshot = it->second;
    }
    if (!snapshot) return;
    for (const Listener& listener : *snapshot) {
        if (!listener.active->load(std::memory_order_acquire)) continue;
        if (event.isCancelled() && !listener.receiveCancelled) continue;
        try {
            (*listener.callback)(event);
        } catch (const std::exception& e) {
            coreLog().error("listener #{} for '{}' threw: {}", listener.id, eventName, e.what());
        } catch (...) {
            coreLog().error("listener #{} for '{}' threw an unknown exception", listener.id, eventName);
        }
    }
}

void clearAllListeners() {
    auto& b = bus();
    std::lock_guard lock(b.mutex);
    for (auto& [id, entry] : b.index) entry.second->store(false, std::memory_order_release);
    b.index.clear();
    b.lists.clear();
}

}  // namespace detail

bool unsubscribe(ListenerId id) {
    if (id == 0) return false;
    auto& b = bus();
    std::lock_guard lock(b.mutex);
    const auto found = b.index.find(id);
    if (found == b.index.end()) return false;
    found->second.second->store(false, std::memory_order_release);
    const auto it = b.lists.find(found->second.first);
    if (it != b.lists.end() && it->second) {
        auto next = std::make_shared<ListenerList>(*it->second);
        std::erase_if(*next, [id](const Listener& l) { return l.id == id; });
        if (next->empty()) {
            b.lists.erase(it);
        } else {
            it->second = std::move(next);
        }
    }
    b.index.erase(found);
    return true;
}

std::size_t listenerCount(std::string_view eventName) {
    auto& b = bus();
    std::lock_guard lock(b.mutex);
    const auto it = b.lists.find(eventName);
    return it != b.lists.end() && it->second ? it->second->size() : 0;
}

}  // namespace core
