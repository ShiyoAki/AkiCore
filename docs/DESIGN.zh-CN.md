# AkiCore 设计说明

[English](DESIGN.md) | **简体中文**

## 分层

```
业务 Mod（只含 include/core/*.hpp）
        │  core::Mod 生命周期、subscribe/publish、hook("语义名")、config、log、paths、net
────────┼──────────────────────────────────────────────────────────
src/common      事件总线、配置、签名表 + 特征码扫描、hook/补丁登记、Runtime（生命周期编排）
        │  只通过 src/common/Backend.hpp 调用平台
────────┼──────────────────────────────────────────────────────────
src/platform/android   Preloader 入口(PLGetModRegistration)、pl::memory(dlsym 绑定)、pl::log、
                       dl_iterate_phdr、JNI 版本检测、游戏事件源
src/platform/windows   同一契约的桩（阶段 2 对接 LeviLamina：LL_REGISTER_MOD、ll::memory、ll::io::Logger）
```

参照 Arke 的分层：入口适配器只负责把宿主的生命周期转成 `core::detail::Runtime`，Mod 对象在 `load` 时才创建，所以成员初始化时就能使用 `paths::configDir()`。

## 生命周期

| AkiCore     | Preloader (ModRegistration) | LeviLamina (NativeMod) |
|-------------|-----------------------------|------------------------|
| `load()`    | `load(void*, ModContext&)`  | `load()`               |
| `enable()`  | `enable`                    | `enable()`             |
| `disable()` | `disable`                   | `disable()`            |
| `unload()`  | `unload`                    | `unload()`（析构）     |

`Runtime::load` 依次读取 `core.json`、加载签名表、初始化后端，再调用 Mod 的 `load()`（异常会被捕获并转成失败）。`disable` 在 Mod 的 `disable()` 之后关闭事件源、清空监听、移除该 Mod 的所有 hook、还原所有补丁，所以业务代码忘记清理也不会留下 detour。

## 事件

- 每种事件类型有一张写时复制的监听表，`publish` 不持锁调用回调；回调里可以安全地订阅或退订。
- 优先级相同时按订阅顺序；被取消的事件默认不再传给后续监听（`receiveCancelled` 可改）。
- 回调抛异常会被记录，不会传进游戏栈帧。
- 游戏事件按需安装：第一次订阅 `ItemUseEvent` 时 AkiCore 才去 hook `OnItemUse`。目标解析失败时订阅仍然成功，事件不会触发，原因写进日志。
- `ItemUseEvent::side`：本地世界里客户端（LocalPlayer）和内置服务端（ServerPlayer）都执行 `GameMode::useItem`，一次点击会发布两次事件。AkiCore 用玩家对象的 RTTI 类名区分；示例 Mod 只打印客户端那次，取消则两边都生效。
- `ItemUseEvent` 只在游戏真正调用 `GameMode::useItem` 时触发，什么时候调用由游戏的输入处理和物品组件决定。示例魔杖带 `use_duration 1.0`，属于“按住使用”的物品：按住屏幕时游戏每 1.0 秒调用一次（1.26.66.1 上实测间隔 1.00 s），手指轻点在空中不一定触发。物品本身没有使用效果，`useItem` 返回 0，手上也看不到动作。
- detour 里的异常不会传进游戏，前 5 次会以 error 级别记录。

## 签名与偏移

- 地址知识只存在于 `data/signatures/<platform>.json`，构建时嵌入；`<configDir>/signatures.json` 可在运行时追加或覆盖规则。
- 规则带版本区间（逐段数字比较）。解析顺序：本版本规则的 pattern → vtable（结果必须落在可执行段）→ symbol；都失败时再试其他版本规则的 pattern/symbol，并在日志里标明 “(other version)”。
- 所有 pattern 一次性预扫描（按首个 4 字节字建索引，310 MiB 约 0.2 s），结果缓存。
- 字段偏移（`GameMode::mPlayer` 等）也放在同一规则的 `fields` 里，随版本一起维护。
- 第一阶段 1.26.66.1 的解析结果：

| 目标 | 地址 (libminecraftpe.so+) | 策略 |
|------|---------------------------|------|
| OnItemUse (GameMode::useItem) | 0x100a0c94 | pattern #1，vtable 8GameMode[12] 兜底 |
| OnBlockInteract (GameMode::useItemOn) | 0x1009fe48 | pattern #1，vtable [14] 兜底 |
| OnItemRegister (Item::Item) | 0x107908e8 | pattern #1 |
| Actor::getNameTag | 0xfda0e34 | pattern #1/#2 |

BedrockTools 的 getNameTag 特征码在这个版本上命中的是 0xfda5bb4，那是一个先调用 getNameTag、再返回另一个字段的包装函数，对玩家返回空串；AkiCore 的表已改为指向真正读取 SynchedActorData NAME(4) 的函数。

