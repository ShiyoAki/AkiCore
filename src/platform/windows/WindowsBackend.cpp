// Windows backend, phase 1: interface stubs.
//
// Every function compiles against the same contract as the Android backend and
// reports "not available": 0 / false / empty / StatusCode::NotSupported. The
// common layer (event bus, config, signature table, logging) works unchanged,
// so mods can already be built and unit-tested against this backend.
//
// Implementation plan (phase 2), kept here so the mapping is explicit:
//   logWrite            -> ll::mod::NativeMod::current()->getLogger()
//   installHook/remove  -> ll::memory::hook / ll::memory::unhook
//   resolveSymbol       -> ll::memory::resolveSymbol (PDB-derived symbols)
//   executableRanges    -> PE section table of Minecraft.Windows.exe / bedrock_server.exe
//   applyPatch          -> VirtualProtect + memcpy + FlushInstructionCache
//   onEventDemand       -> ll::event listeners (PlayerUseItemEvent, ...)

#include <cstdio>
#include <mutex>

#include "common/Backend.hpp"

namespace core::backend {

void logWrite(std::string_view logger, LogLevel level, std::string_view message) {
    static std::mutex mutex;
    static constexpr const char* kLevels[] = {"DEBUG", "INFO", "WARN", "ERROR"};
    std::lock_guard lock(mutex);
    std::fprintf(stderr, "[%s] %.*s: %.*s\n", kLevels[static_cast<int>(level)], static_cast<int>(logger.size()),
                 logger.data(), static_cast<int>(message.size()), message.data());
}

std::string_view platformKey() noexcept { return "windows-x64"; }
std::string detectGameVersion() { return {}; }
std::string defaultGameModule() { return "Minecraft.Windows.exe"; }
bool moduleLoaded(std::string_view) { return false; }
std::vector<MemoryRange> executableRanges(std::string_view) { return {}; }
std::uintptr_t moduleBase(std::string_view) { return 0; }
std::size_t codeAlignment() noexcept { return 1; }

std::uintptr_t resolveSymbol(std::string_view, std::string_view) { return 0; }
std::uintptr_t resolveVtableSlot(std::string_view, std::string_view, std::size_t) { return 0; }

bool installHook(std::uintptr_t, void*, void**, int) { return false; }
bool removeHook(std::uintptr_t, void*) { return false; }
std::uint64_t applyPatch(std::uintptr_t, std::span<const std::uint8_t>) { return 0; }
bool revertPatch(std::uint64_t) { return false; }
bool safeRead(std::uintptr_t, void*, std::size_t) { return false; }

void initialize() {}
void onEventDemand(std::string_view) {}
bool startItemTracking() { return false; }
void shutdownEventSources() {}

bool networkSupported() noexcept { return false; }
Status sendPacket(const net::OutgoingPacket&) {
    return {StatusCode::NotSupported, "the Windows backend is a stub in phase 1"};
}
ListenerId addPacketListener(net::PacketId, net::PacketCallback, EventPriority) { return 0; }
bool removePacketListener(ListenerId) { return false; }

}  // namespace core::backend
