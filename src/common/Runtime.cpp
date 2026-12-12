#include "common/Runtime.hpp"

#include <exception>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "core/Config.hpp"
#include "core/Core.hpp"
#include "core/Log.hpp"

namespace core::detail {
namespace {

template <class Fn>
bool guarded(const char* phase, Fn&& fn) {
    try {
        return fn();
    } catch (const std::exception& e) {
        coreLog().error("{}() threw: {}", phase, e.what());
    } catch (...) {
        coreLog().error("{}() threw an unknown exception", phase);
    }
    return false;
}

// <configDir>/core.json: settings of Core itself, same file semantics as any
// other ConfigFile.
void loadCoreSettings(const HostContext& context) {
    const std::string name = context.info.name.empty() ? context.info.id : context.info.name;
    if (context.configDir.empty()) {
        configureLoggers(name, false);
        return;
    }
    config::ConfigFile settings(
        config::Json{
            {"version", 1},
            // Forces the game version used to select signature rules; empty = detect.
            {"gameVersion", ""},
            // Enables debug-level Core logs.
            {"debugLog", false},
        },
        context.configDir / "core.json");
    const bool saved = settings.load();
    configureLoggers(name, settings.get<bool>("debugLog", false));
    setGameVersionOverride(settings.get<std::string>("gameVersion", ""));
    if (!saved) coreLog().warn("could not write {}", settings.path().string());
}

}  // namespace

Runtime& Runtime::get() {
    static Runtime instance;
    return instance;
}

bool Runtime::load(HostContext context) {
    {
        std::lock_guard lock(mMutex);
        if (mState != ModState::Unloaded) {
            coreLog().warn("load() called twice; ignored");
            return true;
        }
        mContext = std::move(context);
    }
    loadCoreSettings(mContext);
    coreLog().info("AkiCore {}.{}.{} ({}) loading {} {}", kVersionMajor, kVersionMinor, kVersionPatch,
                   backend::platformKey(), mContext.info.name, mContext.info.version);
    initSignatureTable();
    guarded("backend initialize", [] {
        backend::initialize();
        return true;
    });

    if (!guarded("load", [] { return registeredMod().load(); })) return false;
    std::lock_guard lock(mMutex);
    mState = ModState::Loaded;
    return true;
}

bool Runtime::enable() {
    {
        std::lock_guard lock(mMutex);
        if (mState == ModState::Enabled) return true;
        if (mState != ModState::Loaded) {
            coreLog().error("enable() before load()");
            return false;
        }
    }
    if (!guarded("enable", [] { return registeredMod().enable(); })) return false;
    std::lock_guard lock(mMutex);
    mState = ModState::Enabled;
    return true;
}

bool Runtime::disable() {
    {
        std::lock_guard lock(mMutex);
        if (mState != ModState::Enabled) return true;
    }
    const bool ok = guarded("disable", [] { return registeredMod().disable(); });
    // Whatever the mod did, stop feeding it events and take its code changes out.
    guarded("backend shutdown", [] {
        backend::shutdownEventSources();
        return true;
    });
    clearAllListeners();
    removeAllHooks();
    revertAllPatches();
    std::lock_guard lock(mMutex);
    mState = ModState::Loaded;
    return ok;
}

bool Runtime::unload() {
    bool ok = true;
    if (state() == ModState::Enabled) ok = disable();
    {
        std::lock_guard lock(mMutex);
        if (mState == ModState::Unloaded) return ok;
    }
    ok = guarded("unload", [] { return registeredMod().unload(); }) && ok;
    clearItems();
    std::lock_guard lock(mMutex);
    mState = ModState::Unloaded;
    return ok;
}

}  // namespace core::detail