这个函数的返回值不是 24 字节的 `std::string`，而是 0x38 字节的对象：+0 是 `std::string`，+0x18 是 `std::optional<std::string>`，有值标志在 +0x30。按 24 字节接收时游戏会写穿 AkiCore 的栈，被 `-fstack-protector` 检测到后中止进程（1.26.66.1 上实测发生过）。现在 AkiCore 用 256 字节的 `ResultBuffer` 接收所有经 x8 返回的游戏对象，结果布局写在签名表的 `NameTagResult::*` 字段里；布局超出缓冲区时 AkiCore 直接停用玩家名，而不是去调用这个函数。

## 游戏内存约定

- 游戏自带 `operator new/delete`（导出 `_Znwm`/`_ZdlPv`）。游戏返回的对象由 AkiCore 用 256 字节的 `ResultBuffer` 接收（x8 sret），其中的长字符串用游戏的 `_ZdlPv` 释放，不经过 Mod 自己的 libc++。
- Mod 使用 `c++_static` + `-fvisibility=hidden`，只对 libc++ 归档使用 `--exclude-libs`，避免多个 RTLD_GLOBAL 加载的 Mod 互相抢符号，同时保留 `PLGetModRegistration` 导出。
- 读游戏对象一律走 `safeRead`（process_vm_readv，失败时退回 pipe write），坏指针只会得到“读不到”，不会崩溃。

## 三个最高风险及兜底

### 1. 签名和字段偏移随游戏版本漂移

每次游戏更新都可能让特征码失配，或者更糟：命中一个形状相同的错误函数（getNameTag 在本版本就发生过）。错误命中比失配更危险，因为 detour 的参数布局会不对。

兜底：
- 每个目标多策略（精确 pattern → 宽松 pattern → vtable 槽位 → 符号），多处命中按缺失处理，绝不“挑一个”。
- 版本区间外的规则只用 pattern/symbol 兜底，并在日志里明确标出，不使用 vtable 槽位和字段偏移的猜测。
- 解析失败时 hook 返回 0，事件静默不触发，日志列出所有尝试过的策略；游戏照常运行。
- `signatures.json` 覆盖文件让用户无需重编即可修复；`core_sigcheck` 在发布前对新版 so 做离线检查。
- 每个调用游戏函数的地方都先校验对象的 vtable 位于游戏模块内，防止把错误指针传进去。
- 经 x8 返回对象的游戏函数一律用远大于实际结果的缓冲区接收，结果大小写在签名表里；返回类型变大时只会读错字段，不会写坏 AkiCore 的栈。

### 2. 游戏事件源 hook：调用约定、加载时机、与其他 Mod 冲突

detour 的签名必须和原生函数完全一致；AkiCore 要在游戏库映射之后才能安装 hook；同一函数可能已被 Arke 等其他 Mod inline hook；物品身份要靠构造函数映射（Item* → id），如果 Mod 加载晚于物品注册，映射就是空的。

兜底：
- 原生签名写在签名表的 `native` 字段里，与 detour 一起评审；只依赖少量已验证字段。
- 所有 hook 经 `pl::memory::hook`（带优先级的链式 hook），而不是自己改写指令，和其他用 Preloader 的 Mod 共存。
- 游戏库已加载时立即安装；未加载时同时用 dlopen/android_dlopen_ext hook 和 50 ms 轮询线程（最长 15 分钟）兜底。
- 物品 id 查不到时退回读取 `Item::mId` 数值；名字查不到时 `playerName` 为空，回调仍会收到事件。
- detour 内部的异常全部被捕获，不会传进游戏栈帧。事件被取消时直接返回 0，不调用 trampoline，所以 hook 链里排在 AkiCore 之后的其他 Mod 也收不到这次调用；只在确实需要阻止使用时才取消。

### 3. 宿主与 ABI 耦合（Preloader API、libc++、启动器行为）

Preloader 的 C++ API 以 mangled 名导出，签名一变 dlsym 就找不到；ModContext 是 header-only 布局，随 commit 变化；LeviLauncher 从缓存目录复制并加载 Mod，资源包需要手动启用。

兜底：
- 头文件钉在固定 commit（cc08b40a），不链接 libpreloader.so；运行时 dlsym 绑定，缺失的符号逐个记录并让对应功能返回失败，而不是加载失败。
- 自带静态 libc++，不依赖游戏或启动器的 libc++_shared。
- 包内容由行为包/资源包提供，AkiCore 只读取 `items/*.json` 做声明比对，不依赖启动器是否自动应用资源。
- Windows 侧接口形状已固定，桩全部返回 false/空，阶段 2 只替换 `src/platform/windows`。
