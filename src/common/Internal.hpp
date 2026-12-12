#pragma once

// Internal glue between the common translation units. Not part of the public API.

#include <cstdint>
#include <string>
#include <string_view>

#include "core/Log.hpp"

namespace core::detail {

// ---- Log.cpp -----------------------------------------------------------------
void configureLoggers(const std::string& modName, bool debug);
bool logLevelEnabled(LogLevel level) noexcept;

// ---- EventBus.cpp --------------------------------------------------------------
void clearAllListeners();

// ---- Items.cpp -----------------------------------------------------------------
// Called by the backend from the item constructor hook.
void recordItem(std::string itemId, std::int32_t numericId);
void clearItems();

// ---- Platform.cpp --------------------------------------------------------------
// Non-empty value replaces backend detection (core.json "gameVersion").
void setGameVersionOverride(std::string version);

// ---- generated (cmake/EmbedSignatures.cmake) -----------------------------------
std::string_view embeddedSignatures() noexcept;

}  // namespace core::detail
