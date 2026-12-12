#pragma once

// Hooks, signature resolution and byte patches.
//
// Business mods name *semantic targets* ("OnItemUse", "OnBlockInteract"); Core
// maps them to an address for the running game version using its signature
// table (data/signatures/<platform>.json, embedded at build time, optionally
// overridden by <configDir>/signatures.json). Nothing here throws or crashes
// when a target is missing: the call returns 0 / false and Core logs every
// strategy it tried.
//
//   using UseItemFn = std::uint64_t (*)(void*, void*, std::uint32_t);
//   static UseItemFn original = nullptr;
//   auto id = core::hook::hook("OnItemUse", &myDetour, &original);
//   if (id == 0) { /* not available on this version, already logged */ }
//
// The detour's signature must match the native function documented for the
// target in the signature table ("native" field).
//
// Targets defined in data/signatures/android-arm64.json (phase 1):
//   OnItemUse          GameMode::useItem          uint64 (void* gameMode, void* itemStack, uint32 mode)
//   OnBlockInteract    GameMode::useItemOn        (resolved only; no event yet)
//   OnItemRegister     Item::Item                 void* (void* self, const std::string& name, int16 id)
//   Actor::getNameTag  name getter                x8 -> 0x38-byte result (std::string first), called by Core

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace core::hook {

enum class Priority : int {
    Highest = 0,
    High = 100,
    Normal = 200,
    Low = 300,
    Lowest = 400,
};

using HookId = std::uint64_t;   // 0 = not installed
using PatchId = std::uint64_t;  // 0 = not applied

// Installs a detour on a semantic target. *original receives the trampoline
// to call the next detour / the original function.
HookId hook(std::string_view target, void* detour, void** original, Priority priority = Priority::Normal);

template <class Fn>
    requires std::is_pointer_v<Fn> && std::is_function_v<std::remove_pointer_t<Fn>>
HookId hook(std::string_view target, Fn detour, Fn* original, Priority priority = Priority::Normal) {
    return hook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original), priority);
}

// Installs a detour on a raw address (for addresses obtained from
// resolveSignature). `tag` is only used in logs.
HookId hookAddress(std::uintptr_t address, void* detour, void** original,
                   Priority priority = Priority::Normal, std::string_view tag = {});

bool unhook(HookId id);

// Scans the game module (or `module`) for an IDA-style pattern
// ("48 8B ? ? 89"). Returns 0 when not found or when the pattern matches more
// than once (ambiguous patterns are treated as missing).
std::uintptr_t resolveSignature(std::string_view pattern, std::string_view module = {});

// Address of a semantic target, or 0.
std::uintptr_t resolveTarget(std::string_view target);

struct Attempt {
    std::string rule;       // signature-table rule that supplied the strategy
    std::string strategy;   // "pattern", "vtable", "symbol"
    std::string detail;     // the pattern / "8GameMode[12]" / symbol name
    std::uintptr_t address = 0;
    std::string result;     // "ok", "not found", "ambiguous (3 matches)", ...
};

struct Resolution {
    std::string target;
    std::string native;     // documented native function, e.g. "GameMode::useItem"
    std::uintptr_t address = 0;
    std::vector<Attempt> attempts;
    std::string error;      // empty when address != 0
};

// Resolves (cached) and reports every strategy tried.
Resolution describeTarget(std::string_view target);

// All target names known to the active signature table.
std::vector<std::string> knownTargets();

// Version-specific field offsets from the same table, e.g. "GameMode::mPlayer".
std::optional<std::ptrdiff_t> fieldOffset(std::string_view name);

// Writes bytes and remembers the original ones. Returns 0 on failure.
PatchId patchBytes(std::uintptr_t address, std::span<const std::uint8_t> bytes);
bool revertPatch(PatchId id);

// True once the game module is mapped and signatures can be resolved.
bool gameReady();

}  // namespace core::hook
