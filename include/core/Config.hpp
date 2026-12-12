#pragma once

// JSON config with the same semantics as Preloader's pl::config::ConfigFile:
//   * the defaults object carries an integer "version";
//   * load() creates the file from defaults when missing or unreadable;
//   * loaded values are merged over the defaults (RFC 7386 merge-patch), so
//     keys added in a newer default set appear automatically;
//   * "version" is always reset to the default version;
//   * the file is rewritten (atomically, via <file>.tmp) when the merged result
//     differs from what was on disk.
// The same format and behaviour is used on Windows.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <nlohmann/json.hpp>

namespace core::config {

using Json = nlohmann::ordered_json;

// <configDir>/config.json of the current mod.
std::filesystem::path defaultPath();

bool writeJsonFile(const std::filesystem::path& path, const Json& value);
std::optional<Json> readJsonFile(const std::filesystem::path& path, std::string* error = nullptr);

class ConfigFile {
public:
    explicit ConfigFile(Json defaults, std::filesystem::path path = defaultPath());

    // Returns false only if the file could not be written.
    bool load();
    bool save() const;

    [[nodiscard]] Json& data() noexcept { return mValue; }
    [[nodiscard]] const Json& data() const noexcept { return mValue; }
    [[nodiscard]] const Json& defaults() const noexcept { return mDefaults; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return mPath; }

    // Top-level key or JSON pointer ("/a/b"). Returns `fallback` when missing or
    // of the wrong type.
    template <class T>
    T get(std::string_view key, T fallback) const {
        try {
            const Json* node = find(key);
            return node && holds<T>(*node) ? node->get<T>() : fallback;
        } catch (...) {
            return fallback;
        }
    }

    template <class T>
    void set(std::string_view key, T&& value) {
        if (!key.empty() && key.front() == '/') {
            mValue[Json::json_pointer(std::string(key))] = std::forward<T>(value);
        } else {
            mValue[std::string(key)] = std::forward<T>(value);
        }
    }

private:
    // nlohmann converts between scalar kinds silently (true -> 1); a config
    // value of the wrong JSON type must yield the fallback instead.
    template <class T>
    static bool holds(const Json& node) {
        if constexpr (std::is_same_v<T, bool>) {
            return node.is_boolean();
        } else if constexpr (std::is_integral_v<T>) {
            return node.is_number_integer();
        } else if constexpr (std::is_floating_point_v<T>) {
            return node.is_number();
        } else if constexpr (std::is_same_v<T, std::string>) {
            return node.is_string();
        } else {
            return true;  // structured types: rely on from_json throwing
        }
    }

    const Json* find(std::string_view key) const;

    Json mDefaults;
    Json mValue;
    std::filesystem::path mPath;
};

// Typed variant: T needs an integral `version` member and to_json/from_json
// for nlohmann::json (e.g. NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT).
template <class T>
class TypedConfig {
public:
    explicit TypedConfig(T defaults = T{}, std::filesystem::path path = defaultPath())
        : mDefaults(std::move(defaults)), mFile(Json(nlohmann::json(mDefaults)), std::move(path)), mValue(mDefaults) {}

    bool load() {
        const bool ok = mFile.load();
        try {
            mValue = nlohmann::json(mFile.data()).template get<T>();
        } catch (...) {
            mValue = mDefaults;
        }
        return ok;
    }

    bool save() {
        mFile.data() = Json(nlohmann::json(mValue));
        return mFile.save();
    }

    [[nodiscard]] T& value() noexcept { return mValue; }
    [[nodiscard]] const T& value() const noexcept { return mValue; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return mFile.path(); }

private:
    T mDefaults;
    ConfigFile mFile;
    T mValue;
};

}  // namespace core::config
