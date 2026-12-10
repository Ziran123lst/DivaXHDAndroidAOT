# Project DIVA X HD（CUSA02908）移植进度报告

> 参照 `DivaFTAndroidAOT`（FTDX / CUSA08053）的 AOT/HLE 路线移植到 Project DIVA X HD。
> 更新：2026-12-10。本文归档于 X HD 仓库 `github.com/Ziran123lst/DivaXHDAndroidAOT`。
> 文中 §2/§3 描述的 C 引擎改动位于参照工程 `DivaFTAndroidAOT` 的 `divaft-full` 工作区（用于 x86-64 本机试跑验证）；X HD 自身的 AOT/HLE 实现在本仓库 `port/` 下。

---

## 1. 目标与已完成资产

| 项 | 状态 | 位置 / 数据 |
|---|---|---|
| 游戏本体 + 补丁解包 | 完成 | `/workspace/ext/base/CUSA02908/`、`/workspace/ext/patch/CUSA02908-patch/` |
| AOT 静态重编译 | 完成 | `libbbaot.so` 29.29 MB，34,526 units / 27,639 函数，lift 失败 0，ARM64 |
| AOT 镜像 | 完成 | `boot-linked.bin` 14.2 MB，`content.bin` 28 B，image_hash `408e232d3cd722b1` 已校验 |
| HLE 绑定（pdxhd-aot） | 完成 | 640 绑定（606 契约内 + 34 eboot gap），16 套测试 / 1035 断言全过 |
| 引擎原生编译（本机 x86-64） | 完成 | `out/bb-probe` + `out/gpu/libbbgpu.so`（107 MB），clang-18 + 新 Vulkan headers |
| 导入表接入引擎 | 完成 | `src/import_names_cusa02908.inc`（565 条）并入 `runtime.c` |
| 导入 NID 100% 解析 | 完成 | GPU 试跑剩余 0 个致命未绑定；见 §3 |

---

## 2. 本轮关键改动（相对 Bloodborne 版引擎）

1. **`src/import_names_cusa02908.inc`**：CUSA02908 的 NID→符号表，与既有两表并存，重复 NID 命中首个（无害）。
2. **`src/runtime_events.c`（新增）**：补齐 Bloodborne 版缺失的 DIVA X HLE：
   - 事件标志：`sceKernelCreateEventFlag` / `Set` / `Clear` / `Wait`（OR/AND 模式 + 指针超时）
   - `sceKernelIsNeoMode`（返回 1，DIVA X 高画质档需要）
   - `posix_pthread_attr_setguardsize`、`sceVideoOutOpen`（cpu-only 兜底）
   - 按 NID stem 兜底：`sceVideoOutGetResolutionStatus`、`sceVrTrackerQueryMemory` 及 3 个语义未知 NID（返回 0）
3. **`src/runtime.c`**：`runtime_lookup()` 支持 `posix_` 前缀剥离（libScePosix 的 `posix_read` ↔ 表内 `read`）；resolve 链新增 events（置于 GPU 之后，真实 VideoOut/Gnm 优先）。
4. **`src/runtime.h`**：声明 `runtime_events_resolve`。
5. **构建环境修复**：`gpu/CMakeLists.txt` 扩大 magic_enum 范围 `[-256,256]`；`build.sh` 限制 ninja 并行 `-j2`（8 GiB cgroup 上限）。

### 构建配方（本机 8 GiB cgroup / 32 核）

```bash
cd /workspace/divaft-full
# 依赖：clang-18、magic_enum 0.9.7、Vulkan-Headers 1.4.370、xbyak、miniz(-fPIC)
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh
```

关键坑（已解决）：LTO 在 8 GiB 下 OOM → 关 LTO；magic_enum 0.10.x 严格断言 → 用 0.9.7；
Vulkan-Headers 需 `vk_video/` 子目录；miniz 必须 `-fPIC` 才能链入 `.so`。

---

## 3. 试跑验证

### 3.1 CPU-only（导入/加载闭环）

```bash
BB_GAME_DIR=/workspace/xhd-run BB_DMEM_MB=12000 SDL_VIDEODRIVER=dummy \
  out/bb-probe /workspace/aot-out/.bbwork/data/boot-linked.bin --cpu-only \
  --content-profile /workspace/aot-out/.bbwork/data/content.bin \
  --app0 /workspace/xhd-run --user /workspace/xhd-run/user --timeout 55
```

结果：镜像加载（12.68 MB / 9 段 / 44,662 重定位）、2 个链接模块（libc+Fios2）初始化成功、
进入 guest 入口、`BB_IMPORT_STUBS` 下致命未绑定 NID = 0、0 guest fault，运行至 watchdog。

### 3.2 完整 GPU 模式（Xvfb + lavapipe）

```bash
BB_GAME_DIR=/workspace/xhd-run BB_DMEM_MB=12000 TU_DEBUG=sysmem BB_VBLANK_HZ=240 \
  BB_NO_GPU_PATCH=1 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
  xvfb-run -a --server-args="-screen 0 1920x1080x24" \
  env SDL_VIDEODRIVER=x11 out/bb-probe /workspace/aot-out/.bbwork/data/boot-linked.bin \
  --content-profile /workspace/aot-out/.bbwork/data/content.bin \
  --app0 /workspace/xhd-run --user /workspace/xhd-run/user --timeout 70
```

结果（重大进展）：
- Vulkan presenter 就绪（llvmpipe），**327 HLE symbols**，`vblank 240Hz / frame limit 60 FPS (DIVA smooth 60)`
- UserService 登录、AppContent 初始化、4 次直接内存分配（累计 ~5 GB）
- 创建 **28 个 DIVA 资源加载线程**（`diva_1st_path`/`diva_1st_shd`/`diva_1st_rights`…），splash 已隐藏
- 游戏进入 PRIMARY 加载阶段

---

## 4. 当前精确停点（未解决）

`Guest fault (signal 11) at guest offset 0x610e71, address 0xe84e`（GPU 模式下稳定复现）。
低地址 `0xe84e`（~59 KB）是典型 NULL+offset 解引用，与 FT Guide §4 记录的「渲染上下文未初始化」同类。
位置在资源加载线程创建之后、首帧渲染之前。

剩余 24 个 `STUB import` 均为可选/呈现相关（sceScreenShot、sceAudio3d、sceNgs2ParseWaveformData、
sceNpTrophy、sceUsbStorage 等），不阻塞当前停点。

### 下一步（按优先级）

1. **定位 0x610e71 崩溃**：对 `eboot.bin` 该地址反汇编，追 `[reg+0xe84e]` 的指针来源；
   参照 FT Guide §4.1 做运行时写跟踪，确认是哪个渲染/谱面上下文未初始化。
2. **补 CUSA02908 Game Profile**：`gpu/games/game_profile.cpp` 目前仅 BloodborneProfile；
   补 X HD 的 serial 与动态写入范围，让渲染走专用路径而非 generic。
3. **真机验证**：本环境为 x86-64 + lavapipe 软件渲染，仅验证加载与逻辑闭环；
   图形正确性/帧率需在 Adreno + Turnip（`TU_DEBUG=sysmem`）真机验证。

---

## 5. 诚实边界

- 已验证：引擎原生编译、镜像加载、导入 100% 解析、GPU 初始化、进入游戏资源加载阶段（28 线程）。
- 未达成：首帧渲染与持续画面（停在 `0x610e71` guest fault）；本机无真实 GPU，帧率无法验证。
- 不谎报为「完全可玩」。
