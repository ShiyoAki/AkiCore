# AkiCore design notes

**English** | [简体中文](DESIGN.zh-CN.md)

## Layering

```
Gameplay mod (includes only include/core/*.hpp)
        │  core::Mod lifecycle, subscribe/publish, hook("semantic name"), config, log, paths, net
────────┼──────────────────────────────────────────────────────────
src/common      event bus, config, signature table + pattern scanner, hook/patch registry, Runtime (lifecycle)
        │  reaches the platform only through src/common/Backend.hpp
────────┼──────────────────────────────────────────────────────────
src/platform/android   Preloader entry (PLGetModRegistration), pl::memory (bound with dlsym), pl::log,
                       dl_iterate_phdr, JNI version detection, game event sources
src/platform/windows   stubs for the same contract (phase 2: LL_REGISTER_MOD, ll::memory, ll::io::Logger)
```

The layering follows Arke: the entry adapter only translates the host's lifecycle into `core::detail::Runtime`. The mod object is created during `load`, so member initializers can already use `paths::configDir()`.

## Lifecycle

| Core        | Preloader (ModRegistration) | LeviLamina (NativeMod) |
|-------------|-----------------------------|------------------------|
| `load()`    | `load(void*, ModContext&)`  | `load()`               |
| `enable()`  | `enable`                    | `enable()`             |
| `disable()` | `disable`                   | `disable()`            |
| `unload()`  | `unload`                    | `unload()` (destructor) |

`Runtime::load` reads `core.json`, loads the signature table, initializes the backend and then calls the mod's `load()`; an exception there is caught and turned into a failure. After the mod's `disable()`, `disable` shuts down the event sources, clears all listeners, removes the mod's hooks and reverts its patches, so a mod that forgets to clean up leaves no detours behind.

## Events

- Each event type has a copy-on-write listener list. `publish` calls the callbacks without holding a lock, so callbacks may subscribe or unsubscribe.
- Listeners with the same priority run in subscription order. A cancelled event is not passed to later listeners unless they set `receiveCancelled`.
- An exception thrown by a callback is logged and never reaches game frames.
- Game events are installed on demand: AkiCore hooks `OnItemUse` only when the first `ItemUseEvent` listener subscribes. If the target cannot be resolved, subscribing still succeeds, the event never fires, and the reason is logged.
- `ItemUseEvent::side`: in a local world the client (`LocalPlayer`) and the integrated server (`ServerPlayer`) both run `GameMode::useItem`, so one use publishes two events. AkiCore tells them apart by the RTTI class name of the player object. The demo mod logs only the client event and cancels on both sides.
- `ItemUseEvent` fires only when the game actually calls `GameMode::useItem`, which depends on the game's input handling and the item's components. The demo wand has `use_duration 1.0`, which makes it a hold-to-use item: while the screen is held the game calls `useItem` once per second (1.00 s measured on 1.26.66.1), and a short tap in the air may not call it at all. The item has no use effect, so `useItem` returns 0 and the hand does not move.
- Exceptions inside detours never reach the game; the first 5 are logged at error level.

## Signatures and offsets

- Address knowledge lives only in `data/signatures/<platform>.json`, which is embedded at build time. `<configDir>/signatures.json` can add or override rules at run time.
- Rules carry a version range, compared component by component. Resolution order: patterns, then vtable slots (the result must lie in an executable segment), then symbols, all from the rules for the running version. If those fail, patterns and symbols from other versions' rules are tried and the log marks the result "(other version)".
- All patterns are prescanned in one pass (indexed by their first exact 4-byte word; about 0.2 s for 310 MiB) and the results are cached.
- Field offsets such as `GameMode::mPlayer` live in the same rule's `fields`, so they are maintained together with the version.
- Phase-1 results on 1.26.66.1:

| Target | Address (libminecraftpe.so+) | Strategy |
|--------|------------------------------|----------|
| OnItemUse (GameMode::useItem) | 0x100a0c94 | pattern #1, vtable 8GameMode[12] as fallback |
| OnBlockInteract (GameMode::useItemOn) | 0x1009fe48 | pattern #1, vtable [14] as fallback |
| OnItemRegister (Item::Item) | 0x107908e8 | pattern #1 |
| Actor::getNameTag | 0xfda0e34 | pattern #1/#2 |

On this version the BedrockTools getNameTag pattern matches 0xfda5bb4. That function is a wrapper that calls getNameTag, discards the result and returns a different field, which is empty for players. AkiCore's table points at the function that actually reads SynchedActorData item 4 (NAME).

