# DIVA X HD Android Launcher APK（本机构建）

本仓库提供三个 XHD 启动器安装包：

| 文件 | payload | 用途 |
|---|---|---|
| **`DIVA-Launcher-XHD-embedded.apk`** | **内置真 CUSA02908 payload** | **推荐。安装即玩，启动器直接从 APK 读取 XHD 程序代码** |
| `DIVA-Launcher-XHD-clean.apk` | 不含 payload | 备选。需自行放置 XHD payload |
| `DIVA-Launcher-XHD-custom.apk` | 含 FTDX/CUSA08053 payload（旧） | 历史包，**有启动崩溃风险，勿用** |

## 0x555370 崩溃的根因

旧的 `DIVA-Launcher-XHD-custom.apk` 从 base APK 继承了 `assets/payload/` 三件套，
但它们全是 **Future Tone DX / CUSA08053** 的产物：
- `boot-linked.bin` 211,904,412 B（FTDX），`libbbaot.so` 46,672,288 B（FTDX）。

`MainActivity.requirePayload()` 在数据目录/游戏目录找不到 payload 时会**静默回退**解压
这份内置 FTDX payload，用 FTDX 程序代码跑 XHD 游戏数据，启动早期空指针崩溃
（`guest fault at 0x555370`）。真机日志里配置目录名含 `CUSA08053`、入口 `0x779500`、
镜像 `211,125,548 B` 都是 FTDX 特征。

## embedded 版：把真 XHD payload 打进 APK，软件直接读 APK

`DIVA-Launcher-XHD-embedded.apk` 把**真正的 CUSA02908 三件套**放进 `assets/payload/`，
启动器 `requirePayload()` 的最终回退路径会直接从 APK 解压它们——无需手动放置。

内置 payload（来自 `divaft-port/aot/launcher/assets/payload/`，逐字节校验）：
| 文件 | 大小 | SHA-256 |
|---|---|---|
| `boot-linked.bin` | 14,213,960 B | `80f2d6b6d934b999949ed57063afc0acecdcb1a85e3672c7d5e80dc632bd9630` |
| `libbbaot.so` | 30,713,768 B | `51ee200a90b1acca11f188fd43c1d9392ab4d65f534eee384c6d847176346737` |
| `content.bin` | 28 B | `cdf64cc60a449df2543eef81d043d4f4fa37527b02f38ee9b6a91fe4d0281c1d` |

`libbbaot.json` 标注 `game_id=CUSA02908`、`image_size=12682608`、`unit_count=34526`，
`so_sha256` 与实际 .so 一致 —— 确认是配套的真 XHD AOT 产物。

### embedded 版校验
```
SHA-256: 69fb7f455a6ff0788c032d065be167ccf0e79dba57417b166a59f3a66fd222f2
签名: v3 scheme (apksigner verify 通过)
大小: 49 MB
内容: lib/arm64-v8a/{libbbgpu,libbbcpu,libbbprobe}.so + classes.dex + AndroidManifest.xml
      + assets/payload/{boot-linked.bin,libbbaot.so,content.bin}（真 CUSA02908）
```

## 真机部署步骤（embedded 版）

1. 安装 `DIVA-Launcher-XHD-embedded.apk`。
2. 游戏目录指向 **CUSA02908** 根目录（含 `eboot.bin` / `rom` 等）；数据目录任选空目录。
3. **清除旧 FTDX 缓存**（否则旧的优先级更高，会覆盖 APK 内的正确文件）：
   - 删除 `/data/user/0/com.divaft.launcher/files/payload/` 整个目录；
   - 删除 `/data/user/0/com.divaft.launcher/files/libbbaot.so`（若有）；
   - 若游戏目录含 `.bbwork/data/boot-linked.bin` 或 `aot/libbbaot.so`，确认它们是 XHD 版，否则删除。
4. 启动。首次启动会把 APK 内 payload 解压到 `files/payload/`（约需数百 MB 空闲空间）。

验证标准：日志出现 `Game profile: DIVA X HD (CUSA02908)`、
`Mapped 12682608 bytes`（而非 211125548）、AOT `34526 units`（而非 57134）、
guest 入口 `0x5463c0`/`0x3e2ff0`（而非 `0x779500`），且无 `guest fault at 0x555370`。

## clean 版（备选，需自行放置 payload）

`DIVA-Launcher-XHD-clean.apk`（33 MB）不含任何 payload，适合自行管理 AOT 产物的场景：
```
SHA-256: 4b92049650fbb4c83e3c0c6f8eb035e29d38b89389803e90dbd4f40c9cb3495b
```
需把 CUSA02908 三件套放到数据目录，或游戏目录 `.bbwork/data/`（AOT 放 `game/aot/`）。

## 复现构建（Linux + Android NDK）
```bash
NDKTC=.local-deps/android/sdk/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin
PATH="$NDKTC:.local-deps/android/bt/android-16:$PATH" \
BASE_APK=releases/DIVA-Launcher-v19-CustomLoadScreen-FullO3.apk \
OUT_APK=releases/DIVA-Launcher-XHD-embedded.apk \
bash scripts/android/build_all.sh
```
`package_apk.sh` 默认把 `divaft-port/aot/launcher/assets/payload/` 的 XHD 三件套打进 APK；
`KEEP_BUNDLED_PAYLOAD=1` 则保留 base 自带的 payload（勿用，那是 FTDX）。

本机构建为适配标准 Linux + NDK（而非 Termux）的脚本修正，均已合入：
- `build_launcher_dex.sh`: d8 `--min-api` 35（base dex v39）
- `build_native_arm64.sh`: ANDROID=1、NDK/ninja 路径、Boost/异常头、C++23、
  通配 runtime*.c、ngs2 源路径与 ngs2_compat include、nm 验证放宽
- `equeue.h`: 补 `<exception>`；`texture_cache.cpp`: 用 bbport_backtrace.h
- `runtime_pad.c`: Android 下禁用 glibc-only 的 guest heap 诊断
- `package_apk.sh`: 剥离 base 的 FTDX payload 并注入真 XHD payload
- `stubs/android/view/SurfaceView.java`: 补编译期 stub
