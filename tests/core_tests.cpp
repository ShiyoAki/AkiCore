// Minimal self-contained test runner (no framework dependency).
//   core_tests [scratch-dir]

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include <core/Core.hpp>

#include "common/Internal.hpp"
#include "common/Pattern.hpp"
#include "common/Runtime.hpp"
#include "common/SignatureTable.hpp"

namespace fs = std::filesystem;

namespace {

int gFailures = 0;
int gChecks = 0;
fs::path gScratch;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++gChecks;                                                               \
        if (!(cond)) {                                                           \
            ++gFailures;                                                         \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                        \
    } while (0)

struct TestCase {
    const char* name;
    void (*fn)();
};
std::vector<TestCase>& tests() {
    static std::vector<TestCase> list;
    return list;
}
struct Register {
    Register(const char* name, void (*fn)()) { tests().push_back({name, fn}); }
};
#define TEST(name)                                  \
    void test_##name();                             \
    const Register register_##name{#name, test_##name}; \
    void test_##name()

void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// ---- lifecycle probe -------------------------------------------------------------

struct Calls {
    int load = 0, enable = 0, disable = 0, unload = 0;
} gCalls;

class TestMod final : public core::Mod {
public:
    bool load() override { return ++gCalls.load > 0; }
    bool enable() override { return ++gCalls.enable > 0; }
    bool disable() override { return ++gCalls.disable > 0; }
    bool unload() override { return ++gCalls.unload > 0; }
};

struct TestEvent final : core::CancellableEvent {
    static constexpr std::string_view kEventName = "test:event";
    std::vector<std::string> trace;
};

struct PlainEvent final : core::Event {
    static constexpr std::string_view kEventName = "test:plain";
    int hits = 0;
};

}  // namespace

CORE_REGISTER_MOD(TestMod)

// ---- patterns ----------------------------------------------------------------------

TEST(pattern_parse) {
    std::string error;
    auto p = core::detail::parsePattern("FD 7B ? A9 ?? 0? ?F", &error);
    CHECK(p.has_value());
    CHECK(p->size() == 7);
    CHECK(p->mask[0] == 0xFF && p->mask[2] == 0x00 && p->mask[4] == 0x00);
    CHECK(p->mask[5] == 0xF0 && p->value[5] == 0x00);
    CHECK(p->mask[6] == 0x0F && p->value[6] == 0x0F);
    CHECK(p->anchor == 0);
    CHECK(core::detail::parsePattern("? ? 12")->anchor == 2);
    CHECK(!core::detail::parsePattern("FD XY", &error) && !error.empty());
    CHECK(!core::detail::parsePattern("? ?? ?", &error));
    CHECK(!core::detail::parsePattern("", &error));
    CHECK(!core::detail::parsePattern("ABC", &error));
}

TEST(pattern_scan) {
    alignas(4) std::uint8_t mem[64] = {};
    const std::uint8_t sig[] = {0xFD, 0x7B, 0xBC, 0xA9, 0x11, 0x22, 0x33, 0x44};
    std::memcpy(mem + 8, sig, sizeof(sig));
    const auto begin = reinterpret_cast<std::uintptr_t>(mem);
    const auto end = begin + sizeof(mem);
    auto p = *core::detail::parsePattern("FD 7B ? A9 11 22 3? 44");
    auto r = core::detail::scan(p, begin, end);
    CHECK(r.matches == 1 && r.first == begin + 8);

    std::memcpy(mem + 40, sig, sizeof(sig));
    r = core::detail::scan(p, begin, end);
    CHECK(r.matches == 2);  // ambiguous

    // Unaligned copy: found with alignment 1, ignored with alignment 4, both
    // through the word index (exact pattern) and the fallback (no exact word).
    std::memset(mem + 40, 0, sizeof(sig));
    std::memcpy(mem + 21, sig, sizeof(sig));
    auto exact = *core::detail::parsePattern("FD 7B BC A9 11 22 33 44");
    const std::pair<std::uintptr_t, std::uintptr_t> ranges[] = {{begin, end}};
    const core::detail::Pattern* both[] = {&exact, &p};
    const auto aligned = core::detail::scanMany(both, ranges, 4);
    CHECK(aligned[0].matches == 1 && aligned[0].first == begin + 8);
    CHECK(aligned[1].matches == 1 && aligned[1].first == begin + 8);
    const auto bytewise = core::detail::scanMany(both, ranges, 1);
    CHECK(bytewise[0].matches == 2 && bytewise[1].matches == 2);
    CHECK(core::detail::scan(p, begin, end).matches == 2);
    CHECK(core::detail::scanMany(both, ranges, 1, 1)[0].matches == 1);  // maxMatches cap
}

