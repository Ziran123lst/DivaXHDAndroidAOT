# `divaft-port/` — DIVA X HD Android 移植工程层

本目录承载面向 **《初音未来 Project DIVA X HD》(CUSA02908)** 的 Android 启动器与构建配方，
与仓库根目录的运行时引擎（`src/`、`cpu/`、`gpu/`）协同工作。

移植自 [`DivaFTAndroidAOT`](https://github.com/Ziran123lst/DivaFTAndroidAOT) 的 `divaft-port/`
（原用于 Future Tone DX / CUSA08053），已把游戏 ID 提示改为 CUSA02908。
引擎同源，桌面 `launcher/` 与构建脚本两仓库一致。

## 目录说明

- `aot/launcher/` — Android 启动器 Java 源码：
  - `MainActivity.java` — 游戏目录/数据目录选择、Turnip 驱动开关、释放 payload 并启动
    `libbbprobe.so` 运行时进程、日志落盘
  - `DisplayActivity.java` — 全屏 `SurfaceView` + 虚拟手柄 + `SaveDialogBridge` 生命周期
  - `AudioBridge.java` — 从 `audio.fifo` 读 PCM，经 Android `AudioTrack` 低延迟输出
  - `SaveDialogBridge.java` — 与 `runtime_savedata.c` 通信的存档槽位弹窗
  - `MainActivit2.java` — 非侵入子类，增加着色器缓存/加载截图目录选择（写 `diva-paths.ini`）
  - `BbPresent.java` — Bionic Vulkan / AHardwareBuffer 帧呈现桥接
  - `stubs/` — 离线编译所需的 Android SDK 轻量桩（52 个）
  - `AndroidManifest.xml` — Manifest 源（构建时 patch 入口为 MainActivit2）

## 构建 Android APK

一键构建（引擎 .so + Launcher DEX + 签名 APK）：

```bash
BASE_APK=releases/DIVA-Launcher-v19-CustomLoadScreen-FullO3.apk \
DEPS_PREFIX=/path/to/bionic_deps/prefix \
OUT_APK=releases/DIVA-Launcher-XHD-custom.apk \
bash scripts/android/build_all.sh
```

分步：
- `scripts/android/build_native_arm64.sh` — 编译 `libbbgpu.so` / `libbbcpu.so` / `libbbprobe.so`
  （已包含本项目特有的 `runtime_videodec2.c`）
- `scripts/android/build_launcher_dex.sh` — 用 `stubs/` 编译 `MainActivit2.java`，d8 合并进
  base APK 的 `classes.dex`，patch `AndroidManifest.xml` 入口（需 `d8`，Termux: `pkg install d8`）
- `scripts/android/package_apk.sh` — zipalign + v2/v3 签名 + SHA-256

`releases/` 下的 base APK 来自参考工程（同调试密钥签名），提供原MainActivity dex、
资源与 Manifest；native 库由本仓库源码重新编译后替换。

## 验证状态

- ✅ 52 个 stubs + `MainActivit2.java` 用 `javac --release 11` 编译通过，产出 `MainActivit2.class`
- ✅ base APK 可解出 `classes.dex` + `AndroidManifest.xml`
- ✅ Manifest `MainActivity → MainActivit2` patch 逻辑验证通过
- ⏳ 完整 dex 合并/签名需在 Termux（有 d8/apksigner）环境执行
