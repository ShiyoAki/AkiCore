// Android backend: game event sources.
//
//   ItemUseEvent         <- "OnItemUse"      GameMode::useItem(ItemStack&)       (x0 gm, x1 stack, w2 mode) -> bool
//   ItemRegisteredEvent  <- "OnItemRegister" Item::Item(const std::string&, short)
//   player name          <- "Actor::getNameTag" (called, not hooked)
//
// Hooks are installed lazily (first subscriber) and only once libminecraftpe.so
// is mapped: mods may be loaded before the game library. Load detection uses
// hooks on dlopen/android_dlopen_ext plus a polling thread as a safety net.

#include <android/dlext.h>
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <exception>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "core/Event.hpp"
#include "core/Events.hpp"
#include "core/Hook.hpp"
#include "core/Log.hpp"
#include "core/Platform.hpp"
#include "platform/android/AndroidInternal.hpp"

namespace core::android {
namespace {

constexpr const char* kGameModule = "libminecraftpe.so";

// ---- game-allocated results ------------------------------------------------------
// libminecraftpe.so exports its own operator new/delete (custom allocator), so
// a std::string produced by the game must be released with the game's
// operator delete.
//
// Game functions that return a class receive the result pointer in x8 and may
// write the whole object, whatever Core intends to read from it. ResultBuffer
// is deliberately larger than any such result (on 1.26.66.1 the name getter
// returns 0x38 bytes, not a 24-byte std::string) so a layout change cannot
// overrun Core's stack; the layout Core reads comes from the signature table.
struct ResultBuffer {
    ResultBuffer() noexcept {}
    ~ResultBuffer() {}
    ResultBuffer(const ResultBuffer&) = delete;
    ResultBuffer& operator=(const ResultBuffer&) = delete;
    alignas(16) std::uint8_t bytes[256]{};
};
static_assert(sizeof(ResultBuffer) == 256);

using GameDeleteFn = void (*)(void*);

GameDeleteFn gameDelete() {
    static const GameDeleteFn fn = [] {
        void* handle = dlopen(modulePath(kGameModule).c_str(), RTLD_NOW | RTLD_NOLOAD);
        void* p = handle ? dlsym(handle, "_ZdlPv") : nullptr;
        if (handle) dlclose(handle);
        if (!p) coreLog().warn("game operator delete not found; long strings from the game will leak");
        return reinterpret_cast<GameDeleteFn>(p);
    }();
    return fn;
}

// Reads a libc++ std::string the game constructed at `at` and releases its heap
// storage with the game's operator delete.
std::string takeGameString(std::uint8_t* at) {
    if ((at[0] & 1) == 0) {
        const std::size_t size = at[0] >> 1;
        return std::string(reinterpret_cast<const char*>(at + 1), size < 23 ? size : 22);
    }
    std::uint64_t size = 0;
    char* data = nullptr;
    std::memcpy(&size, at + 8, sizeof(size));
    std::memcpy(&data, at + 16, sizeof(data));
    std::string out = data ? std::string(data, size < 4096 ? size : 4096) : std::string{};
    if (data) {
        if (auto del = gameDelete()) del(data);
    }
    return out;
}

// ---- state ---------------------------------------------------------------------

struct ItemInfo {
    std::string id;
    std::int32_t numericId = 0;
};

std::atomic_bool gGameLoaded{false};
std::atomic_bool gStopWatcher{false};
std::mutex gMutex;  // guards the want/installed/failed flags below
bool gWantItemUse = false;
bool gWantItemRegister = false;
hook::HookId gItemUseHook = 0;
hook::HookId gItemRegisterHook = 0;
bool gItemUseFailed = false;
bool gItemRegisterFailed = false;
hook::HookId gDlopenHook = 0;
hook::HookId gDlopenExtHook = 0;

std::shared_mutex gItemsMutex;
std::unordered_map<std::uintptr_t, ItemInfo> gItemsByPointer;
std::atomic<int> gItemsLogged{0};

// Offsets come from the signature table ("fields"); these are the values
// verified on 1.26.66.1 and only used when the table does not define them.
struct Offsets {
    std::ptrdiff_t gameModePlayer = 0x8;  // GameMode::mPlayer (Player&)
    std::ptrdiff_t itemStackItem = 0x8;   // ItemStackBase::mItem (WeakPtr<Item> -> SharedCounter*, Item* at +0)
    std::ptrdiff_t itemId = 0x8a;         // Item::mId (short)
    // Result of the "Actor::getNameTag" target: std::string at +0, then
    // std::optional<std::string> (string at mAlt, engaged flag at mAltEngaged).
    std::ptrdiff_t nameResultSize = 0x38;
    std::ptrdiff_t nameResultAlt = 0x18;        // < 0: no optional member
    std::ptrdiff_t nameResultAltEngaged = 0x30;
};
Offsets gOffsets;

void loadOffsets() {
    if (auto v = hook::fieldOffset("GameMode::mPlayer")) gOffsets.gameModePlayer = *v;
    if (auto v = hook::fieldOffset("ItemStackBase::mItem")) gOffsets.itemStackItem = *v;
    if (auto v = hook::fieldOffset("Item::mId")) gOffsets.itemId = *v;
    if (auto v = hook::fieldOffset("NameTagResult::size")) gOffsets.nameResultSize = *v;
    if (auto v = hook::fieldOffset("NameTagResult::mAlt")) gOffsets.nameResultAlt = *v;
    if (auto v = hook::fieldOffset("NameTagResult::mAltEngaged")) gOffsets.nameResultAltEngaged = *v;
}

// ---- native function types -------------------------------------------------------

using UseItemFn = std::uint64_t (*)(void* gameMode, void* itemStack, std::uint32_t mode);
using ItemCtorFn = void* (*)(void* self, const std::string& name, std::int16_t id);
using GetNameTagFn = ResultBuffer (*)(void* actor);
using DlopenFn = void* (*)(const char*, int);
using DlopenExtFn = void* (*)(const char*, int, const android_dlextinfo*);

UseItemFn gUseItemOriginal = nullptr;
ItemCtorFn gItemCtorOriginal = nullptr;
DlopenFn gDlopenOriginal = nullptr;
DlopenExtFn gDlopenExtOriginal = nullptr;
std::atomic<GetNameTagFn> gGetNameTag{nullptr};
std::atomic_bool gGetNameTagResolved{false};

thread_local bool tInLoaderHook = false;

// ---- helpers -----------------------------------------------------------------------

// A pointer is treated as a game object when its vtable lives in the game module.
bool isGameObject(std::uintptr_t object) {
    if (object == 0) return false;
    const auto vptr = readPointer(object);
    return vptr && *vptr && moduleContains(kGameModule, *vptr);
}

std::string playerName(void* player) {
    if (!gGetNameTagResolved.load(std::memory_order_acquire)) {
        const auto address = hook::resolveTarget("Actor::getNameTag");
        const auto& o = gOffsets;
        const auto bufferSize = static_cast<std::ptrdiff_t>(sizeof(ResultBuffer));
        const bool layoutOk = o.nameResultSize >= 24 && o.nameResultSize <= bufferSize &&
                              (o.nameResultAlt < 0 || (o.nameResultAlt + 24 <= o.nameResultSize &&
                                                       o.nameResultAltEngaged >= 0 &&
                                                       o.nameResultAltEngaged < o.nameResultSize));
        if (address && !layoutOk) {
            coreLog().warn("Actor::getNameTag result layout (size {}, alt {}, engaged {}) does not fit Core's {}-byte "
                           "buffer; player names are disabled",
                           o.nameResultSize, o.nameResultAlt, o.nameResultAltEngaged, bufferSize);
        }
        gGetNameTag.store(layoutOk ? reinterpret_cast<GetNameTagFn>(address) : nullptr);
        gGetNameTagResolved.store(true, std::memory_order_release);
    }
    const auto fn = gGetNameTag.load();
    if (!fn || !isGameObject(reinterpret_cast<std::uintptr_t>(player))) return {};
    ResultBuffer result = fn(player);
    std::string name = takeGameString(result.bytes);
    if (gOffsets.nameResultAlt >= 0 && result.bytes[gOffsets.nameResultAltEngaged] != 0) {
        takeGameString(result.bytes + gOffsets.nameResultAlt);  // only released
    }
    return name;
}

// Class name from the Itanium RTTI of a polymorphic game object: vptr[-1] is
// the std::type_info, whose second word points at the mangled name
// ("11LocalPlayer"). Leading length digits are stripped.
std::string rttiClassName(std::uintptr_t object) {
    const auto vptr = readPointer(object);
    if (!vptr || *vptr < sizeof(void*)) return {};
    const auto typeInfo = readPointer(*vptr - sizeof(void*));
    if (!typeInfo || *typeInfo == 0) return {};
    const auto namePtr = readPointer(*typeInfo + sizeof(void*));
    if (!namePtr || *namePtr == 0) return {};
    std::string name;
    char chunk[16];
    for (std::uintptr_t at = *namePtr; name.size() < 96; at += sizeof(chunk)) {
        if (!backend::safeRead(at, chunk, sizeof(chunk))) break;
        const auto* end = static_cast<const char*>(std::memchr(chunk, 0, sizeof(chunk)));
        name.append(chunk, end ? static_cast<std::size_t>(end - chunk) : sizeof(chunk));
        if (end) break;
    }
    std::size_t digits = 0;
    while (digits < name.size() && name[digits] >= '0' && name[digits] <= '9') ++digits;
    return name.substr(digits);
}

LogicSide sideOfClass(std::string_view cls) {
    if (cls.find("LocalPlayer") != std::string_view::npos) return LogicSide::Client;
    if (cls.find("ServerPlayer") != std::string_view::npos || cls.find("SimulatedPlayer") != std::string_view::npos) {
        return LogicSide::Server;
    }
    return LogicSide::Unknown;
}

const char* toString(LogicSide side) {
    switch (side) {
        case LogicSide::Client: return "client";
        case LogicSide::Server: return "server";
        default: return "unknown";
    }
}

// Side per player vtable; the first sighting of each class is logged.
std::mutex gSideMutex;
std::unordered_map<std::uintptr_t, LogicSide> gSideByVtable;

LogicSide playerSide(void* player) {
    const auto object = reinterpret_cast<std::uintptr_t>(player);
    if (!isGameObject(object)) return LogicSide::Unknown;
    const auto vptr = *readPointer(object);
    {
        std::lock_guard lock(gSideMutex);
        if (const auto it = gSideByVtable.find(vptr); it != gSideByVtable.end()) return it->second;
    }
    const auto cls = rttiClassName(object);
    const auto side = sideOfClass(cls);
    std::lock_guard lock(gSideMutex);
    if (gSideByVtable.emplace(vptr, side).second) {
        coreLog().info("item use from player class '{}' ({} side)", cls.empty() ? "?" : cls, toString(side));
    }
    return side;
}

std::uintptr_t itemOfStack(void* itemStack) {
    if (!itemStack) return 0;
    const auto counter = readPointer(reinterpret_cast<std::uintptr_t>(itemStack) + gOffsets.itemStackItem);
    if (!counter || *counter == 0) return 0;
    const auto item = readPointer(*counter);
    return item ? *item : 0;
}

std::string qualify(void* item, const std::string& name) {
    if (name.find(':') != std::string::npos) return name;
    if (const auto ns = hook::fieldOffset("Item::mNamespace")) {
        if (auto value = readStdString(reinterpret_cast<std::uintptr_t>(item) + *ns, 64);
            value && !value->empty() && value->find(':') == std::string::npos) {
            return *value + ":" + name;
        }
    }
    return "minecraft:" + name;
}

// ---- detours -------------------------------------------------------------------------

// Exceptions never leave a detour; the first few are logged so a failure in
// Core's event code is visible instead of silently dropping events.
std::atomic<int> gDetourErrors{0};
void reportDetourError(const char* where, const char* what) {
    const int n = gDetourErrors.fetch_add(1);
    if (n < 5) coreLog().error("{}: exception in event code: {}{}", where, what, n == 4 ? " (further ones not logged)" : "");
}

std::uint64_t useItemDetour(void* gameMode, void* itemStack, std::uint32_t mode) {
    bool cancelled = false;
    try {
        if (hasListeners<ItemUseEvent>()) {
            ItemUseEvent event;
            event.itemStack = itemStack;
            const auto player = readPointer(reinterpret_cast<std::uintptr_t>(gameMode) + gOffsets.gameModePlayer);
            event.player = player ? reinterpret_cast<void*>(*player) : nullptr;
            if (const auto item = itemOfStack(itemStack)) {
                {
                    std::shared_lock lock(gItemsMutex);
                    if (const auto it = gItemsByPointer.find(item); it != gItemsByPointer.end()) {
                        event.itemId = it->second.id;
                        event.itemNumericId = it->second.numericId;
                    }
                }
                if (event.itemId.empty()) {
                    std::int16_t id = 0;
                    if (backend::safeRead(item + gOffsets.itemId, &id, sizeof(id))) event.itemNumericId = id;
                }
            }
            event.playerName = playerName(event.player);
            event.side = playerSide(event.player);
            cancelled = !publish(event);
        }
    } catch (const std::exception& e) {
        reportDetourError("OnItemUse", e.what());
    } catch (...) {
        reportDetourError("OnItemUse", "unknown exception");
    }
    if (cancelled) return 0;
    return gUseItemOriginal(gameMode, itemStack, mode);
}

void* itemCtorDetour(void* self, const std::string& name, std::int16_t id) {
    void* result = gItemCtorOriginal(self, name, id);
    try {
        ItemInfo info{qualify(self, name), id};
        if (gItemsLogged.fetch_add(1) < 3) {
            coreLog().info("item constructed: raw name '{}' -> '{}' (id {})", name, info.id, id);
        }
        detail::recordItem(info.id, info.numericId);
        ItemRegisteredEvent event;
        event.itemId = info.id;
        event.numericId = info.numericId;
        {
            std::unique_lock lock(gItemsMutex);
            gItemsByPointer.insert_or_assign(reinterpret_cast<std::uintptr_t>(self), std::move(info));
        }
        if (hasListeners<ItemRegisteredEvent>()) publish(event);
    } catch (const std::exception& e) {
        reportDetourError("OnItemRegister", e.what());
    } catch (...) {
        reportDetourError("OnItemRegister", "unknown exception");
    }
    return result;
}

void onGameLoaded(const char* how);

bool isGameLoad(const char* filename, int flags, void* handle) {
    return handle && filename && !(flags & RTLD_NOLOAD) && std::strstr(filename, kGameModule);
}

void* dlopenDetour(const char* filename, int flags) {
    void* handle = gDlopenOriginal(filename, flags);
    if (!tInLoaderHook && isGameLoad(filename, flags, handle)) {
        tInLoaderHook = true;
        onGameLoaded("dlopen");
        tInLoaderHook = false;
    }
    return handle;
}

void* dlopenExtDetour(const char* filename, int flags, const android_dlextinfo* info) {
    void* handle = gDlopenExtOriginal(filename, flags, info);
    if (!tInLoaderHook && isGameLoad(filename, flags, handle)) {
        tInLoaderHook = true;
        onGameLoaded("android_dlopen_ext");
        tInLoaderHook = false;
    }
    return handle;
}

// ---- installation ---------------------------------------------------------------------

void installDemanded() {
    if (!gGameLoaded.load(std::memory_order_acquire)) return;
    std::lock_guard lock(gMutex);
    if (gWantItemUse && gItemUseHook == 0 && !gItemUseFailed) {
        gItemUseHook = hook::hook("OnItemUse", &useItemDetour, &gUseItemOriginal);
        gItemUseFailed = gItemUseHook == 0;
        if (gItemUseFailed) coreLog().warn("ItemUseEvent will not fire on this game version");
    }
    if (gWantItemRegister && gItemRegisterHook == 0 && !gItemRegisterFailed) {
        gItemRegisterHook = hook::hook("OnItemRegister", &itemCtorDetour, &gItemCtorOriginal);
        gItemRegisterFailed = gItemRegisterHook == 0;
        if (gItemRegisterFailed) coreLog().warn("item registry tracking is unavailable on this game version");
    }
}

void removeLoaderHooks() {
    std::lock_guard lock(gMutex);
    if (gDlopenHook) hook::unhook(std::exchange(gDlopenHook, 0));
    if (gDlopenExtHook) hook::unhook(std::exchange(gDlopenExtHook, 0));
}

void onGameLoaded(const char* how) {
    if (gGameLoaded.exchange(true)) return;
    const auto version = gameVersion();
    coreLog().info("{} detected ({}), game version {}", kGameModule, how, version.empty() ? "unknown" : version);
    loadOffsets();
    installDemanded();
}

void installLoaderHooks() {
    void* libdl = dlopen("libdl.so", RTLD_NOW | RTLD_NOLOAD);
    if (!libdl) {
        coreLog().warn("libdl.so not found; relying on polling for game load");
        return;
    }
    const auto dlopenAddress = reinterpret_cast<std::uintptr_t>(dlsym(libdl, "dlopen"));
    const auto dlopenExtAddress = reinterpret_cast<std::uintptr_t>(dlsym(libdl, "android_dlopen_ext"));
    dlclose(libdl);
    std::lock_guard lock(gMutex);
    if (dlopenAddress) {
        gDlopenHook = hook::hookAddress(dlopenAddress, reinterpret_cast<void*>(&dlopenDetour),
                                        reinterpret_cast<void**>(&gDlopenOriginal), hook::Priority::Normal, "dlopen");
    }
    if (dlopenExtAddress) {
        gDlopenExtHook = hook::hookAddress(dlopenExtAddress, reinterpret_cast<void*>(&dlopenExtDetour),
                                           reinterpret_cast<void**>(&gDlopenExtOriginal), hook::Priority::Normal,
                                           "android_dlopen_ext");
    }
}

void startWatcher() {
    gStopWatcher.store(false);
    std::thread([] {
        // Up to 15 minutes; normally the dlopen hooks win long before.
        for (int i = 0; i < 15 * 60 * 20 && !gStopWatcher.load(); ++i) {
            if (gGameLoaded.load()) break;
            if (backend::moduleLoaded(kGameModule)) {
                onGameLoaded("poll");
                break;
            }
            usleep(50 * 1000);
        }
        if (gGameLoaded.load()) removeLoaderHooks();
    }).detach();
}

}  // namespace
}  // namespace core::android

