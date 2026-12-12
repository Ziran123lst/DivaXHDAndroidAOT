# DIVA X HD Android Launcher APK（本机构建）

`DIVA-Launcher-XHD-custom.apk` 是本仓库源码构建的 Android ARM64 启动器安装包。

## 校验
```
SHA-256: 911d4ac5af1ae21bad177727e882debdb0e6d9ec9ad76b8360b6dc6ded252b83
签名: v3 scheme (apksigner verify 通过)
大小: 54 MB
```

## 内容
- `lib/arm64-v8a/libbbgpu.so`  (29 MB) — 本仓库 gpu/ 编译
- `lib/arm64-v8a/libbbcpu.so`  (80 KB) — 本仓库 cpu/ 编译（含 bbcpu_host_call）
- `lib/arm64-v8a/libbbprobe.so` (660 KB) — 本仓库 src/ + NGS2 编译
- `classes.dex` — base APK dex + MainActivit2（着色器缓存/加载截图目录选择）
- `AndroidManifest.xml` — 入口 patch 为 MainActivit2

## 复现构建（Linux + Android NDK）
```bash
# 1. NDK r29 + build-tools 下载到 .local-deps/android/（见 scripts/android/）
# 2. 交叉编译第三方 deps
BB_NDK=.local-deps/android/sdk/ndk/29.0.14206865 bash tools/android/build_bionic_deps.sh
# 3. 一键构建
NDKTC=.local-deps/android/sdk/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin
PATH="$NDKTC:.local-deps/android/bt/android-16:$PATH" \
BASE_APK=releases/DIVA-Launcher-v19-CustomLoadScreen-FullO3.apk \
OUT_APK=releases/DIVA-Launcher-XHD-custom.apk \
bash scripts/android/build_all.sh
```

本机构建中为适配标准 Linux + NDK（而非 Termux）做了以下脚本修正，均已合入：
- `build_launcher_dex.sh`: d8 `--min-api` 35（base dex v39）
- `build_native_arm64.sh`: ANDROID=1、NDK/ninja 路径、Boost/异常头、C++23、
  通配 runtime*.c、ngs2 源路径与 ngs2_compat include、nm 验证放宽
- `equeue.h`: 补 `<exception>`（Boost.Asio + libc++）
- `texture_cache.cpp`: 用 bbport_backtrace.h（Bionic 无 execinfo）
- `runtime_pad.c`: Android 下禁用 glibc-only 的 guest heap 诊断
