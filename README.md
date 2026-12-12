# AkiCore

**English** | [简体中文](README.zh-CN.md)

A lightweight, cross-platform native modding framework for Minecraft Bedrock Edition.

Gameplay mods are written against one header-only API in `include/core/`. They never touch Preloader, LeviLamina or raw addresses: AkiCore resolves version-specific signatures from a central table and exposes the game through events, semantic hook targets, config, logging and paths.

| Platform | Host | Status |
|----------|------|--------|
| Android arm64 | [Preloader](https://github.com/LiteLDev/preloader-android) mods loaded by LeviLauncher | Working, verified on Minecraft 1.26.66.1 |
| Windows x64 | [LeviLamina](https://github.com/LiteLDev/LeviLamina) | Same headers; every backend function is a stub that returns false / empty / `NotSupported` (phase 2) |

## Features

- **Lifecycle**: `load` / `enable` / `disable` / `unload`, mapped onto Preloader's `PLGetModRegistration` and LeviLamina's native mod lifecycle. On `disable`, AkiCore removes every listener, hook and patch the mod left behind.
- **Event bus**: `publish<T>`, `subscribe<T>(callback, priority)`, `unsubscribe(id)`, cancellable events. Game events (`ItemUseEvent`, `ItemRegisteredEvent`) install their hooks on the first subscription.
- **Hooks and signatures**: `hook("OnItemUse", detour, &original)`, `unhook`, `resolveSignature(pattern)`, `patchBytes`. Mods name semantic targets; the signature table maps them to addresses per game version and logs every strategy it tried when a target is missing. A missing target returns 0 and never crashes the game.
- **Config**: JSON files merged with defaults (Preloader `ConfigFile` semantics), atomic writes, same format on both platforms.
- **Logging**: `info` / `warn` / `error`, forwarded to `pl::log::Logger` on Android and to LeviLamina's logger on Windows.
- **Paths**: config, data and resource directories of the mod.
- **Network seam**: `sendPacket` / `onPacket` with a final shape; currently returns `NotSupported`.

## Repository layout

```
include/core/          Public API (the only thing a gameplay mod includes)
  Core.hpp               Umbrella header; CORE_REGISTER_MOD(Class)
  Mod.hpp                Lifecycle
  Event.hpp Events.hpp   Event bus and game events
  Hook.hpp               hook / unhook / resolveSignature / resolveTarget / patchBytes / fieldOffset
  Config.hpp Log.hpp Paths.hpp Network.hpp Items.hpp Platform.hpp Status.hpp
src/common/            Platform-independent code: event bus, config, signature table, pattern scanner, hook registry, runtime
src/common/Backend.hpp Backend contract implemented once per platform
src/platform/android/  Preloader entry, pl::memory binding, game event sources, version detection
src/platform/windows/  Stub backend and an (unverified) LeviLamina entry skeleton
data/signatures/       Central signature tables, embedded at build time
examples/item_demo/    Phase-1 demo mod: a custom item from a behavior/resource pack plus ItemDemo.cpp
tests/                 core_tests (unit tests on the stub backend) and core_sigcheck (offline signature check)
scripts/fetch_deps.ps1 Downloads fmt, nlohmann/json and the preloader-android headers
docs/                  Design notes, risks and fallbacks
```

## Building

Requirements: CMake 3.24+, Ninja, Android NDK r30 (clang 21, C++20).

```powershell
./scripts/fetch_deps.ps1
```

If GitHub is not reachable directly, pass a proxy:

```powershell
./scripts/fetch_deps.ps1 -Proxy http://127.0.0.1:7890
```

```powershell
$env:ANDROID_NDK_HOME = 'C:\path\to\android-ndk-r30'
```

```powershell
cmake --preset android-arm64
```

```powershell
cmake --build --preset android-arm64
```

Outputs in `build/android-arm64/`:

- `libbedrock_core.a`: the static library a mod links (Android backend).
- `mods/CoreItemDemo/` and `mods/CoreItemDemo.zip`: the stripped demo mod (`libcoreitemdemo.so`, `manifest.json`, `resources/`).
- `tests/core_tests` and `tests/core_sigcheck`: test programs to run on the device.

The `windows-stub` preset builds the stub backend with a Windows toolchain. The Android build also produces `bedrock_core_stub`, which the unit tests link.

## Writing a mod

```cmake
core_add_mod(mymod
    ID MyMod NAME "My Mod" VERSION 1.0.0 AUTHOR "me"
    SOURCES MyMod.cpp
    RESOURCES packs                 # optional: behavior/resource packs shipped with the mod
    MINECRAFT_VERSIONS 1.26.66.1)
```

```cpp
#include <core/Core.hpp>

class MyMod final : public core::Mod {
    bool enable() override {
        mUse = core::ListenerHandle(core::subscribe<core::ItemUseEvent>([](core::ItemUseEvent& e) {
            core::log().info("Item used: {}, player: {}", e.itemId, e.playerName);
        }));
        return true;
    }
    bool disable() override { mUse.reset(); return true; }
    core::ListenerHandle mUse;
};
CORE_REGISTER_MOD(MyMod)
```

In a local world, the client (`LocalPlayer`) and the integrated server (`ServerPlayer`) both run `GameMode::useItem`, so one use publishes two events. Use `ItemUseEvent::side` to tell them apart.

## Installing on LeviLauncher (Android)

1. Copy `build/android-arm64/mods/CoreItemDemo/` into `/sdcard/Android/media/org.levimc.launcher/minecraft/com.mojang.minecraftpe/mods/` and enable it on the launcher's mod page, or import `CoreItemDemo.zip`.
2. Copy `resources/behavior_pack` and `resources/resource_pack` into the game's `development_behavior_packs` and `development_resource_packs`, then enable both packs in the world settings.
3. Watch the log: `adb logcat -s CoreItemDemo CoreItemDemo/Core`.

The demo wand uses `use_duration 1.0`, so it is a hold-to-use item: holding the screen fires `ItemUseEvent` once per second, while a short tap in the air may not use it at all.

## Signature table

`data/signatures/android-arm64.json` is the only place that knows addresses. Each rule covers a version range, and each target lists strategies that are tried in order:

```json
"OnItemUse": {
  "native": "GameMode::useItem(ItemStack&) -> bool",
  "strategies": [
    { "pattern": "FD 7B BC A9 ? ? ? A9 ..." },
    { "vtable": "8GameMode", "slot": 12 },
    { "symbol": "_ZN8GameMode7useItemER9ItemStack" }
  ]
}
```

- A pattern that matches more than once counts as missing. Every attempt is logged.
- To fix a target without rebuilding, put a file in the same format at `<configDir>/signatures.json`. Its rules take precedence over the embedded ones.
- In `<configDir>/core.json`, `"gameVersion"` forces a version and `"debugLog": true` enables debug logging.
- After a game update, run `core_sigcheck <libminecraftpe.so> <version>`. It reports UNIQUE / MISSING / AMBIGUOUS for every target.

## Testing

```powershell
adb push build/android-arm64/tests/core_tests /data/local/tmp/
```

```powershell
adb shell "chmod 755 /data/local/tmp/core_tests && cd /data/local/tmp && ./core_tests"
```

## Design notes

[docs/DESIGN.md](docs/DESIGN.md) covers the layering, the lifecycle mapping, signature resolution, the game memory conventions, and the three highest risks with their fallbacks.

## Acknowledgements

- [LiteLDev/preloader-android](https://github.com/LiteLDev/preloader-android) and [LiteLDev/LeviLamina](https://github.com/LiteLDev/LeviLamina): host APIs.
- [LiteLDev/Arke](https://github.com/LiteLDev/Arke): layering reference.
- [QYCottage/BedrockTools](https://github.com/QYCottage/BedrockTools): signature references.
- [fmt](https://github.com/fmtlib/fmt) and [nlohmann/json](https://github.com/nlohmann/json), downloaded by `scripts/fetch_deps.ps1` under their own licenses.

## License

[MIT](LICENSE)
