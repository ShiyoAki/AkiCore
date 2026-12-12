#pragma once

// Unified mod lifecycle.
//
//   class MyMod : public core::Mod {
//   public:
//       bool load() override;     // read config, prepare state; game may not be loaded yet
//       bool enable() override;   // subscribe to events, install hooks
//       bool disable() override;  // stop reacting; Core removes this mod's hooks afterwards
//       bool unload() override;   // final cleanup
//   };
//   CORE_REGISTER_MOD(MyMod)
//
// Android: CORE_REGISTER_MOD exports PLGetModRegistration for Preloader
//          (same contract as PL_REGISTER_MOD).
// Windows: the backend maps the four calls onto ll::mod::NativeMod.
// Returning false from any phase is reported to the host as a failure.

#include <string>

namespace core {

struct ModInfo {
    std::string id;       // folder name on Android, mod name on LeviLamina
    std::string name;     // display name from the manifest
    std::string author;
    std::string version;
};

class Mod {
public:
    Mod() = default;
    Mod(const Mod&) = delete;
    Mod& operator=(const Mod&) = delete;
    virtual ~Mod() = default;

    virtual bool load() { return true; }
    virtual bool enable() { return true; }
    virtual bool disable() { return true; }
    virtual bool unload() { return true; }
};

// Metadata of the mod this library belongs to. Empty before load().
const ModInfo& modInfo();

enum class ModState {
    Unloaded,
    Loaded,
    Enabled,
};

ModState modState() noexcept;

namespace detail {

// Defined by CORE_REGISTER_MOD in the business mod.
Mod& registeredMod();

// Defined by the platform entry translation unit. Referencing it from
// CORE_REGISTER_MOD guarantees the entry object is linked out of the static
// Core library even though nothing else refers to it.
extern const int kPlatformEntryAnchor;

}  // namespace detail

}  // namespace core

#define CORE_REGISTER_MOD(TYPE)                                                 \
    namespace core::detail {                                                    \
    Mod& registeredMod() {                                                      \
        static TYPE instance;                                                   \
        return instance;                                                        \
    }                                                                           \
    /* external linkage: forces the platform entry object out of the archive */ \
    const int* kCoreEntryAnchorRef = &kPlatformEntryAnchor;                     \
    }
