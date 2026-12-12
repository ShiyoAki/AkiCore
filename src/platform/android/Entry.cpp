// Preloader entry: the same contract PL_REGISTER_MOD produces
// (extern "C" PLGetModRegistration -> {instance, load, enable, disable, unload}),
// forwarded to core::detail::Runtime.

#include <pl/Mod.hpp>

#include "common/Runtime.hpp"
#include "core/Mod.hpp"
#include "platform/android/AndroidInternal.hpp"

namespace core::detail {
// Referenced by CORE_REGISTER_MOD so the linker pulls this object out of the
// static library (external linkage via the declaration in Mod.hpp).
const int kPlatformEntryAnchor = 1;
}  // namespace core::detail

namespace {

using core::detail::HostContext;
using core::detail::Runtime;

HostContext makeContext(const pl::mod::ModContext& context) {
    const auto& info = context.info();
    HostContext host;
    host.info.id = info.id;
    host.info.name = info.displayName.empty() ? info.id : info.displayName;
    host.info.author = info.author;
    host.info.version = info.version;
    host.modDir = context.modRootPath();
    host.configDir = context.configDir();
    host.dataDir = context.dataDir();
    host.resourcesDir = context.resourceDir();
    return host;
}

bool onLoad(void*, pl::mod::ModContext& context) {
    core::android::setJavaVm(context.javaVm());
    core::android::setModId(context.id());
    return Runtime::get().load(makeContext(context));
}

bool onEnable(void*, pl::mod::ModContext&) { return Runtime::get().enable(); }
bool onDisable(void*, pl::mod::ModContext&) { return Runtime::get().disable(); }
bool onUnload(void*, pl::mod::ModContext&) { return Runtime::get().unload(); }

}  // namespace

extern "C" PL_EXPORT pl::mod::ModRegistration* PLGetModRegistration() {
    // `instance` stays null: Preloader only passes it back to the callbacks.
    // The business mod object is created on first use inside Runtime::load(),
    // after the paths are known, so its members may call core::paths / the
    // default config path in their initializers.
    static pl::mod::ModRegistration registration{
        .instance = nullptr,
        .load = onLoad,
        .enable = onEnable,
        .disable = onDisable,
        .unload = onUnload,
    };
    return &registration;
}
