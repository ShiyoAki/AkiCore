#pragma once

// Compile-time platform selection. The build defines exactly one of
// CORE_PLATFORM_ANDROID / CORE_PLATFORM_WINDOWS (see CMakeLists.txt).
// Business mods should not branch on these; they exist for Core itself and
// for the rare mod that genuinely needs platform-specific behaviour.

#include <string>
#include <string_view>

#if defined(CORE_PLATFORM_ANDROID) + defined(CORE_PLATFORM_WINDOWS) != 1
#error "Define exactly one of CORE_PLATFORM_ANDROID or CORE_PLATFORM_WINDOWS"
#endif

namespace core {

enum class Platform {
    Android,
    Windows,
};

#if defined(CORE_PLATFORM_ANDROID)
inline constexpr Platform kPlatform = Platform::Android;
#else
inline constexpr Platform kPlatform = Platform::Windows;
#endif

// "android-arm64" / "windows-x64": also the key of the signature database.
std::string_view platformKey() noexcept;

// Minecraft version string as reported by the host ("1.26.66.1"), or empty
// when the backend cannot determine it.
std::string gameVersion();

}  // namespace core
