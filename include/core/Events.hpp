#pragma once

// Game events published by Core. Each one is backed by a semantic hook target
// in the signature table; Core installs that hook only once somebody
// subscribes. If the target cannot be resolved on the running game version,
// subscribing still succeeds but the event never fires, and Core logs why.

#include <cstdint>
#include <string>
#include <string_view>

#include "core/Event.hpp"

namespace core {

// Opaque pointer to a native game object. Valid only during the callback.
using NativeHandle = void*;

// Which copy of the game logic produced an event. In a local world both the
// client (LocalPlayer) and the integrated server (ServerPlayer) run the same
// game code, so one action can publish one event per side.
enum class LogicSide : std::uint8_t { Unknown, Client, Server };

// A player used an item (right click / long press in air).
// Target: "OnItemUse" (GameMode::useItem on Android).
// Cancelling skips the native call, so the game does not use the item.
// In a local world one tap fires twice: first Client, then Server.
struct ItemUseEvent final : CancellableEvent {
    static constexpr std::string_view kEventName = "core:item_use";

    std::string itemId;            // "namespace:name", empty if Core could not identify it
    std::int32_t itemNumericId = 0;
    std::string playerName;        // empty if unavailable on this version
    LogicSide side = LogicSide::Unknown;  // from the player's RTTI class name
    NativeHandle player = nullptr;
    NativeHandle itemStack = nullptr;
};

// The game constructed an item definition (vanilla or data-driven).
// Target: "OnItemRegister" (Item::Item on Android). Fires for every item,
// usually while a world and its behavior packs load.
struct ItemRegisteredEvent final : Event {
    static constexpr std::string_view kEventName = "core:item_registered";

    std::string itemId;
    std::int32_t numericId = 0;
};

}  // namespace core
