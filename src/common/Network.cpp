#include "common/Backend.hpp"
#include "core/Network.hpp"

namespace core::net {

bool supported() noexcept { return backend::networkSupported(); }

Status sendPacket(const OutgoingPacket& packet) {
    if (!backend::networkSupported()) {
        return {StatusCode::NotSupported, "packet I/O is not implemented by this backend"};
    }
    return backend::sendPacket(packet);
}

ListenerId onPacket(PacketId id, PacketCallback callback, EventPriority priority) {
    if (!callback || !backend::networkSupported()) return 0;
    return backend::addPacketListener(id, std::move(callback), priority);
}

bool removePacketListener(ListenerId id) {
    return id != 0 && backend::removePacketListener(id);
}

}  // namespace core::net