// ---- signature table ------------------------------------------------------------------

TEST(signature_versions) {
    using T = core::detail::SignatureTable;
    CHECK(T::compareVersions("1.26.66.1", "1.26.60") > 0);
    CHECK(T::compareVersions("1.26.66", "1.26.66.0") == 0);
    CHECK(T::compareVersions("1.26.7", "1.26.66") < 0);
    CHECK(T::compareVersions("1.26.66.01_RC0", "1.26.66.1") == 0);
}

TEST(signature_table) {
    core::detail::SignatureTable table;
    std::string error;
    const char* doc = R"json({
      "schema": 1, "module": "libgame.so",
      "rules": [
        {"name": "old", "min": "1.20", "max": "1.20.99",
         "targets": {"A": {"native": "a()", "strategies": [{"pattern": "AA BB"}]}}},
        {"name": "new", "min": "1.26.60", "max": "1.26.69.9999",
         "targets": {"A": {"strategies": [{"pattern": "CC DD", "offset": 4}, {"vtable": "4Item", "slot": 3},
                                           {"symbol": "_Z1av"}, {"bogus": 1}]}},
         "fields": {"X::y": 138}}
      ]})json";
    CHECK(table.addDocument(doc, "embedded", false, &error));
    CHECK(table.module() == "libgame.so");
    auto rules = table.rulesFor("1.26.66.1");
    CHECK(rules.size() == 1 && rules[0]->name == "new");
    const auto& a = rules[0]->targets.at("A");
    CHECK(a.strategies.size() == 3);  // the unknown strategy is ignored
    CHECK(a.strategies[0].offset == 4);
    CHECK(a.strategies[1].kind == core::detail::Strategy::Kind::Vtable && a.strategies[1].slot == 3);
    CHECK(rules[0]->fields.at("X::y") == 138);
    CHECK(table.rulesFor("").size() == 2);  // unknown version: every rule
    CHECK(table.rulesFor("1.21.0").empty());

    const char* override = R"({"schema": 1, "rules": [{"name": "user", "targets": {"B": {"strategies": [{"symbol": "b"}]}}}]})";
    CHECK(table.addDocument(override, "signatures.json", true, &error));
    rules = table.rulesFor("1.26.66.1");
    CHECK(rules.size() == 2 && rules[0]->name == "user");  // overrides come first
    CHECK(table.targetNames() == (std::vector<std::string>{"A", "B"}));

    CHECK(!table.addDocument(R"({"schema": 2, "rules": []})", "x", false, &error));
    CHECK(!table.addDocument("not json", "x", false, &error));
}

TEST(embedded_table) {
    // The stub build embeds windows-x64.json; it must at least parse.
    core::detail::SignatureTable table;
    std::string error;
    CHECK(table.addDocument(core::detail::embeddedSignatures(), "embedded", false, &error));
}

// ---- event bus ----------------------------------------------------------------------------

TEST(event_priority_and_cancel) {
    using core::EventPriority;
    std::vector<core::ListenerHandle> handles;
    handles.emplace_back(core::subscribe<TestEvent>([](TestEvent& e) { e.trace.push_back("low"); }, EventPriority::Low));
    handles.emplace_back(core::subscribe<TestEvent>([](TestEvent& e) { e.trace.push_back("normal1"); }));
    handles.emplace_back(core::subscribe<TestEvent>([](TestEvent& e) { e.trace.push_back("highest"); },
                                                    EventPriority::Highest));
    handles.emplace_back(core::subscribe<TestEvent>([](TestEvent& e) { e.trace.push_back("normal2"); }));
    CHECK(core::listenerCount(TestEvent::kEventName) == 4);

    TestEvent e;
    CHECK(core::publish(e));
    CHECK(e.trace == (std::vector<std::string>{"highest", "normal1", "normal2", "low"}));

    handles.emplace_back(core::subscribe<TestEvent>([](TestEvent& ev) { ev.cancel(); }, EventPriority::High));
    handles.emplace_back(core::subscribe<TestEvent>([](TestEvent& ev) { ev.trace.push_back("observer"); },
                                                    core::SubscribeOptions{EventPriority::Lowest, true}));
    TestEvent c;
    CHECK(!core::publish(c));
    CHECK(c.trace == (std::vector<std::string>{"highest", "observer"}));

    handles.clear();
    CHECK(core::listenerCount(TestEvent::kEventName) == 0);
    CHECK(!core::hasListeners<TestEvent>());
}

