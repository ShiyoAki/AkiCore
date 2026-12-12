#pragma once

// Network seam. Phase 1: both backends report StatusCode::NotSupported and
// onPacket() returns 0, but the shapes are final so mods written against
// them do not change when a backend implements them.

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "core/Event.hpp"
#include "core/Events.hpp"
#include "core/Status.hpp"

namespace core::net {

using PacketId = std::uint32_t;   // MinecraftPacketIds value

enum class Direction {
    Clientbound,  // server -> client
    Serverbound,  // client -> server
};

struct PacketTarget {
    enum class Kind {
        Server,     // client sending to its server
        Player,     // server sending to one player
        Broadcast,  // server sending to everybody
    };
    Kind kind = Kind::Server;
    NativeHandle player = nullptr;  // Kind::Player only
};

struct OutgoingPacket {
    PacketId id = 0;
    std::vector<std::uint8_t> payload;  // serialized packet body (no header)
    PacketTarget target;
};

struct PacketEvent final : CancellableEvent {
    static constexpr std::string_view kEventName = "core:packet";

    PacketId id = 0;
    Direction direction = Direction::Clientbound;
    std::span<const std::uint8_t> payload;  // valid during the callback only
    NativeHandle nativePacket = nullptr;
};

using PacketCallback = std::function<void(PacketEvent&)>;

// True when this backend can send/observe packets.
bool supported() noexcept;

Status sendPacket(const OutgoingPacket& packet);

// Observes packets with the given id. Returns 0 when unsupported.
ListenerId onPacket(PacketId id, PacketCallback callback, EventPriority priority = EventPriority::Normal);

bool removePacketListener(ListenerId id);

}  // namespace core::net
