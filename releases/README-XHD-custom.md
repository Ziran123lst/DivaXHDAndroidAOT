# DIVA X HD Android Launcher APK（本机构建）

本仓库提供两个 XHD 启动器安装包：

| 文件 | payload | 用途 |
|---|---|---|
| `DIVA-Launcher-XHD-clean.apk` | **不含**内置 payload | 推荐。强制用户放置 CUSA02908 的 AOT 产物，杜绝误用 FTDX |
| `DIVA-Launcher-XHD-custom.apk` | 含 FTDX/CUSA08053 payload（旧） | 历史包，**有启动崩溃风险，勿用** |

## 为什么要 "clean" 版（0x555370 崩溃的根因）

旧的 `DIVA-Launcher-XHD-custom.apk` 从 base APK 继承了 `assets/payload/` 三件套，
但它们全是 **Future Tone DX / CUSA08053** 的产物：
- `boot-linked.bin` 211,904,412 B（FTDX），`libbbaot.so` 46,672,288 B（FTDX）。

`MainActivity.requirePayload()` 原逻辑在游戏目录/数据目录找不到 XHD payload 时，
会**静默回退**解压这份内置 FTDX payload，结果用 FTDX 的程序代码去跑 XHD 数据，
在启动早期空指针崩溃（`guest fault at 0x555370`）。真机日志里配置目录名含
`CUSA08053`、入口 `0x779500`、镜像 `211,125,548 B` 都是 FTDX 特征。

`clean` 版在打包时删除了这份内置 payload。缺失时启动器会**明确报错、不再用错文件**。

## clean 版校验
```
SHA-256: 4b92049650fbb4c83e3c0c6f8eb035e29d38b89389803e90dbd4f40c9cb3495b
签名: v3 scheme (apksigner verify 通过)
大小: 33 MB（旧版 54 MB，删除了 211 MB 压缩存储的 FTDX payload）
内容: lib/arm64-v8a/{libbbgpu,libbbcpu,libbbprobe}.so + classes.dex + AndroidManifest.xml
      ——无 assets/payload/*
```

## 真机部署步骤（重要）

clean 版**不内置任何 payload**，必须自行准备 CUSA02908 三件套：
1. 用 AOT 重编译链从 XHD 的 `eboot.bin` 生成 ARM64 `libbbaot.so`
   + 配套 `boot-linked.bin`（XHD 约 14 MB）和 `content.bin`。
2. 放到数据目录 `<dataDir>/`，或游戏目录的 `.bbwork/data/`（AOT 放 `game/aot/libbbaot.so`）。
3. **清除**应用私有目录里的旧 FTDX 缓存：`/data/user/0/com.divaft.launcher/files/payload/`，
   以及 `files/libbbaot.so`（否则旧文件会被优先读取）。
4. 游戏目录与数据目录都必须指向 **CUSA02908**，不要用 `...CUSA08053...` 目录。

验证标准：启动日志出现 `Game profile: DIVA X HD (CUSA02908)`、
`Mapped ~14 MB`（而非 211 MB）、guest 入口 `0x5463c0` 或 `0x3e2ff0`（而非 `0x779500`），
且不再出现 `guest fault at 0x555370`。

## 复现构建（Linux + Android NDK）
```bash
# 1. NDK r29 + build-tools 下载到 .local-deps/android/（见 scripts/android/）
# 2. 交叉编译第三方 deps
BB_NDK=.local-deps/android/sdk/ndk/29.0.14206865 bash tools/android/build_bionic_deps.sh
# 3. 一键构建（package_apk.sh 默认剥离继承的 payload）
NDKTC=.local-deps/android/sdk/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin
PATH="$NDKTC:.local-deps/android/bt/android-16:$PATH" \
BASE_APK=releases/DIVA-Launcher-v19-CustomLoadScreen-FullO3.apk \
OUT_APK=releases/DIVA-Launcher-XHD-clean.apk \
bash scripts/android/build_all.sh
```
如需保留 base 的 payload（例如 base 本身就是 XHD 版）：`KEEP_BUNDLED_PAYLOAD=1`。

本机构建中为适配标准 Linux + NDK（而非 Termux）做的脚本修正，均已合入：
- `build_launcher_dex.sh`: d8 `--min-api` 35（base dex v39）
- `build_native_arm64.sh`: ANDROID=1、NDK/ninja 路径、Boost/异常头、C++23、
  通配 runtime*.c、ngs2 源路径与 ngs2_compat include、nm 验证放宽
- `equeue.h`: 补 `<exception>`（Boost.Asio + libc++）
- `texture_cache.cpp`: 用 bbport_backtrace.h（Bionic 无 execinfo）
- `runtime_pad.c`: Android 下禁用 glibc-only 的 guest heap 诊断
- `package_apk.sh`: 默认剥离从 base 继承的 `assets/payload/*`（本次修复）
- `stubs/android/view/SurfaceView.java`: 补编译期 stub
