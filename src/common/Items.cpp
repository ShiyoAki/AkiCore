#include "core/Items.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <system_error>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "core/Config.hpp"

namespace core {
namespace {

struct Registry {
    std::mutex mutex;
    std::map<std::string, std::int32_t, std::less<>> items;
};

Registry& registry() {
    static Registry instance;
    return instance;
}

}  // namespace

namespace detail {

void recordItem(std::string itemId, std::int32_t numericId) {
    if (itemId.empty()) return;
    auto& r = registry();
    std::lock_guard lock(r.mutex);
    r.items.insert_or_assign(std::move(itemId), numericId);
}

void clearItems() {
    auto& r = registry();
    std::lock_guard lock(r.mutex);
    r.items.clear();
}

}  // namespace detail

namespace items {

bool trackItemRegistry() { return backend::startItemTracking(); }

bool isRegistered(std::string_view itemId) { return numericId(itemId).has_value(); }

std::optional<std::int32_t> numericId(std::string_view itemId) {
    auto& r = registry();
    std::lock_guard lock(r.mutex);
    const auto it = r.items.find(itemId);
    if (it == r.items.end()) return std::nullopt;
    return it->second;
}

std::size_t registeredCount() {
    auto& r = registry();
    std::lock_guard lock(r.mutex);
    return r.items.size();
}

std::vector<std::string> declaredItems(const std::string& behaviorPackDir) {
    std::vector<std::string> ids;
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::path(behaviorPackDir) / "items";
    if (!std::filesystem::is_directory(root, ec)) return ids;
    for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != ".json") continue;
        const auto json = config::readJsonFile(it->path());
        if (!json || !json->is_object()) continue;
        const config::Json::json_pointer pointer{"/minecraft:item/description/identifier"};
        if (json->contains(pointer) && json->at(pointer).is_string()) {
            ids.push_back(json->at(pointer).get<std::string>());
        }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

}  // namespace items
}  // namespace core
