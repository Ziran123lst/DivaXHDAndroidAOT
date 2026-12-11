# DIVA/FTDX (CUSA08053) PS4 → Android 原生移植 · 工程接续与架构总览

> 更新时间：2026-12-09 · 对应代码版本：**v19.0-CustomLoadScreen-FullO3**
> 本文档面向后续接手的工程师 / AI，简明说明仓库结构、核心技术改动、构建与打包流程以及验证方法。

---

## 1. 项目概览与当前状态

本仓库 `divaft-aot` 将 PS4《初音未来 Project DIVA Future Tone DX》（`CUSA08053`）以 **AOT 静态重编译 + 原生 Vulkan/NGS2/SaveData HLE** 方式移植到 Android ARM64 设备（主要面向骁龙 Adreno + Turnip）。

当前 **v15.0** 已完成全部核心闭环：
- **CPU**：57,134 个 AOT 单元（`libbbaot.so`）+ `libbbcpu.so` 缺失分支精准回退（曲后存档 `+0x118465` 等 3 处）。
- **GPU**：720p 3D PV 满帧 **60.0 FPS**，画面无黑块，支持 GSR2/FSR 升采样与 2048→1024 阴影缩放。
- **音频**：完整 `libSceNgs2` DSP + 128-filter 4-tap HE-VAG 解码，无爆音，端到端延迟 **~21–32 ms**。
- **存档**：新建存档、重启读档、曲后自动存档（`UmountWithBackup`）在 `/storage/emulated/0` FUSE 存储上全链路验证通过，无闪退。

---

## 2. 仓库代码分层

| 目录 / 文件 | 作用 |
|---|---|
| `src/probe.c` | 入口、BBPROBE5 加载、信号处理（含 `SIGSEGV`/`SIGBUS`/`SIGILL`/`SIGABRT`/`SIGFPE`/`SIGTRAP`/`SIGSYS` 崩溃回溯与 `SIGPIPE` 忽略） |
| `src/runtime_savedata.c` | `libSceSaveData` HLE（含 `Mount2`、`UmountWithBackup`、`CheckBackupData`、`RestoreBackupData`、`TransferringMount`、`SaveIcon`、`DirNameSearch` 与原子写入） |
| `src/runtime_services.c` | `libSceSaveDataDialog` 及常用系统对话框 HLE（遵循 shadPS4 `CopyTo` 语义，保留调用方 `dirName` / `param` 指针，区分 `newItem` 空串与已有槽位） |
| `src/runtime_audio.c` | 4 KiB 非阻塞事件驱动音频 FIFO 写入端（低延迟，无积压） |
| `src/ngs2/` & `src/ngs2_bridge.cpp` | 移植自 shadPS4 的 `libSceNgs2` DSP 引擎与 128-filter 4-tap PS4 HE-VAG 解码器 |
| `cpu/guest_cpu_aot.cpp` | `libbbcpu.so` AOT 分发引擎；含 `DivaSaveSwitchFallback`（补齐 `+0x1182e0` 缺失的 `+0x118357`、`+0x118542`、`+0x118465` 三个跳转表分支） |
| `gpu/` | `libbbgpu.so`：shadPS4 Vulkan 后端，含 `fast_clear_cs` 元数据保护、`VkRecorder` 同步优化、240 Hz vblank 与 `fast_shader_math` |
| `divaft-port/aot/launcher/` | Android Launcher Java 源码（`MainActivity.java`、`DisplayActivity.java`、`AudioBridge.java`、`SaveDialogBridge.java`、`VirtualPad.java`、`BbPresent.java`） |
| `releases/` | 签名 APK 与发布说明（最新：`DIVA-Launcher-v15-SaveFix.apk`） |

---

## 3. 关键构建与打包说明（Android ARM64 Bionic）

所有运行时库均面向 `aarch64-linux-android30` 编译，并在 APK 内以 `lib/arm64-v8a/*.so` 分发：

1. **`libbbcpu.so`**：由 `cpu/guest_cpu_aot.cpp`、`cpu/guest_cpu_native.cpp`、`cpu/host_call_arm64.S` 直接编成共享库，仅依赖 `libc` / `libdl`。
2. **`libbbprobe.so`**：由 `src/probe.c`、`src/runtime*.c`、`src/vulkan_smoke.c`、`src/ngs2_bridge.cpp`、`src/ngs2/*.cpp` 与 `third_party/LibAtrac9` 静态库链接而成（`-pie -rdynamic -lbbgpu -lbbcpu`），作为 Android 可执行 PIE 运行时进程由 `MainActivity` 启动。
3. **`libbbgpu.so`**：由 `gpu/` 通过 CMake + Ninja 构建（见 `divaft-port/aot/scripts/diva_bionic_build.sh`）。
4. **`classes.dex`**：
   - 使用 `javac --release 8` 编译 `AudioBridge.java`、`SaveDialogBridge.java` 等类，并用 `d8 --min-api 28` 合并到主 DEX（注意保留 `MainActivity` 的 3.x 性能设置 UI）。
   - 编译 `SaveDialogBridge.java` 时务必使用 `FrameLayout.LayoutParams`（真实 Android SDK 中 `ScrollView` 继承自 `FrameLayout`，不存在 `ScrollView$LayoutParams`）。
5. **APK 签名与校验**：使用 `apksigner sign`（v2+v3 签名）与 `apksigner verify --min-sdk-version 26 --verbose` 验证。

---

## 4. 外部大文件与版权说明

本仓库仅托管开源代码、补丁、脚本与发布说明，不包含任何受版权保护的游戏资产：
- 游戏本体（`CUSA08053`、`eboot.bin`、`.farc` 等）由用户自备并置于设备本地存储。
- 预编译的 AOT 镜像（`boot-linked.bin`、`libbbaot.so`、`content.bin`）与 Turnip 驱动随发布版 APK 打包在 `assets/payload/` 与 `assets/driver/` 中。

---

## 5. 回归验证清单

每次改动运行时或启动器后，建议在真机上依次验证：
1. **无存档首次启动**：确认弹出新建存档并成功写出 `SAVEDATA00/{sys.dat, pl.dat}` 与 `SAVEDATA00.sce_sys/{param.bin, icon0.png}`。
2. **重启读档**：确认 `SaveDataDialog` 正常弹出不闪退、正确读取 `SAVEDATA00` 并保留上次进度。
3. **3D 演出性能与音画**：进入 *Weekender Girl* 3D PV，确认 720p 60 FPS、无黑块、无 `.farc` 爆音且音画同步低延迟。
4. **曲终自动存档**：打完一首歌或触发 Drop Out 进入结算，确认自动存档（`UmountWithBackup`）后顺利通过确认界面返回选歌且不闪退，`sys.dat` 内容与时间戳更新。