namespace core::backend {

using namespace core::android;

void initialize() {
    // Version detection uses JNI; do it now, on the host's (Java) thread.
    const auto version = gameVersion();
    coreLog().info("game version: {}", version.empty() ? "unknown (all signature rules will be tried)" : version);
    if (moduleLoaded(kGameModule)) {
        onGameLoaded("already loaded");
        return;
    }
    installLoaderHooks();
    startWatcher();
}

void onEventDemand(std::string_view eventName) {
    {
        std::lock_guard lock(gMutex);
        if (eventName == ItemUseEvent::kEventName) {
            gWantItemUse = true;
        } else if (eventName == ItemRegisteredEvent::kEventName) {
            gWantItemRegister = true;
        } else {
            return;
        }
    }
    installDemanded();
}

bool startItemTracking() {
    {
        std::lock_guard lock(gMutex);
        gWantItemRegister = true;
    }
    installDemanded();
    std::lock_guard lock(gMutex);
    return !gItemRegisterFailed;  // true while pending (game not loaded yet)
}

void shutdownEventSources() {
    gStopWatcher.store(true);
    std::lock_guard lock(gMutex);
    // Core removes the hooks right after this; forget them so enable() can
    // install them again.
    gWantItemUse = gWantItemRegister = false;
    gItemUseHook = gItemRegisterHook = 0;
    gItemUseFailed = gItemRegisterFailed = false;
    gDlopenHook = gDlopenExtHook = 0;
}

}  // namespace core::backend
