#include "core/Hook.hpp"

#include <chrono>
#include <map>
#include <mutex>
#include <set>
#include <system_error>

#include <fmt/format.h>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "common/Pattern.hpp"
#include "common/Runtime.hpp"
#include "common/SignatureTable.hpp"
#include "core/Config.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/Platform.hpp"

namespace core {
namespace {

using detail::Pattern;
using detail::ScanResult;
using detail::SignatureTable;
using detail::Strategy;

struct ResolverState {
    std::mutex mutex;
    SignatureTable table;
    std::map<std::string, hook::Resolution, std::less<>> cache;
    std::map<std::string, ScanResult, std::less<>> patternCache;  // keyed by pattern text
    bool prescanned = false;
};

struct HookRecord {
    std::uintptr_t address = 0;
    void* detour = nullptr;
    std::string tag;
};

struct PatchRecord {
    std::uintptr_t address = 0;
    std::uint64_t handle = 0;  // backend patch handle
};

struct ModificationState {
    std::mutex mutex;
    std::map<hook::HookId, HookRecord> hooks;
    std::map<hook::PatchId, PatchRecord> patches;
    std::uint64_t nextHook = 1;
    std::uint64_t nextPatch = 1;
};

ResolverState& resolver() {
    static ResolverState instance;
    return instance;
}

ModificationState& modifications() {
    static ModificationState instance;
    return instance;
}

std::string gameModuleLocked(const ResolverState& s) {
    return s.table.module().empty() ? backend::defaultGameModule() : s.table.module();
}

std::vector<std::pair<std::uintptr_t, std::uintptr_t>> rangesOf(std::string_view module) {
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> out;
    for (const auto& r : backend::executableRanges(module)) out.emplace_back(r.begin, r.end);
    return out;
}

bool inRanges(std::uintptr_t address, const std::vector<std::pair<std::uintptr_t, std::uintptr_t>>& ranges) {
    for (const auto& [b, e] : ranges) {
        if (address >= b && address < e) return true;
    }
    return false;
}

std::string where(std::string_view module, std::uintptr_t address) {
    if (address == 0) return "0";
    const auto base = backend::moduleBase(module);
    if (base != 0 && address >= base) return fmt::format("{}+{:#x}", module, address - base);
    return fmt::format("{:#x}", address);
}

const char* kindName(Strategy::Kind kind) {
    switch (kind) {
        case Strategy::Kind::Pattern: return "pattern";
        case Strategy::Kind::Vtable: return "vtable";
        case Strategy::Kind::Symbol: return "symbol";
    }
    return "?";
}

std::string describeScan(const ScanResult& r) {
    if (r.matches == 0) return "not found";
    if (r.matches > 1) return fmt::format("ambiguous ({}+ matches)", r.matches);
    return "ok";
}

// One pass over the module for every pattern of every applicable rule.
void prescanLocked(ResolverState& s, const std::vector<const detail::Rule*>& rules, std::string_view module) {
    if (s.prescanned) return;
    s.prescanned = true;
    std::vector<std::string> texts;
    std::vector<Pattern> parsed;
    std::set<std::string, std::less<>> seen;
    for (const auto* rule : rules) {
        for (const auto& [name, def] : rule->targets) {
            for (const auto& st : def.strategies) {
                if (st.kind != Strategy::Kind::Pattern || !seen.insert(st.text).second) continue;
                if (auto p = detail::parsePattern(st.text)) {
                    texts.push_back(st.text);
                    parsed.push_back(std::move(*p));
                }
            }
        }
    }
    if (parsed.empty()) return;
    const auto ranges = rangesOf(module);
    std::vector<const Pattern*> pointers;
    pointers.reserve(parsed.size());
    for (const auto& p : parsed) pointers.push_back(&p);
    const auto start = std::chrono::steady_clock::now();
    const auto results = detail::scanMany(pointers, ranges, backend::codeAlignment());
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    std::size_t bytes = 0;
    for (const auto& [b, e] : ranges) bytes += e - b;
    for (std::size_t i = 0; i < texts.size(); ++i) s.patternCache.insert_or_assign(texts[i], results[i]);
    coreLog().info("Scanned {} patterns over {} MiB of {} in {} ms", parsed.size(), bytes >> 20, module, ms);
}

ScanResult scanPatternLocked(ResolverState& s, const std::string& text, std::string_view module, std::string* error) {
    if (const auto it = s.patternCache.find(text); it != s.patternCache.end()) return it->second;
    const auto pattern = detail::parsePattern(text, error);
    if (!pattern) return {};
    const Pattern* one[] = {&*pattern};
    const auto ranges = rangesOf(module);
    const auto result = detail::scanMany(one, ranges, backend::codeAlignment()).front();
    s.patternCache.insert_or_assign(text, result);
    return result;
}

void logResolution(const hook::Resolution& r, std::string_view module) {
    if (r.address != 0) {
        const auto& winner = r.attempts.back();
        coreLog().info("Resolved {} -> {} via {} {} (rule '{}')", r.target, where(module, r.address), winner.strategy,
                       winner.strategy == "pattern" ? std::string("#") + std::to_string(r.attempts.size())
                                                    : winner.detail,
                       winner.rule);
        return;
    }
    coreLog().warn("Target {} unavailable: {}", r.target, r.error);
    for (const auto& a : r.attempts) {
        coreLog().warn("  tried [{}] {} {} -> {}", a.rule, a.strategy, a.detail, a.result);
    }
}

hook::Resolution resolveLocked(ResolverState& s, std::string_view target) {
    if (const auto it = s.cache.find(target); it != s.cache.end()) return it->second;

    hook::Resolution res;
    res.target = std::string(target);
    const std::string module = gameModuleLocked(s);
    if (s.table.empty()) {
        res.error = "signature table is empty";
        return res;
    }
    if (!backend::moduleLoaded(module)) {
        res.error = module + " is not loaded yet";
        return res;  // not cached: retried once the game is loaded
    }

    const std::string version = gameVersion();
    const auto rules = s.table.rulesFor(version);
    prescanLocked(s, rules, module);
    const auto ranges = rangesOf(module);

    // `trusted` = the rule's version range covers the running game. Rules for
    // other versions are only consulted for self-validating strategies
    // (a unique pattern match or an exported symbol), never for vtable slots,
    // whose numbering shifts between versions.
    bool defined = false;
    const auto tryRule = [&](const detail::Rule& rule, bool trusted) {
        const auto it = rule.targets.find(target);
        if (it == rule.targets.end()) return false;
        defined = true;
        if (res.native.empty()) res.native = it->second.native;
        for (const auto& st : it->second.strategies) {
            if (!trusted && st.kind == Strategy::Kind::Vtable) continue;
            hook::Attempt a;
            a.rule = rule.name.empty() ? rule.source : rule.name;
            if (!trusted) a.rule += " (other version)";
            a.strategy = kindName(st.kind);
            switch (st.kind) {
                case Strategy::Kind::Pattern: {
                    a.detail = st.offset == 0 ? st.text : fmt::format("{} {:+#x}", st.text, st.offset);
                    std::string error;
                    const auto r = scanPatternLocked(s, st.text, module, &error);
                    if (!error.empty()) {
                        a.result = "invalid pattern: " + error;
                    } else {
                        a.result = describeScan(r);
                        if (r.matches == 1) a.address = r.first + st.offset;
                    }
                    break;
                }
                case Strategy::Kind::Vtable: {
                    a.detail = fmt::format("{}[{}]", st.text, st.slot);
                    const auto address = backend::resolveVtableSlot(module, st.text, st.slot);
                    if (address == 0) {
                        a.result = "not found";
                    } else if (!inRanges(address, ranges)) {
                        a.result = fmt::format("slot points outside code ({:#x})", address);
                    } else {
                        a.address = address;
                        a.result = "ok";
                    }
                    break;
                }
                case Strategy::Kind::Symbol: {
                    a.detail = st.text;
                    a.address = backend::resolveSymbol(module, st.text);
                    a.result = a.address ? "ok" : "not exported";
                    break;
                }
            }
            if (a.address != 0) a.detail += " @" + where(module, a.address);
            const bool ok = a.address != 0;
            res.attempts.push_back(std::move(a));
            if (ok) {
                res.address = res.attempts.back().address;
                return true;
            }
        }
        return false;
    };

    for (const auto* rule : rules) {
        if (tryRule(*rule, true)) break;
    }
    if (res.address == 0) {
        for (const auto& rule : s.table.rules()) {
            if (SignatureTable::matches(rule, version)) continue;
            if (tryRule(rule, false)) {
                coreLog().warn("{} resolved through a rule for another game version ('{}'); please add a rule for {}",
                               target, rule.name, version.empty() ? "this version" : version);
                break;
            }
        }
    }

    if (!defined) {
        res.error = "no signature rule defines this target";
    } else if (res.address == 0) {
        res.error = fmt::format("all {} strategies failed (game version '{}')", res.attempts.size(),
                                version.empty() ? "unknown" : version);
    }
    logResolution(res, module);
    s.cache.insert_or_assign(res.target, res);
    return res;
}

}  // namespace

namespace hook {

HookId hook(std::string_view target, void* detour, void** original, Priority priority) {
    if (!detour || !original) {
        coreLog().error("hook({}): detour and original must not be null", target);
        return 0;
    }
    std::uintptr_t address = 0;
    {
        auto& s = resolver();
        std::lock_guard lock(s.mutex);
        const auto res = resolveLocked(s, target);
        if (res.address == 0) {
            if (!res.error.empty() && res.attempts.empty()) {
                coreLog().warn("hook({}) skipped: {}", target, res.error);
            }
            return 0;
        }
        address = res.address;
    }
    return hookAddress(address, detour, original, priority, target);
}

HookId hookAddress(std::uintptr_t address, void* detour, void** original, Priority priority, std::string_view tag) {
    if (address == 0 || !detour || !original) return 0;
    auto& m = modifications();
    std::lock_guard lock(m.mutex);
    if (!backend::installHook(address, detour, original, static_cast<int>(priority))) {
        coreLog().error("hook({}) at {:#x} failed in the backend", tag.empty() ? "<address>" : tag, address);
        return 0;
    }
    const HookId id = m.nextHook++;
    m.hooks.emplace(id, HookRecord{address, detour, std::string(tag)});
    coreLog().debug("hook #{} installed: {} at {:#x}", id, tag, address);
    return id;
}

bool unhook(HookId id) {
    auto& m = modifications();
    std::lock_guard lock(m.mutex);
    const auto it = m.hooks.find(id);
    if (it == m.hooks.end()) return false;
    const bool ok = backend::removeHook(it->second.address, it->second.detour);
    if (!ok) coreLog().warn("unhook #{} ({}) failed in the backend", id, it->second.tag);
    m.hooks.erase(it);
    return ok;
}

std::uintptr_t resolveSignature(std::string_view pattern, std::string_view module) {
    std::string error;
    const auto parsed = detail::parsePattern(pattern, &error);
    if (!parsed) {
        coreLog().warn("resolveSignature: invalid pattern '{}': {}", pattern, error);
        return 0;
    }
    std::string moduleName;
    {
        auto& s = resolver();
        std::lock_guard lock(s.mutex);
        moduleName = module.empty() ? gameModuleLocked(s) : std::string(module);
    }
    if (!backend::moduleLoaded(moduleName)) return 0;
    const Pattern* one[] = {&*parsed};
    const auto ranges = rangesOf(moduleName);
    const auto r = detail::scanMany(one, ranges, backend::codeAlignment()).front();
    if (r.matches != 1) {
        coreLog().debug("resolveSignature '{}' in {}: {}", pattern, moduleName, describeScan(r));
        return 0;
    }
    return r.first;
}

std::uintptr_t resolveTarget(std::string_view target) {
    auto& s = resolver();
    std::lock_guard lock(s.mutex);
    return resolveLocked(s, target).address;
}

Resolution describeTarget(std::string_view target) {
    auto& s = resolver();
    std::lock_guard lock(s.mutex);
    return resolveLocked(s, target);
}

std::vector<std::string> knownTargets() {
    auto& s = resolver();
    std::lock_guard lock(s.mutex);
    return s.table.targetNames();
}

std::optional<std::ptrdiff_t> fieldOffset(std::string_view name) {
    const std::string version = gameVersion();
    auto& s = resolver();
    std::lock_guard lock(s.mutex);
    for (const auto* rule : s.table.rulesFor(version)) {
        if (const auto it = rule->fields.find(name); it != rule->fields.end()) return it->second;
    }
    return std::nullopt;
}

PatchId patchBytes(std::uintptr_t address, std::span<const std::uint8_t> bytes) {
    if (address == 0 || bytes.empty()) return 0;
    auto& m = modifications();
    std::lock_guard lock(m.mutex);
    const auto handle = backend::applyPatch(address, bytes);
    if (handle == 0) {
        coreLog().error("patchBytes at {:#x} ({} bytes) failed", address, bytes.size());
        return 0;
    }
    const PatchId id = m.nextPatch++;
    m.patches.emplace(id, PatchRecord{address, handle});
    return id;
}

bool revertPatch(PatchId id) {
    auto& m = modifications();
    std::lock_guard lock(m.mutex);
    const auto it = m.patches.find(id);
    if (it == m.patches.end()) return false;
    const bool ok = backend::revertPatch(it->second.handle);
    m.patches.erase(it);
    return ok;
}

bool gameReady() {
    std::string module;
    {
        auto& s = resolver();
        std::lock_guard lock(s.mutex);
        module = gameModuleLocked(s);
    }
    return backend::moduleLoaded(module);
}

}  // namespace hook

namespace detail {

void initSignatureTable() {
    auto& s = resolver();
    std::lock_guard lock(s.mutex);
    s.table.clear();
    s.cache.clear();
    s.patternCache.clear();
    s.prescanned = false;

    std::string error;
    if (!s.table.addDocument(embeddedSignatures(), "embedded", false, &error)) {
        coreLog().error("embedded signature table is invalid: {}", error);
    }
    const auto dir = paths::configDir();
    if (!dir.empty()) {
        const auto file = dir / "signatures.json";
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) {
            std::string readError;
            if (const auto json = config::readJsonFile(file, &readError)) {
                if (s.table.addDocument(json->dump(), file.string(), true, &error)) {
                    coreLog().info("Signature override loaded from {}", file.string());
                } else {
                    coreLog().error("Signature override {} rejected: {}", file.string(), error);
                }
            } else {
                coreLog().error("Signature override {} unreadable: {}", file.string(), readError);
            }
        }
    }
    coreLog().info("Signature table: {} targets for {}", s.table.targetNames().size(), backend::platformKey());
}

void removeAllHooks() {
    auto& m = modifications();
    std::lock_guard lock(m.mutex);
    for (auto it = m.hooks.rbegin(); it != m.hooks.rend(); ++it) {
        backend::removeHook(it->second.address, it->second.detour);
    }
    m.hooks.clear();
}

void revertAllPatches() {
    auto& m = modifications();
    std::lock_guard lock(m.mutex);
    for (auto it = m.patches.rbegin(); it != m.patches.rend(); ++it) backend::revertPatch(it->second.handle);
    m.patches.clear();
}

}  // namespace detail
}  // namespace core
