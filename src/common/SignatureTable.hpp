#pragma once

// Versioned signature database. One JSON document per platform:
//
// {
//   "schema": 1,
//   "platform": "android-arm64",
//   "module": "libminecraftpe.so",
//   "rules": [
//     { "name": "1.26.6x", "min": "1.26.60", "max": "1.26.69.9999",
//       "targets": {
//         "OnItemUse": { "native": "GameMode::useItem(...)",
//                        "strategies": [ { "pattern": "FD 7B ...", "offset": 0 },
//                                        { "vtable": "8GameMode", "slot": 12 },
//                                        { "symbol": "_ZN8GameMode7useItemER9ItemStack" } ] } },
//       "fields": { "GameMode::mPlayer": 8 } } ] }
//
// Rules are tried in document order; override documents are placed in front
// of the embedded one. A rule without min/max matches every version. When the
// game version is unknown every rule is considered.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace core::detail {

struct Strategy {
    enum class Kind { Pattern, Vtable, Symbol };
    Kind kind = Kind::Pattern;
    std::string text;            // pattern / typeinfo name / symbol
    std::size_t slot = 0;        // vtable slot
    std::ptrdiff_t offset = 0;   // added to the match (pattern only)

    [[nodiscard]] std::string describe() const;
};

struct TargetDef {
    std::string native;
    std::vector<Strategy> strategies;
};

struct Rule {
    std::string name;
    std::string source;  // "embedded" or a file path
    std::string min;
    std::string max;
    std::map<std::string, TargetDef, std::less<>> targets;
    std::map<std::string, std::ptrdiff_t, std::less<>> fields;
};

class SignatureTable {
public:
    // Parses one document. `prepend` puts its rules before existing ones.
    bool addDocument(std::string_view json, std::string source, bool prepend, std::string* error);
    void clear();

    [[nodiscard]] std::vector<const Rule*> rulesFor(std::string_view gameVersion) const;
    [[nodiscard]] const std::vector<Rule>& rules() const noexcept { return mRules; }
    [[nodiscard]] std::vector<std::string> targetNames() const;
    [[nodiscard]] const std::string& module() const noexcept { return mModule; }
    [[nodiscard]] bool empty() const noexcept { return mRules.empty(); }

    // -1 / 0 / 1, numeric per component, missing components are 0
    // ("1.26.66.1" > "1.26.60", "1.26.66" == "1.26.66.0").
    static int compareVersions(std::string_view a, std::string_view b);
    static bool matches(const Rule& rule, std::string_view gameVersion);

private:
    std::vector<Rule> mRules;
    std::string mModule;
};

}  // namespace core::detail
