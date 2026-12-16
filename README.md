# DivaXHDAndroidAOT — 《初音未来 -Project DIVA- X HD》(CUSA02908) Android ARM64 原生 AOT 移植

《初音未来 -Project DIVA- X HD》（PS4 `CUSA02908`，SEGA / HP0177）的 **Android ARM64 (AArch64) 原生静态重编译（AOT）+ HLE + Vulkan/Turnip 移植工程**。

无需运行时 JIT，将 PS4 `eboot.bin`（x86-64）提前静态重编译为原生 AArch64 动态库 `libbbaot.so`，配合自研 PS4 HLE 运行时、NGS2 音频引擎与 shadPS4 Vulkan 图形后端，在搭载 Adreno GPU 的 Android 设备上通过 Turnip Vulkan 驱动实现 **主房间/菜单锁 60 FPS、实时 3D 舞台 PV 56~60 FPS、无爆音人声与音效同步播放、完整本地存档读写**。

> 参考工程：[`DivaFTAndroidAOT`](https://github.com/Ziran123lst/DivaFTAndroidAOT)（DIVA Future Tone DX `CUSA08053` → Android ARM64 原生 AOT）。其移植经验与 Turnip/Adreno 60 FPS 调优思想为本项目提供了重要参考（归档于 [`docs/reference/`](docs/reference/)）。

---

## 当前状态与实测表现

| 模块 | 状态 | 说明与实测结果 |
|---|---|---|
| **AOT 静态重编译与缺口修复** | ✅ 已完成 | `libbbaot.so`（27,639 函数）+ `cpu/guest_cpu_aot.cpp` 完整补齐 `0x4f5920` 双跳转表（25 个目标）及 `0x4f617a`/`0x4f6193` AOT 缺失块，进入/加载 3D 舞台 PV **0 次 AOT miss、零卡死** |
| **3D 渲染与真机黑屏修复** | ✅ 已完成 | 修复着色器缓存 UV 持久化、异步自动曝光（跳过主线程同步 `vkWaitForFences` 卡顿）、`BB_NO_GPU_PATCH=1`（规避 FTDX 图像越界补丁）与 `BB_SUBMIT_AHEAD=0`（规避 Bloodborne 硬编码地址解引用） |
| **帧率性能（Adreno + Turnip）** | ✅ 已优化 | 默认开启 720p 显示输出与预设 3 场景/阴影/模糊金字塔 UBWC 对齐缩放、大核绑核、`BB_FAST_CLEAR_CS=1`、异步管线与提交管线：**主房间与菜单稳定 60.0 FPS，实时 3D 舞台 PV（330~410 draws）平均 56~60 FPS** |
| **NGS2 音频与人声同步** | ✅ 已完成 | 彻底修复 3 大根因：① 流式 Ogg 块退休机制（消除 62.5 Hz 周期静音空洞）；② `Submixer`/`Reverb` 机架与 Mastering Voice 1 (`buffers[1]`) BGM 总线浮点混音（实时 PV 人声与 SFX 采样级同步）；③ `VAGp` 头部 `+0x1e` 立体声声道解析（修复全部 1,359 个 `.farc` 立体声 `.vag` 音效爆音）；④ 阻塞式 DAC 节拍 FIFO 输出 |
| **视频解码 (`sceVideodec2`)** | ✅ 已完成 | `src/runtime_videodec2.c` 适配 Android 端 H.264/AVC 视频解码与帧队列同步 |
| **PS4 本地存档 (`sceSaveData`)** | ✅ 已完成 | `src/runtime_services.c` 支持 `user/savedata/1/CUSA02908/savedata0/savefile01` 真实挂载与读写持久化，附带 `tools/divax_save_unlock.py` 与已验证成品存档 `saves/` |
| **原生 DLC 挂载 (`libSceAppContent`)** | ✅ 已完成 | `src/runtime_content.c` + `src/runtime_file.c` 实现 `sceAppContentAddcontMount` / `sceAppContentAddcontUnmount`（`MAX_MOUNTS=96`），自动跨区挂载 `<user>/addcont/<title_id>/PJDX*` 全部 20 个美/日/亚版 DLC（含 *Sharing The World*、*Hand in Hand*、雪未来与亚种服装包等） |
| **Android APK 打包与对齐** | ✅ 已完成 | `tools/android/repack_align_apk.py` 支持 4096 字节页对齐重打包所有未压缩 `.so` 与 4 字节对齐 `resources.arsc`，满足 Android 12+/14+ `extractNativeLibs=false` 要求 |

---

## 核心修复与优化一览

### 1. AOT 运行时与调度优化 (`cpu/guest_cpu_aot.cpp`)
- **修复进入 PV 加载卡死**：原 AOT 二进制在歌曲资源加载函数 `0x4f5920` 中遗漏了 Switch 1（`0x4f59fe`）与 Switch 2（`0x4f5b23`）共 25 个间接跳转目标及 `0x4f617a` / `0x4f6193` 块，导致加载 3D 舞台时反复陷入未翻译异常。现已在宿主 AOT 分发器中完整补齐。
- **CUSA02908 专用默认配置与大核绑核**：
  - 自动探测并绑定至大核/超大核（可通过 `BB_NO_BIGCORE_PIN=1` 关闭）。
  - 强制禁用 FTDX 专属补丁（`BB_NO_GPU_PATCH=1`、`BB_SUBMIT_AHEAD=0`），配置 `BB_DMEM_MB=12000`、`BB_GC_BUDGET_MB=3600`、`BB_FAST_CLEAR_CS=1`、`BB_VBLANK_HZ=240`、`BB_DRAW_PIPE=1`、`BB_ASYNC_SUBMIT=1`、`BB_HOT_PAGES=1`、`TU_DEBUG=sysmem`。
  - 默认采用 720p 显示分辨率（`1280×720`）与 `BB_UPSCALER=none`、`BB_UPSCALE_PRESET=3`（可通过 `BB_NATIVE_1080P=1` 恢复原生 1080p）。

### 2. Vulkan / shadPS4 图形管线与 60 FPS 优化 (`gpu/shadps4/`)
- **场景与后处理分辨率缩放 (`vk_scene_resolution.cpp` / `vk_rasterizer.cpp`)**：
  - 针对 DIVA X HD 3D 舞台中开销最高的 14 个 `2048×1024`/`1024×512` FP16 反射模糊金字塔 pass、10 个 `512×512` R16F 阴影模糊 pass 与 `1536×1536` 阴影图，在预设 3 下执行 UBWC 对齐缩放，大幅降低 Adreno 带宽瓶颈。
  - 允许 `1920×1120` LDR 色调映射/UI 渲染目标按输出分辨率缩放（可通过 `BB_NATIVE_UI=1` 强制原生 UI）。
- **管线与纹理缓存稳定性 (`vk_graphics_pipeline.cpp` / `vk_pipeline_serialization.cpp` / `texture_cache.cpp`)**：
  - 修复着色器/管线序列化缓存复用与异步管线编译线程配置（`BB_ASYNC_PIPELINES=1`、`BB_ASYNC_PIPELINE_THREADS=4`），避免真机 3D 渲染黑屏与切歌卡顿。
  - 规避主线程阻塞式 GPU 读回（`BB_READBACKS=0`、`BB_READBACK_QUEUE=0`），保持稳定 16.6 ms 帧节奏。

### 3. NGS2 音频引擎与零爆音修复 (`src/ngs2/` & `src/ngs2_bridge.cpp` & `src/runtime_audio.c`)
- **修复流式 BGM / 歌曲 62.5 Hz 规律爆音 (`ngs2_sampler.cpp`)**：
  - 在 `SamplerVoice::Render()` 末尾调用 `retireFinishedBlocks()` 及时释放已播完的 512 采样流式块，根除每 512 采样出现 256 采样静音空洞的问题。
  - 修复跨块线性插值边界，移除 `blocks.empty()` 时清零 `vagHist` 导致的直流跳变，并将 VAG ADPCM 反馈历史钳位至 PS4 硬件范围 `[-1.0, 32767/32768]`。
- **修复实时 PV 歌曲静音 (`ngs2_impl.cpp` & `ngs2_runtime.h`)**：
  - 补全 `Submixer` 与 `Reverb` 机架路由；DIVA X HD 将 PV 伴奏/人声输出至 Mastering Voice 1 (`buffers[1]`) 而仅将 `buffers[0]` 提交给 `sceAudio3dBedWrite`，现于浮点域将 `buffers[1]` 精确混入 `buffers[0]`，实现人声与按键音效采样级同步。
- **修复 `.farc` 内置 `.vag` 音效爆音 (`ngs2_bridge.cpp`)**：
  - `wrap_ParseWaveformData()` 原先误读 VAGp 文件头 `+0x1d` 偏移（始终为 0），而标准 PS4/DIVA 立体声 VAGp 声道数位于 `+0x1e`（154 个 `.farc` 压缩包内 1,433 个 `.vag` 文件中有 1,359 个为 `ch=2` 16 字节交错立体声）。修正后 ADPCM IIR 滤波器不再串读声道，离线全量扫描 1,433 个文件与实机测试均为 **0 削波、0 跳变、0 欠载**。
- **DAC 节拍音频输出 (`runtime_audio.c`)**：
  - 优化音频 FIFO 写入与节拍同步，消除积压延迟与欠载断音。

### 4. 视频解码与本地存档 (`src/runtime_videodec2.c` & `src/runtime_services.c`)
- 修复 `sceVideodec2` 解码器状态机与帧提交，支持游戏内 OP/过场视频正常播放不卡死。
- 完善 `sceSaveData` 目录挂载、参数校验与原子写入，确保 `savefile01` 在 Android 本地目录持久保存。

---

## 目录结构

```text
DivaXHDAndroidAOT/
├── cpu/
│   └── guest_cpu_aot.cpp            ★ AOT 宿主分发器、0x4f5920 补齐表、60 FPS 默认配置与大核绑核
├── src/                             ★ PS4 HLE 运行时、音频与视频桥接
│   ├── ngs2/                        ★ NGS2 合成器/采样器（流式块退休、Mastering Voice 1 混音）
│   ├── ngs2_bridge.cpp              ★ VAGp +0x1e 立体声解析与 NGS2 C 桥接
│   ├── runtime_audio.c              ★ 音频输出与 FIFO 节拍同步
│   ├── runtime_videodec2.c          ★ sceVideodec2 视频解码实现
│   ├── runtime_services.c           ★ sceSaveData 存档与系统服务 HLE
│   ├── runtime_events.c             ★ DIVA X 事件标志 / NeoMode / VideoOut HLE
│   └── import_names_cusa02908.inc   ★ CUSA02908 NID → 符号映射表（565 条）
├── gpu/                             ★ shadPS4 Vulkan 图形核心与 Android shim
│   ├── CMakeLists.txt
│   ├── shadps4/video_core/          ★ 场景分辨率缩放、管线缓存、纹理缓存、呈现器
│   ├── shim/bbgpu.cpp               ★ 图形运行时入口
│   └── third_party/                 ★ sirit / fsr-vulkan / imgui 等依赖
├── port/runtime/                    ★ DIVA X 独立 HLE 绑定与单元测试（640 绑定）
├── launcher/ / packaging/           ★ Android 启动器与打包配置
├── tools/                           ★ 实用工具与构建/打包/存档脚本
│   ├── divax_save_unlock.py         ★ CUSA02908 存档全解锁工具（服装/饰品/歌曲/云区/任务）
│   ├── android/
│   │   ├── repack_align_apk.py      ★ APK 4096B 页对齐 .so 重打包工具
│   │   ├── build_bionic.sh          ★ Android ARM64 (Bionic) 运行时交叉编译脚本
│   │   ├── build_release_apk.sh     ★ Release APK 构建脚本
│   │   └── run-bionic.sh            ★ 真机/本机 Bionic 调试运行脚本
│   └── analyze_pkg.py / farc_list.py / ps4_elf_imports.py / shader_* ...
├── data/                            ★ 契约 TSV、NID 字典、shader 索引与截图记录
├── docs/                            ★ 移植报告与技术文档（含 docs/reference/ 参考归档）
├── build.sh / run.sh                ★ 桌面 Linux 构建与验证脚本
└── README.md
```

---

## 实用工具说明

### 1. APK 4096 字节页对齐重打包工具 (`tools/android/repack_align_apk.py`)
在更新编译好的 `libbbgpu.so` / `libbbcpu.so` / `libbbprobe.so` 后，可直接替换底包 APK 内的 `lib/arm64-v8a/*.so`，自动保证所有未压缩 `.so` 4096 字节对齐、`resources.arsc` 4 字节对齐并校验偏移：

```bash
python3 tools/android/repack_align_apk.py \
  base-launcher.apk \
  out/android/lib/arm64-v8a \
  DIVA-Launcher-XHD-aligned.apk

# 使用 apksigner 完成 v2/v3 签名
apksigner sign --ks debug.keystore --ks-pass pass:android \
  --out DIVA-Launcher-XHD-fixed.apk \
  DIVA-Launcher-XHD-aligned.apk
```

### 2. 存档解锁工具 (`tools/divax_save_unlock.py`) 与成品存档 (`saves/`)
本仓库同时提供**直接可用的实机验证成品存档** [`saves/CUSA02908/savedata0/savefile01`](saves/CUSA02908/savedata0/savefile01)（使用说明见 [`saves/README.md`](saves/README.md)）以及可复现的解锁脚本 `tools/divax_save_unlock.py`。

基于对 CUSA02908 `eboot.bin`（`GetFlag=0x460ee0` / `SetFlag=0x460f20`，ID = 1,000,000 + bit）与解密后 `rom/firstread.bin` (`PRDB`) 的逆向分析，默认安全模式一次性写入以下已实机验证内容（**不触碰 `quests_unlocked`/`quests_selectable` 任务解锁位**）：
- **自由模式全 30 首歌曲 + 全 4 难度（EASY/NORMAL/HARD/EXTREME）**：除常规歌曲/难度位外，精准写入 `0x48c4a0` 校验所需的 32 个基础曲目槽位完成标记（`FLAG[1955 + slot]`），确保全部 24 首单曲 + 6 首组曲（含终极组曲）立即在自由模式出现。
- **全 5 大云区 + 主房间全功能开放**：除置位云区位 `FLAG[21..26]` / `FLAG[29482..29487]` 外，将主线进度计数器 `I32[11]`（ID `0x2191cb`，被地区轮盘 `0x105972` / `0xa5eb0(20000)` 校验）提升至 `20100`，使 3D 地区选择轮盘完整展开 Neutral / Cute / Cool / Beauty / Chaos 全部 5 个区域（均可自由切换与进入），同时点亮主房间全部 7 项菜单并置位主房间剧情已看标志（`FLAG[27093..28116]` & `FLAG[29540..29590]`）避免长过场动画。
- **100% 服装模组 / 饰品 / 房间道具**：写入全服装模组、全饰品（含 `accessories_used`）、全舞台、全房间样式、全礼物及 `I8` 礼物数量（每项 5 个）；在实机 `記錄 → 綜合記錄` 中均为 **100%**。

> **提示**：对新建存档建议先通关第一个地区任务「最初的聲音」保存一次后再运行本工具（或直接使用 [`saves/CUSA02908/savedata0/savefile01`](saves/CUSA02908/savedata0/savefile01)）。首次进入主界面时会有约 6 个「OK」解锁弹窗，点完保存一次后不再重复出现。如需连同全部地区/事件任务一起解锁，可附加 `--full` 参数。

```bash
python3 tools/divax_save_unlock.py /path/to/savedata0/savefile01 --dry-run
python3 tools/divax_save_unlock.py \
  /storage/emulated/0/Xhdproject/user/savedata/1/CUSA02908/savedata0/savefile01 \
  --backup /storage/emulated/0/Xhdproject/savefile01.bak
```

---

## 构建与常用环境变量

### 构建 Android ARM64 原生库
```bash
# 需预先配置 Android NDK 与依赖（详见 tools/android/build_bionic_deps.sh）
bash tools/android/build_bionic.sh
```

### 桌面 Linux 验证引擎构建
```bash
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh
make -C port/runtime test
```

### 常用运行时环境变量（均可在启动脚本或配置中覆盖）

| 环境变量 | 默认值 | 说明 |
|---|---|---|
| `BB_SCREEN_W` / `BB_SCREEN_H` | `1280` / `720` | 显示输出分辨率（设为 `BB_NATIVE_1080P=1` 可切回 1920×1080） |
| `BB_UPSCALE_PRESET` | `3` | 内部场景/阴影/反射金字塔缩放档位（`0`=原生，`1~3`=逐级降采样提帧） |
| `BB_NATIVE_1080P` | 未设置 | 设为 `1` 时禁用默认 720p 与预设 3 覆盖，按原生 1080p 运行 |
| `BB_NATIVE_UI` | 未设置 | 设为 `1` 时禁止缩放 `1920×1120` UI/色调映射目标 |
| `BB_ALLOW_UPSCALER` | 未设置 | 默认关闭 GSR2（`BB_UPSCALER=none`）；设为 `1` 允许启动器自定义升采样器 |
| `BB_NO_BIGCORE_PIN` | 未设置 | 设为 `1` 关闭主线程大核/超大核亲和性绑定 |
| `BB_SCALE_SHADOWS` | `1` | 缩放阴影贴图（预设 3 下 `1536×1536 → 512×512`） |
| `BB_FAST_CLEAR_CS` | `1` | 启用计算着色器快速清屏 |
| `BB_GC_BUDGET_MB` | `3600` | 显存/资源回收预算（MB） |
| `TU_DEBUG` | `sysmem` | Turnip 驱动使用 sysmem 路径避免复杂多 pass 渲染下的 GMEM 回退抖动 |

---

## 版权与免责声明

- 本仓库**不包含任何游戏镜像、受版权保护的资产、密钥或解密工具**；运行本工程需用户自行提供合法正版 PS4 光盘/数字版 dump。
- 图形与运行框架部分派生自 shadPS4 及 `DivaFTAndroidAOT`（GPL-2.0 / GPL-3.0），请遵循 [`LICENSE`](LICENSE) 中的开源许可条款。
- 《初音未来 -Project DIVA- X HD》及相关角色、音乐与商标版权均归 SEGA 与 Crypton Future Media, INC. 所有。
