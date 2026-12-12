#pragma once

// Read-only view of the items the game has constructed. Core does not create
// items: they come from behavior packs (data files). This lets C++ check that a
// data-defined item actually made it into the game.
//
// Populated by the "OnItemRegister" hook, which Core installs when the first
// listener subscribes to ItemRegisteredEvent or when trackItemRegistry() is
// called. Items constructed before the hook was installed are not seen.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace core::items {

// Starts observing item construction (idempotent). Returns false when the
// target cannot be resolved on this version.
bool trackItemRegistry();

bool isRegistered(std::string_view itemId);
std::optional<std::int32_t> numericId(std::string_view itemId);
std::size_t registeredCount();

// Identifiers declared in a behavior pack: items/**/*.json ->
// "minecraft:item"."description"."identifier". Pure file parsing.
std::vector<std::string> declaredItems(const std::string& behaviorPackDir);

}  // namespace core::items
