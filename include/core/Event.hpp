#pragma once

// Typed, priority-ordered event bus with cancellable events.
//
//   struct MyEvent final : core::CancellableEvent {
//       static constexpr std::string_view kEventName = "mymod:my_event";
//       int value = 0;
//   };
//
//   auto id = core::subscribe<MyEvent>([](MyEvent& e) { if (e.value < 0) e.cancel(); });
//   MyEvent e{};  bool notCancelled = core::publish(e);
//   core::unsubscribe(id);
//
// Ordering: lower priority value runs first (Highest = 0 ... Lowest = 400), the
// same convention as pl::memory::HookPriority and ll::event::EventPriority.
// Listeners with equal priority run in subscription order.
// Events are identified by their stable kEventName, not by RTTI, so the same
// name can later be routed across mods without changing listener code.

#include <concepts>
#include <cstdint>
#include <functional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace core {

enum class EventPriority : int {
    Highest = 0,
    High = 100,
    Normal = 200,
    Low = 300,
    Lowest = 400,
};

using ListenerId = std::uint64_t;  // 0 = invalid / not subscribed

class Event {
public:
    virtual ~Event() = default;
    [[nodiscard]] virtual bool isCancellable() const noexcept { return false; }
    [[nodiscard]] virtual bool isCancelled() const noexcept { return false; }
};

class CancellableEvent : public Event {
public:
    [[nodiscard]] bool isCancellable() const noexcept final { return true; }
    [[nodiscard]] bool isCancelled() const noexcept final { return mCancelled; }
    void cancel() noexcept { mCancelled = true; }
    void setCancelled(bool cancelled) noexcept { mCancelled = cancelled; }

private:
    bool mCancelled = false;
};

template <class T>
concept EventType = std::derived_from<T, Event> && requires {
    { T::kEventName } -> std::convertible_to<std::string_view>;
};

struct SubscribeOptions {
    EventPriority priority = EventPriority::Normal;
    // When false (default) the listener is skipped once an earlier listener
    // has cancelled the event.
    bool receiveCancelled = false;
};

namespace detail {
using RawCallback = std::function<void(Event&)>;
ListenerId subscribeRaw(std::string_view eventName, RawCallback callback, SubscribeOptions options);
void publishRaw(std::string_view eventName, Event& event);
}  // namespace detail

template <EventType T>
ListenerId subscribe(std::function<void(T&)> callback, SubscribeOptions options = {}) {
    if (!callback) return 0;
    return detail::subscribeRaw(
        T::kEventName,
        [cb = std::move(callback)](Event& event) { cb(static_cast<T&>(event)); },
        options);
}

template <EventType T>
ListenerId subscribe(std::function<void(T&)> callback, EventPriority priority) {
    return subscribe<T>(std::move(callback), SubscribeOptions{priority, false});
}

// Removes a listener. Safe to call from inside a callback. Returns false for
// unknown ids.
bool unsubscribe(ListenerId id);

// Dispatches to all listeners in priority order. Returns true when the event
// was not cancelled (always true for non-cancellable events).
template <EventType T>
bool publish(T& event) {
    detail::publishRaw(T::kEventName, event);
    return !event.isCancelled();
}

std::size_t listenerCount(std::string_view eventName);

template <EventType T>
bool hasListeners() {
    return listenerCount(T::kEventName) != 0;
}

// RAII subscription: unsubscribes on destruction.
class ListenerHandle {
public:
    ListenerHandle() = default;
    explicit ListenerHandle(ListenerId id) noexcept : mId(id) {}
    ListenerHandle(const ListenerHandle&) = delete;
    ListenerHandle& operator=(const ListenerHandle&) = delete;
    ListenerHandle(ListenerHandle&& other) noexcept : mId(std::exchange(other.mId, 0)) {}
    ListenerHandle& operator=(ListenerHandle&& other) noexcept {
        if (this != &other) {
            reset();
            mId = std::exchange(other.mId, 0);
        }
        return *this;
    }
    ~ListenerHandle() { reset(); }

    void reset() {
        if (mId != 0) unsubscribe(std::exchange(mId, 0));
    }
    [[nodiscard]] ListenerId id() const noexcept { return mId; }
    explicit operator bool() const noexcept { return mId != 0; }

private:
    ListenerId mId = 0;
};

}  // namespace core