That function does not return a 24-byte `std::string`. It returns a 0x38-byte object: a `std::string` at +0, a `std::optional<std::string>` at +0x18 and its engaged flag at +0x30. Receiving it into 24 bytes let the game write past AkiCore's stack frame, and `-fstack-protector` aborted the process (observed on 1.26.66.1). AkiCore now receives every object returned through x8 in a 256-byte `ResultBuffer`, and the result layout is described by the `NameTagResult::*` fields of the signature table. If a layout does not fit the buffer, AkiCore disables player names instead of calling the function.

## Game memory conventions

- The game ships its own `operator new/delete` (it exports `_Znwm` / `_ZdlPv`). Objects returned by the game are received in a 256-byte `ResultBuffer` (x8 sret), and long strings inside them are freed with the game's `_ZdlPv`, never with the mod's own libc++.
- Mods use `c++_static` and `-fvisibility=hidden`, and `--exclude-libs` is applied only to the libc++ archives. Several mods are loaded with RTLD_GLOBAL, so this keeps them from interposing each other's symbols while still exporting `PLGetModRegistration`.
- Game objects are always read through `safeRead` (process_vm_readv, falling back to a pipe write). A bad pointer yields "cannot read" instead of a crash.

## Three highest risks and their fallbacks

### 1. Signatures and field offsets drift between game versions

Any game update can make a pattern miss or, worse, match a different function with the same shape (this happened with getNameTag on 1.26.66.1). A wrong match is more dangerous than a miss because the detour's argument layout no longer fits.

Fallbacks:
- Every target has several strategies (exact pattern, loose pattern, vtable slot, symbol). A pattern with more than one match counts as missing; AkiCore never picks one.
- Rules outside the version range are used only for patterns and symbols, and the log says so. Vtable slots and field offsets are never guessed across versions.
- When resolution fails, `hook` returns 0, the event silently never fires, the log lists every strategy tried, and the game keeps running.
- The `signatures.json` override lets users fix a target without rebuilding, and `core_sigcheck` checks a new `libminecraftpe.so` offline before release.
- Before calling a game function, AkiCore checks that the object's vtable lies in the game module, so a wrong pointer is never passed in.
- Game functions that return objects through x8 are always given a buffer much larger than the result, with the result size recorded in the signature table. If the return type grows, AkiCore reads a wrong field instead of corrupting its own stack.

### 2. Game event hooks: calling conventions, load timing, conflicts with other mods

A detour's signature must match the native function exactly. Hooks can only be installed after the game library is mapped. Other mods such as Arke may already inline-hook the same function. Item identity relies on a map built in the item constructor (Item* to id), which stays empty if the mod loads after items are registered.

Fallbacks:
- The native signature is recorded in the `native` field of the signature table and reviewed together with the detour. Only a few verified fields are relied on.
- All hooks go through `pl::memory::hook` (chained, with priorities) instead of patching instructions directly, so AkiCore coexists with other Preloader mods.
- If the game library is already loaded, hooks are installed at once. Otherwise AkiCore hooks dlopen / android_dlopen_ext and also polls every 50 ms for up to 15 minutes.
- If the item id is unknown, AkiCore falls back to the numeric `Item::mId`. If the name is unavailable, `playerName` is empty and the callback still receives the event.
- Exceptions inside detours are always caught and never reach game frames. A cancelled event returns 0 without calling the trampoline, so mods hooked after AkiCore in the chain do not see that call either; cancel only when the use really must be blocked.

### 3. Host and ABI coupling (Preloader API, libc++, launcher behavior)

Preloader's C++ API is exported under mangled names, so a signature change breaks dlsym. `ModContext` is a header-only layout that can change between commits. LeviLauncher copies mods into a cache directory before loading them, and resource packs must be enabled by hand.

Fallbacks:
- The headers are pinned to one commit (cc08b40a) and `libpreloader.so` is not linked. Functions are bound with dlsym at run time; each missing symbol is logged and makes only the matching feature fail, not the whole load.
- Mods bundle a static libc++ and do not depend on the game's or launcher's `libc++_shared`.
- Content comes from behavior and resource packs. AkiCore only reads `items/*.json` to compare declared items and does not depend on whether the launcher applies the packs automatically.
- The Windows interface shape is final and every stub returns false or empty, so phase 2 replaces only `src/platform/windows`.
