# AkiCore

[English](README.md) | **简体中文**

专为 Minecraft 基岩版打造的轻量级跨平台原生模组开发框架。

业务 Mod 只依赖 `include/core/` 里的一套头文件，不接触 Preloader、LeviLamina 或任何地址。AkiCore 从集中维护的签名表里解析各版本的特征码，再通过事件、语义 hook 目标、配置、日志和路径把游戏能力暴露给 Mod。

| 平台 | 宿主 | 状态 |
|------|------|------|
| Android arm64 | [Preloader](https://github.com/LiteLDev/preloader-android)，由 LeviLauncher 加载 | 可用，已在 Minecraft 1.26.66.1 上验证 |
| Windows x64 | [LeviLamina](https://github.com/LiteLDev/LeviLamina) | 头文件相同；后端函数全部是返回 false / 空 / `NotSupported` 的桩（第二阶段） |

## 功能

- **生命周期**：`load` / `enable` / `disable` / `unload`，对应 Preloader 的 `PLGetModRegistration` 和 LeviLamina 的原生 Mod 生命周期。`disable` 时 AkiCore 自动移除该 Mod 留下的所有监听、hook 和补丁。
- **事件总线**：`publish<T>`、`subscribe<T>(回调, 优先级)`、`unsubscribe(id)`，支持可取消事件。游戏事件（`ItemUseEvent`、`ItemRegisteredEvent`）在第一次被订阅时才安装对应的 hook。
- **Hook 与签名**：`hook("OnItemUse", detour, &original)`、`unhook`、`resolveSignature(pattern)`、`patchBytes`。Mod 只写语义名，签名表按游戏版本映射到地址；找不到目标时日志会列出尝试过的每种策略，hook 返回 0，游戏不会崩溃。
- **配置**：JSON 文件与默认值合并（Preloader `ConfigFile` 语义），原子写入，两个平台格式相同。
- **日志**：`info` / `warn` / `error`，Android 上转发到 `pl::log::Logger`，Windows 上转发到 LeviLamina 的 logger。
- **路径**：Mod 的配置、数据、资源目录。
- **网络接缝**：`sendPacket` / `onPacket`，接口形状已固定，目前返回 `NotSupported`。

## 目录结构

```
include/core/          公共 API（业务 Mod 只包含这里）
  Core.hpp               总入口；CORE_REGISTER_MOD(Class)
  Mod.hpp                生命周期
  Event.hpp Events.hpp   事件总线和游戏事件
  Hook.hpp               hook / unhook / resolveSignature / resolveTarget / patchBytes / fieldOffset
  Config.hpp Log.hpp Paths.hpp Network.hpp Items.hpp Platform.hpp Status.hpp
src/common/            与平台无关的实现：事件总线、配置、签名表、特征码扫描、hook 登记、生命周期编排
src/common/Backend.hpp 后端契约，每个平台实现一份
src/platform/android/  Preloader 入口、pl::memory 绑定、游戏事件源、版本检测
src/platform/windows/  桩后端，以及未验证的 LeviLamina 入口骨架
data/signatures/       集中签名表，构建时嵌入
examples/item_demo/    第一阶段示例 Mod：行为包/资源包里的自定义物品 + ItemDemo.cpp
tests/                 core_tests（基于桩后端的单元测试）和 core_sigcheck（离线检查签名表）
scripts/fetch_deps.ps1 下载 fmt、nlohmann/json 和 preloader-android 头文件
docs/                  设计说明、风险与兜底
```

## 构建

依赖：CMake 3.24+、Ninja、Android NDK r30（clang 21，C++20）。

```powershell
./scripts/fetch_deps.ps1
```

无法直连 GitHub 时可以指定代理：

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

`build/android-arm64/` 下的产物：

- `libbedrock_core.a`：业务 Mod 链接的静态库（Android 后端）。
- `mods/CoreItemDemo/`、`mods/CoreItemDemo.zip`：已 strip 的示例 Mod（`libcoreitemdemo.so`、`manifest.json`、`resources/`）。
- `tests/core_tests`、`tests/core_sigcheck`：在设备上运行的测试程序。

`windows-stub` 预设用 Windows 工具链构建桩后端。Android 构建也会生成 `bedrock_core_stub`，单元测试链接的就是它。

## 写一个业务 Mod

```cmake
core_add_mod(mymod
    ID MyMod NAME "My Mod" VERSION 1.0.0 AUTHOR "me"
    SOURCES MyMod.cpp
    RESOURCES packs                 # 可选：随 Mod 发布的行为包/资源包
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

本地世界里客户端（`LocalPlayer`）和内置服务端（`ServerPlayer`）都会执行 `GameMode::useItem`，所以一次使用会发布两次事件，可以用 `ItemUseEvent::side` 区分。

## 安装到 LeviLauncher（Android）

1. 把 `build/android-arm64/mods/CoreItemDemo/` 复制到 `/sdcard/Android/media/org.levimc.launcher/minecraft/com.mojang.minecraftpe/mods/`，在启动器的模组页启用；也可以直接导入 `CoreItemDemo.zip`。
2. 把 `resources/behavior_pack` 和 `resources/resource_pack` 分别复制到游戏的 `development_behavior_packs` 和 `development_resource_packs`，在世界设置里启用这两个包。
3. 查看日志：`adb logcat -s CoreItemDemo CoreItemDemo/Core`。

示例魔杖带 `use_duration 1.0`，是“按住使用”的物品：按住屏幕时每秒触发一次 `ItemUseEvent`，在空中轻点不一定算作使用。

## 签名表

`data/signatures/android-arm64.json` 是唯一存放地址知识的地方。每条规则覆盖一个版本区间，每个目标按顺序尝试多种策略：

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

- 特征码匹配到多处时按“未找到”处理，每次尝试都会写进日志。
- 不重新编译也能修复：把同格式的文件放到 `<configDir>/signatures.json`，其中的规则优先于内置规则。
- `<configDir>/core.json` 里，`"gameVersion"` 可强制指定版本，`"debugLog": true` 打开调试日志。
- 游戏更新后先运行 `core_sigcheck <libminecraftpe.so> <版本>`，它会对每个目标报告 UNIQUE / MISSING / AMBIGUOUS。

## 测试

```powershell
adb push build/android-arm64/tests/core_tests /data/local/tmp/
```

```powershell
adb shell "chmod 755 /data/local/tmp/core_tests && cd /data/local/tmp && ./core_tests"
```

## 设计说明

[docs/DESIGN.zh-CN.md](docs/DESIGN.zh-CN.md) 介绍分层、生命周期对照、签名解析、游戏内存约定，以及三个最高风险和各自的兜底。

## 致谢

- [LiteLDev/preloader-android](https://github.com/LiteLDev/preloader-android)、[LiteLDev/LeviLamina](https://github.com/LiteLDev/LeviLamina)：宿主 API。
- [LiteLDev/Arke](https://github.com/LiteLDev/Arke)：分层参考。
- [QYCottage/BedrockTools](https://github.com/QYCottage/BedrockTools)：特征码参考。
- [fmt](https://github.com/fmtlib/fmt)、[nlohmann/json](https://github.com/nlohmann/json)：由 `scripts/fetch_deps.ps1` 下载，遵循各自的许可证。

## 许可证

[MIT](LICENSE)