TEST(event_unsubscribe_and_exceptions) {
    PlainEvent e;
    core::ListenerId self = 0;
    self = core::subscribe<PlainEvent>([&](PlainEvent& ev) {
        ++ev.hits;
        CHECK(core::unsubscribe(self));  // from inside the callback
    });
    const auto thrower = core::subscribe<PlainEvent>([](PlainEvent&) { throw std::runtime_error("boom"); });
    const auto counter = core::subscribe<PlainEvent>([](PlainEvent& ev) { ++ev.hits; }, core::EventPriority::Lowest);
    CHECK(core::publish(e));  // not cancellable -> always true
    CHECK(e.hits == 2);       // the throwing listener did not stop dispatch
    CHECK(core::publish(e));
    CHECK(e.hits == 3);       // self-removed listener is gone
    CHECK(!core::unsubscribe(self));
    CHECK(core::unsubscribe(thrower) && core::unsubscribe(counter));
    CHECK(!core::unsubscribe(0));
    CHECK(core::subscribe<PlainEvent>(std::function<void(PlainEvent&)>{}) == 0);
}

// ---- config ----------------------------------------------------------------------------------

TEST(config_merge) {
    const auto path = gScratch / "config" / "merge.json";
    fs::remove(path);
    core::config::Json defaults{{"version", 2}, {"enabled", true}, {"radius", 4}, {"nested", {{"a", 1}}}};
    {
        core::config::ConfigFile file(defaults, path);
        CHECK(file.load());
        CHECK(fs::exists(path));  // created from defaults
        CHECK(file.get<int>("radius", 0) == 4);
    }
    // A user edit plus an old version and a missing key.
    writeFile(path, R"({"version": 1, "radius": 9, "nested": {"b": 2}, "extra": "kept"})");
    core::config::ConfigFile file(defaults, path);
    CHECK(file.load());
    CHECK(file.get<int>("radius", 0) == 9);               // user value wins
    CHECK(file.get<bool>("enabled", false));             // new default appears
    CHECK(file.get<int>("version", 0) == 2);             // version reset
    CHECK(file.get<int>("/nested/a", 0) == 1);           // deep merge (JSON pointer)
    CHECK(file.get<int>("/nested/b", 0) == 2);
    CHECK(file.get<std::string>("extra", "") == "kept"); // unknown keys survive
    CHECK(file.get<int>("missing", 7) == 7);
    CHECK(file.get<int>("enabled", 7) == 7);             // wrong type -> fallback
    const auto onDisk = core::config::readJsonFile(path);
    CHECK(onDisk && (*onDisk)["version"] == 2 && (*onDisk)["enabled"] == true);  // rewritten

    file.set("radius", 12);
    file.set("/nested/c", 3);
    CHECK(file.save());
    core::config::ConfigFile again(defaults, path);
    CHECK(again.load() && again.get<int>("radius", 0) == 12 && again.get<int>("/nested/c", 0) == 3);
}

TEST(config_corrupt_file) {
    const auto path = gScratch / "config" / "corrupt.json";
    writeFile(path, "{ not json");
    core::config::ConfigFile file(core::config::Json{{"version", 1}, {"x", 5}}, path);
    CHECK(file.load());
    CHECK(file.get<int>("x", 0) == 5);
    CHECK(core::config::readJsonFile(path).has_value());  // replaced with defaults
}

struct Typed {
    int version = 3;
    std::string name = "wand";
    int uses = 1;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Typed, version, name, uses)

TEST(config_typed) {
    const auto path = gScratch / "config" / "typed.json";
    writeFile(path, R"({"version": 3, "uses": 5})");
    core::config::TypedConfig<Typed> cfg(Typed{}, path);
    CHECK(cfg.load());
    CHECK(cfg.value().uses == 5 && cfg.value().name == "wand");
    cfg.value().name = "staff";
    CHECK(cfg.save());
    CHECK(readFile(path).find("staff") != std::string::npos);
}

