// Windows entry.
//
// With CORE_WITH_LEVILAMINA the four lifecycle calls are mapped onto
// ll::mod::NativeMod (LeviLamina's LL_REGISTER_MOD contract). That path is a
// phase-2 skeleton and is not compiled or verified in phase 1.
//
// Without it (default, also used by the unit tests) the entry exposes the
// lifecycle as plain functions so a host or test can drive it.

#include "common/Runtime.hpp"
#include "core/Mod.hpp"

namespace core::detail {
const int kPlatformEntryAnchor = 1;
}  // namespace core::detail

#if defined(CORE_WITH_LEVILAMINA)

#include <ll/api/mod/NativeMod.h>
#include <ll/api/mod/RegisterHelper.h>

namespace core::detail {

class LeviLaminaBridge {
public:
    static LeviLaminaBridge& getInstance() {
        static LeviLaminaBridge instance;
        return instance;
    }
    LeviLaminaBridge() : mSelf(*ll::mod::NativeMod::current()) {}

    bool load() {
        HostContext host;
        host.info.id = mSelf.getName();
        host.info.name = mSelf.getName();
        host.modDir = mSelf.getModDir();
        host.configDir = mSelf.getConfigDir();
        host.dataDir = mSelf.getDataDir();
        host.resourcesDir = mSelf.getModDir() / "resources";
        return Runtime::get().load(std::move(host));
    }
    bool enable() { return Runtime::get().enable(); }
    bool disable() { return Runtime::get().disable(); }
    bool unload() { return Runtime::get().unload(); }

private:
    ll::mod::NativeMod& mSelf;
};

}  // namespace core::detail

LL_REGISTER_MOD(core::detail::LeviLaminaBridge, core::detail::LeviLaminaBridge::getInstance());

#else

// No host entry: tests and tools drive core::detail::Runtime directly.

#endif
