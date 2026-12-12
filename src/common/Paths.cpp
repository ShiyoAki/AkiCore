#include "common/Runtime.hpp"
#include "core/Mod.hpp"
#include "core/Paths.hpp"

namespace core {

namespace paths {

std::filesystem::path modDir() { return detail::Runtime::get().context().modDir; }
std::filesystem::path configDir() { return detail::Runtime::get().context().configDir; }
std::filesystem::path dataDir() { return detail::Runtime::get().context().dataDir; }
std::filesystem::path resourcesDir() { return detail::Runtime::get().context().resourcesDir; }

}  // namespace paths

const ModInfo& modInfo() { return detail::Runtime::get().context().info; }

ModState modState() noexcept { return detail::Runtime::get().state(); }

}  // namespace core