// ---- items ------------------------------------------------------------------------------------

TEST(declared_items) {
    const auto bp = gScratch / "bp";
    fs::remove_all(bp);
    writeFile(bp / "items" / "a.json", R"({"minecraft:item": {"description": {"identifier": "demo:a"}}})");
    writeFile(bp / "items" / "sub" / "b.json",
              "// comment\n{\"minecraft:item\": {\"description\": {\"identifier\": \"demo:b\"}}}");
    writeFile(bp / "items" / "broken.json", "{");
    writeFile(bp / "items" / "notes.txt", "x");
    CHECK(core::items::declaredItems(bp.string()) == (std::vector<std::string>{"demo:a", "demo:b"}));
    CHECK(core::items::declaredItems((gScratch / "nope").string()).empty());
}

// ---- stub backend: every capability reports "not available" -----------------------------------

TEST(stub_backend) {
    CHECK(core::platformKey() == "windows-x64");
    CHECK(core::kPlatform == core::Platform::Windows);
    CHECK(core::gameVersion().empty());
    void* original = nullptr;
    int dummy = 0;
    CHECK(core::hook::hook("OnItemUse", &dummy, &original) == 0);
    CHECK(core::hook::hookAddress(0x1000, &dummy, &original) == 0);
    CHECK(!core::hook::unhook(1));
    CHECK(core::hook::resolveSignature("FD 7B ? A9") == 0);
    CHECK(core::hook::resolveTarget("OnItemUse") == 0);
    CHECK(!core::hook::describeTarget("OnItemUse").error.empty());
    CHECK(core::hook::knownTargets().empty());
    CHECK(!core::hook::fieldOffset("GameMode::mPlayer"));
    const std::uint8_t bytes[] = {0x1F, 0x20, 0x03, 0xD5};
    CHECK(core::hook::patchBytes(0x1000, bytes) == 0);
    CHECK(!core::hook::revertPatch(1));
    CHECK(!core::hook::gameReady());
    CHECK(!core::items::trackItemRegistry());
    CHECK(!core::net::supported());
    CHECK(core::net::sendPacket({}).code() == core::StatusCode::NotSupported);
    CHECK(core::net::onPacket(1, [](core::net::PacketEvent&) {}) == 0);
    CHECK(!core::net::removePacketListener(1));
}

// ---- lifecycle ----------------------------------------------------------------------------------

TEST(lifecycle) {
    auto& rt = core::detail::Runtime::get();
    core::detail::HostContext host;
    host.info = {"TestMod", "Test Mod", "tests", "1.0.0"};
    host.modDir = gScratch / "mod";
    host.configDir = host.modDir / "config";
    host.dataDir = host.modDir / "data";
    host.resourcesDir = host.modDir / "resources";
    fs::remove_all(host.modDir);

    CHECK(core::modState() == core::ModState::Unloaded);
    CHECK(!rt.enable());  // before load
    CHECK(rt.load(host));
    CHECK(gCalls.load == 1 && core::modState() == core::ModState::Loaded);
    CHECK(core::modInfo().name == "Test Mod");
    CHECK(core::paths::configDir() == host.configDir);
    CHECK(core::config::defaultPath() == host.configDir / "config.json");
    CHECK(fs::exists(host.configDir / "core.json"));
    CHECK(core::log().name() == "Test Mod");

    CHECK(rt.enable() && gCalls.enable == 1 && core::modState() == core::ModState::Enabled);
    core::subscribe<PlainEvent>([](PlainEvent&) {});
    CHECK(core::hasListeners<PlainEvent>());
    CHECK(rt.disable() && gCalls.disable == 1);
    CHECK(!core::hasListeners<PlainEvent>());  // Core drops the mod's listeners on disable
    CHECK(rt.enable() && gCalls.enable == 2);
    CHECK(rt.unload());
    CHECK(gCalls.disable == 2 && gCalls.unload == 1 && core::modState() == core::ModState::Unloaded);
}

int main(int argc, char** argv) {
    gScratch = argc > 1 ? fs::path(argv[1]) : fs::current_path() / "core_tests_tmp";
    fs::create_directories(gScratch);
    for (const auto& t : tests()) {
        const int before = gFailures;
        t.fn();
        std::printf("%s %s\n", gFailures == before ? "[ OK ]" : "[FAIL]", t.name);
    }
    std::printf("%d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
