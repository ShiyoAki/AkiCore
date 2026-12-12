#pragma once

// Per-mod directories. Android: <mods>/<ModName>/{config,data,resources}
// (as provided by Preloader's ModContext). Windows: the LeviLamina mod
// directory with the same sub-folders. Empty paths before load().

#include <filesystem>

namespace core::paths {

std::filesystem::path modDir();
std::filesystem::path configDir();
std::filesystem::path dataDir();
std::filesystem::path resourcesDir();

}  // namespace core::paths
