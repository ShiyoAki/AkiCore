#pragma once

// Contract between the portable Core (src/common) and a platform backend
// (src/platform/<name>). Everything version- or OS-specific lives behind these
// functions; the common layer implements the public API on top of them.
// A backend that cannot do something returns 0 / false / empty.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/Log.hpp"
#include "core/Network.hpp"
#include "core/Status.hpp"

namespace core::backend {

// ---- logging ---------------------------------------------------------------
void logWrite(std::string_view logger, LogLevel level, std::string_view message);

// ---- environment -----------------------------------------------------------
std::string_view platformKey() noexcept;
std::string detectGameVersion();
std::string defaultGameModule();   // "libminecraftpe.so" / "Minecraft.Windows.exe"
bool moduleLoaded(std::string_view module);

struct MemoryRange {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
};
// Readable+executable ranges of a loaded module (for pattern scanning).
std::vector<MemoryRange> executableRanges(std::string_view module);
// Load base of a module (for module-relative offsets in logs), 0 if not loaded.
std::uintptr_t moduleBase(std::string_view module);
// Required alignment of function starts (4 on AArch64, 1 on x64).
std::size_t codeAlignment() noexcept;

// ---- address resolution (beyond patterns) ----------------------------------
std::uintptr_t resolveSymbol(std::string_view module, std::string_view symbol);
std::uintptr_t resolveVtableSlot(std::string_view module, std::string_view typeInfoName, std::size_t slot);

// ---- code modification -----------------------------------------------------
bool installHook(std::uintptr_t target, void* detour, void** original, int priority);
bool removeHook(std::uintptr_t target, void* detour);
// Returns a backend patch handle (0 = failed); revertPatch restores the bytes.
std::uint64_t applyPatch(std::uintptr_t address, std::span<const std::uint8_t> bytes);
bool revertPatch(std::uint64_t handle);

// Reads memory without faulting; false if any byte is unreadable.
bool safeRead(std::uintptr_t address, void* out, std::size_t size);

// ---- game event sources ----------------------------------------------------
// Called once from Runtime::load(), before the business mod's load().
// Typically arranges to be notified when the game module gets loaded.
void initialize();

// Called (on any thread) whenever a listener subscribes to `eventName`. The
// backend installs whatever hook feeds that event, now or once the game
// module is loaded.
void onEventDemand(std::string_view eventName);

// Item registry tracking requested through core::items::trackItemRegistry().
bool startItemTracking();

// Called from Runtime::disable() before Core removes all hooks; the backend
// forgets which event sources it installed so a later enable() re-installs them.
void shutdownEventSources();

// ---- network ---------------------------------------------------------------
bool networkSupported() noexcept;
Status sendPacket(const net::OutgoingPacket& packet);
ListenerId addPacketListener(net::PacketId id, net::PacketCallback callback, EventPriority priority);
bool removePacketListener(ListenerId id);

}  // namespace core::backend
