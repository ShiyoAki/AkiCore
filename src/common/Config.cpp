#include "core/Config.hpp"

#include <fstream>
#include <sstream>
#include <system_error>

#include "core/Log.hpp"
#include "core/Paths.hpp"

namespace core::config {

std::filesystem::path defaultPath() {
    const auto dir = paths::configDir();
    return dir.empty() ? std::filesystem::path{} : dir / "config.json";
}

bool writeJsonFile(const std::filesystem::path& path, const Json& value) {
    if (path.empty()) return false;
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
    }
    auto temp = path;
    temp += ".tmp";
    {
        std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
        if (!stream) return false;
        stream << value.dump(4) << '\n';
        if (!stream.good()) return false;
    }
    std::filesystem::rename(temp, path, ec);
    if (!ec) return true;
    // rename() over an existing file can fail on some filesystems (FUSE / Windows).
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return false;
    }
    return true;
}

std::optional<Json> readJsonFile(const std::filesystem::path& path, std::string* error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        if (error) *error = "cannot open file";
        return std::nullopt;
    }
    std::stringstream buffer;
    buffer << stream.rdbuf();
    try {
        return Json::parse(buffer.str(), nullptr, true, true);
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return std::nullopt;
    }
}

ConfigFile::ConfigFile(Json defaults, std::filesystem::path path)
    : mDefaults(std::move(defaults)), mValue(mDefaults), mPath(std::move(path)) {
    if (!mDefaults.is_object()) mDefaults = Json::object();
    if (!mDefaults.contains("version")) mDefaults["version"] = 1;
    mValue = mDefaults;
}

bool ConfigFile::load() {
    bool rewrite = false;
    Json loaded = mDefaults;
    std::error_code ec;
    if (!mPath.empty() && std::filesystem::exists(mPath, ec)) {
        std::string error;
        if (auto parsed = readJsonFile(mPath, &error)) {
            loaded = std::move(*parsed);
        } else {
            coreLog().warn("Config {}: {} (using defaults)", mPath.string(), error);
            rewrite = true;
        }
    } else {
        rewrite = true;
    }
    if (!loaded.is_object()) {
        loaded = mDefaults;
        rewrite = true;
    }
    const auto& defaultVersion = mDefaults["version"];
    const auto version = loaded.find("version");
    if (version == loaded.end() || !version->is_number_integer() || *version != defaultVersion) {
        rewrite = true;
    }

    Json merged = mDefaults;
    merged.merge_patch(loaded);
    merged["version"] = defaultVersion;
    if (merged != loaded) rewrite = true;
    mValue = std::move(merged);

    if (rewrite && !mPath.empty()) return save();
    return true;
}

bool ConfigFile::save() const { return writeJsonFile(mPath, mValue); }

const Json* ConfigFile::find(std::string_view key) const {
    if (key.empty()) return &mValue;
    if (key.front() == '/') {
        const Json::json_pointer pointer{std::string(key)};
        return mValue.contains(pointer) ? &mValue.at(pointer) : nullptr;
    }
    const auto it = mValue.find(std::string(key));
    return it != mValue.end() ? &*it : nullptr;
}

}  // namespace core::config
