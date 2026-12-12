#pragma once

// Lifecycle driver shared by all backends. The platform entry (PLGetModRegistration
// on Android, ll::mod::NativeMod on Windows) builds a HostContext and forwards
// the four lifecycle calls here; Runtime wraps the business mod's calls with
// Core's own setup and teardown.

#include <filesystem>
#include <mutex>
#include <string>

#include "core/Mod.hpp"

namespace core::detail {

struct HostContext {
    ModInfo info;
    std::filesystem::path modDir;
    std::filesystem::path configDir;
    std::filesystem::path dataDir;
    std::filesystem::path resourcesDir;
};

class Runtime {
public:
    static Runtime& get();

    bool load(HostContext context);
    bool enable();
    bool disable();
    bool unload();

    [[nodiscard]] const HostContext& context() const noexcept { return mContext; }
    [[nodiscard]] ModState state() const noexcept { return mState; }

private:
    Runtime() = default;

    HostContext mContext;
    ModState mState = ModState::Unloaded;
    std::mutex mMutex;
};

// Implemented in Hook.cpp: tear down everything installed through core::hook.
void removeAllHooks();
void revertAllPatches();
// Loads the embedded signature table plus <configDir>/signatures.json.
void initSignatureTable();

}  // namespace core::detail
