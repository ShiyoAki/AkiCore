#include "common/SignatureTable.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <set>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

namespace core::detail {
namespace {

std::vector<long long> versionParts(std::string_view v) {
    std::vector<long long> parts;
    long long current = 0;
    bool inNumber = false;
    for (const char c : v) {
        if (std::isdigit(static_cast<unsigned char>(c))) {
            current = std::min<long long>(current * 10 + (c - '0'), std::numeric_limits<int>::max());
            inNumber = true;
        } else if (inNumber) {
            parts.push_back(current);
            current = 0;
            inNumber = false;
        }
    }
    if (inNumber) parts.push_back(current);
    return parts;
}

std::string stringField(const nlohmann::json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

}  // namespace

std::string Strategy::describe() const {
    switch (kind) {
        case Kind::Pattern:
            return offset == 0 ? fmt::format("pattern '{}'", text) : fmt::format("pattern '{}' {:+#x}", text, offset);
        case Kind::Vtable:
            return fmt::format("vtable {}[{}]", text, slot);
        case Kind::Symbol:
            return fmt::format("symbol {}", text);
    }
    return "?";
}

int SignatureTable::compareVersions(std::string_view a, std::string_view b) {
    const auto pa = versionParts(a);
    const auto pb = versionParts(b);
    const std::size_t n = std::max(pa.size(), pb.size());
    for (std::size_t i = 0; i < n; ++i) {
        const long long x = i < pa.size() ? pa[i] : 0;
        const long long y = i < pb.size() ? pb[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool SignatureTable::matches(const Rule& rule, std::string_view gameVersion) {
    if (gameVersion.empty()) return true;
    if (!rule.min.empty() && compareVersions(gameVersion, rule.min) < 0) return false;
    if (!rule.max.empty() && compareVersions(gameVersion, rule.max) > 0) return false;
    return true;
}

bool SignatureTable::addDocument(std::string_view json, std::string source, bool prepend, std::string* error) {
    const auto root = nlohmann::json::parse(json, nullptr, false, true);
    if (root.is_discarded() || !root.is_object()) {
        if (error) *error = "not a JSON object";
        return false;
    }
    if (root.value("schema", 0) != 1) {
        if (error) *error = "unsupported schema (expected 1)";
        return false;
    }
    const auto rules = root.find("rules");
    if (rules == root.end() || !rules->is_array()) {
        if (error) *error = "missing 'rules' array";
        return false;
    }

    std::vector<Rule> parsed;
    for (const auto& r : *rules) {
        if (!r.is_object()) continue;
        Rule rule;
        rule.name = stringField(r, "name");
        rule.source = source;
        rule.min = stringField(r, "min");
        rule.max = stringField(r, "max");
        if (const auto targets = r.find("targets"); targets != r.end() && targets->is_object()) {
            for (const auto& [name, t] : targets->items()) {
                if (!t.is_object()) continue;
                TargetDef def;
                def.native = stringField(t, "native");
                const auto strategies = t.find("strategies");
                if (strategies == t.end() || !strategies->is_array()) continue;
                for (const auto& s : *strategies) {
                    if (!s.is_object()) continue;
                    Strategy st;
                    if (s.contains("pattern") && s["pattern"].is_string()) {
                        st.kind = Strategy::Kind::Pattern;
                        st.text = s["pattern"].get<std::string>();
                        st.offset = s.value("offset", static_cast<std::ptrdiff_t>(0));
                    } else if (s.contains("vtable") && s["vtable"].is_string() && s.contains("slot") &&
                               s["slot"].is_number_unsigned()) {
                        st.kind = Strategy::Kind::Vtable;
                        st.text = s["vtable"].get<std::string>();
                        st.slot = s["slot"].get<std::size_t>();
                    } else if (s.contains("symbol") && s["symbol"].is_string()) {
                        st.kind = Strategy::Kind::Symbol;
                        st.text = s["symbol"].get<std::string>();
                    } else {
                        continue;
                    }
                    def.strategies.push_back(std::move(st));
                }
                rule.targets.emplace(name, std::move(def));
            }
        }
        if (const auto fields = r.find("fields"); fields != r.end() && fields->is_object()) {
            for (const auto& [name, value] : fields->items()) {
                if (value.is_number_integer()) rule.fields.emplace(name, value.get<std::ptrdiff_t>());
            }
        }
        parsed.push_back(std::move(rule));
    }

    if (const auto module = stringField(root, "module"); !module.empty() && (mModule.empty() || prepend)) {
        mModule = module;
    }
    if (prepend) {
        mRules.insert(mRules.begin(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
    } else {
        mRules.insert(mRules.end(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
    }
    return true;
}

void SignatureTable::clear() {
    mRules.clear();
    mModule.clear();
}

std::vector<const Rule*> SignatureTable::rulesFor(std::string_view gameVersion) const {
    std::vector<const Rule*> out;
    for (const auto& rule : mRules) {
        if (matches(rule, gameVersion)) out.push_back(&rule);
    }
    return out;
}

std::vector<std::string> SignatureTable::targetNames() const {
    std::set<std::string> names;
    for (const auto& rule : mRules) {
        for (const auto& [name, def] : rule.targets) names.insert(name);
    }
    return {names.begin(), names.end()};
}

}  // namespace core::detail
