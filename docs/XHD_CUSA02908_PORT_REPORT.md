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

## 4. 历史停点（已修复）：0x610e71 指令级根因

> 本节记录修复前的完整诊断过程，作技术档案保留。**该 fault 已于 2026-12-10 晚修复**（提交 `7b9351e`），
> 修复结论与实测验收见下方 [§5](#5-更新0x610e71-fault-已修复2026-12-10-晚)。

`Guest fault (signal 11) at guest offset 0x610e71, address 0xe84e`，**仅 GPU 模式触发，cpu-only 0 fault**（跑到 watchdog），稳定复现于 splash 隐藏后的首帧场景初始化。

### 4.1 fault 指令与寄存器（GDB + 引擎内建 GPR dump 交叉验证）

guest 基址 `0x800000000`（不是 `0x80000000`；`rip 0x800610e71 - base = 0x610e71`）。
`eboot.elf` 为 FreeBSD OS-specific ELF（无 section header），虚拟地址 0 = 文件偏移 `0x4000`，
故 guest `0x610e71` 对应文件偏移 `0x614e71`，用 `objdump -D -b binary -m i386:x86-64` 反汇编：

```asm
; fault 函数入口 guest 0x610e30（文件 0x614e30）
614e30: push rbp ; mov rsp,rbp ; push r15/r14/r13/r12/rbx ; sub $0xd8,rsp
614e71: movzbl 0xe566(%rdi),%ecx   ← FAULT：对对象 +0xe566 的 flag 字节读-或-写置位
614e85: or  %edx,%ecx
614e8c: mov  %cl,0xe566(%rdi)
```

fault 现场 GPR：`rax=0x14 rcx=0x2 rdx=0x4 rbx=0 rsi=0x2 rdi=0x2e8 r13=0 r14=<TCB+TLS偏移> r15=0x101ac78d60`。
`rdi=0x2e8` 且 `0x2e8 + 0xe566 = 0xe84e`（= fault address），即**传入的对象指针是无效低地址 `0x2e8`**。

### 4.2 guest 调用链（引擎 fault handler 遍历 rbp 链新增 dump）

```
0x610e71 (fault) ← 0x4f8f26 ← 0x78cff ← 0x525d1d ← 0x76d2d
                ← 0x76b78 ← 0x525655 ← 0x44210e ← 0x5463ff (≈entry 0x5463c0，主线程初始化)
```

### 4.3 调用点与根因（确定性）

直接调用者 `0x4f8f26`（文件 `0x4fcf21`）的完整序言（文件 `0x4fceb0`）：

```asm
4fcec1: mov 0x8704a0(%rip),%rax    ; 全局断言/内存表指针（文件初值 0，运行时填充）
4fced2: mov $0x2e8,%ebx            ; rbx = 0x2e8  ← PS4 上嵌入结构的固定 offset 基址
4fcee8: mov %fs:0(→gs:0),%rax      ; guest TCB（加载器已把 fs:[0] 重写为 gs:[0]，验证：镜像内 FS count=0 / GS count=853）
4fcef1: add 0x870518(%rip),%rax    ; +TLS 偏移（文件初值 0x64dd19）→ r14 = 目标 TLS 变量地址
4fcf00: mov (%r12),%rax            ; r12→全局 0x990a58（文件初值 0x89c298）
4fcf09: movslq (%r14),%r13         ; r13 = TLS 索引 = 0（第 0 个 context）
4fcf10: mov 0x78(%rax,%rcx),%rax   ; rax = table[ctx].field78
4fcf1a: add 0x18(%rax),%rbx        ; rbx = 0x2e8 + [rax+0x18]  → 传入的 rdi
4fcf21: call 0x610e30
```

**根因**：`add 0x18(%rax),%rbx` 加数为 0 —— `table[ctx=0].field78 → +0x18` 指向的场景/渲染上下文未建立，
于是 `rbx` 停在裸 offset `0x2e8`，被当作对象指针传入，在 `+0xe566` 处 flag 置位时解引用失败。
这是 GPU 渲染首帧路径的场景上下文初始化缺口，与 FT Guide §4「渲染上下文未初始化」同类。
`Driver writes: 0 of the last 0` 证明 fault 发生在 GnmDriver 写任何命令缓冲之前，属于上下文建立早期。
（sparse arena 8192/4096 MiB 探针失败但有 1024 MiB fallback，非致命。）

剩余 24 个 `STUB import` 均为可选/呈现相关（sceScreenShot、sceAudio3d、sceNgs2ParseWaveformData、
sceNpTrophy、sceUsbStorage 等），不阻塞当前停点。

### 4.4 本轮新增诊断能力（已编译进 out/bb-probe）

- `src/probe.c` fault handler：打印 fault 时 16 个 guest GPR；遍历 rbp 链打印 guest 返回地址。
- 追加 CUSA02908 专用诊断块：fault 时用 `process_vm_readv` 解析 `table[ctx].field78 → [+0x18]`
  链并 dump 对象内存（经 GPR `r12`=&table、`r14`=TLS 索引，避免硬编码偏移误差）。
- 复现命令见 §3.2；日志中 `GPR ...`、`frame[N] ...` 与 `XHDCHAIN ...` 即本轮新增。

### 4.5 运行时确定性验证（gdb 硬件观察点 + 补丁实验）

**① 故障对象的真实内容（fault 现场实测，非静态推断）**

```
XHDCHAIN tls_idx=0 r12=0x80098ca58 table=0x101c181f50 field78=0x101b73b6e0 [field78+0x18]=0
  field78+0000 = 0x101bfc7990   (+0x08 = 0x101bfc7800)   (+0x10 = 0x101b70fc88)
  field78+0x18 = 0              ← 唯一缺失项
  field78+0x30 = 0x746c7561666544  ("Default", 内联短串)
  field78+0x40 = 0xff0000       (RGB 主题色)
```

`field78` 本身是**有效对象**（前 3 字段为合法指针，内含 `"Default"` 主题名与 `0xff0000` 色值），
**唯独 `+0x18` 为 0**。这否证了「整个渲染上下文未建立」的宽泛判断：缺的是一个具体子对象指针。

**② 硬件观察点证明"从未写入"**

在早期 HLE 入口 `ev_create_event_flag` 处（DMEM 已就绪）对 `field78+0x18` 下 gdb 硬件写观察点，
一路运行到 fault：**观察点从未触发**。即该字段在整个 GPU 初始化→资源加载→splash 隐藏期间
从未被写入，属于初始化路径缺失，而非竞态写坏或后续清零。

**③ 补丁实验确认 fault 性质**

gdb 停在 `0x610e71`，把 `rdi/rbx` 从裸 `0x2e8` 临时替换为合法 mmap 内存后继续：
fault 从 `0x610e71` 前移到 **`0x6113d5`**（同一 fault 函数 `0x614e30` 内另一处访问）：

```asm
6153d5: test %rdx,0x3e0(%rcx,%rax,1)   ; rcx=-0x78(%rbp)=同一 rdi；imul $0x450
614e71: movzbl 0xe566(%rdi),%ecx       ; 第一处：对象 +0xe566 位图
```

两处 fault 同一根因：`field78+0x18` 应提供一个约 **0xe566 字节（~58 KB）**、内含
`0x450` 字节步长结构数组的 DIVA 内部对象（疑似每帧/每场景资源状态位图）。任意零内存只能让
fault 前移，无法真正修复——必须找到负责分配填充该对象的 guest 初始化路径。

### 下一步（按优先级）

1. **定位 `field78+0x18` 的初始化责任方**：已知该字段从不被写。在对象 `field78` 首次出现时
   对其 `+0x18` 下观察点（需早于 `ev_create_event_flag`），或静态分析 `0x4f8f26` 调用者
   `0x4fceb0` 之前谁应填 `table[ctx].field78+0x18`。重点排查 GPU 路径上返回值被 stub 吞掉的
   调用点（某 HLE 返回 0 导致分配分支被跳过）。相关全局：`0x8704a0`（断言/内存表，运行时填充）、
   `table` 指针全局 `r12=&0x98ca58`（guest vaddr，文件偏移 `0x990a58`）。
2. **补 CUSA02908 Game Profile**：`gpu/games/game_profile.cpp` 目前仅 BloodborneProfile；
   日志确认走 generic 路径（`Game profile: none for CUSA02908`）；补 serial 与动态写入范围。
3. **真机验证**：本环境为 x86-64 + lavapipe 软件渲染，仅验证加载与逻辑闭环；
   图形正确性/帧率需在 Adreno + Turnip（`TU_DEBUG=sysmem`）真机验证。
   `pdxhd-aot` 侧已用离线 frame_render harness 渲出真实首帧与 SEGA logo，可作为画面对照。

---

## 5. 更新：0x610e71 fault 已修复（2026-12-10 晚）

外部 AI 提供补丁（提交 `7b9351e`），**根因确认并修复**：`sceKernelCreateEventFlag` 的 PS4 ABI 实现错误——
原实现把句柄当返回值（返回正数 id），正确 ABI 应把 64 位句柄写入 `*ef_out` 并返回 0。
错误实现导致游戏侧 `obj->ef=0`，后台线程首次 `sceKernelSetEventFlag(0,1)` 返回 `E_ESRCH` 直接退出，
永远走不到 `0x5c5c10→0x5cd080→0x5cd4b0` 去填充 `field78+0x18`（与 §4.5/§FINDINGS 定位的构造链吻合）。
补丁同时修正 `sceKernelWaitEventFlag` 的 timeout 为 32 位 `SceKernelUseconds`，并让 CPU-only
的 `sceVideoOutGetResolutionStatus` 兜底填 1920×1080@59.94Hz。

**实测验收**：重编 `runtime_events.c` + 重链 `bb-probe` 后跑 GPU 模式：
- `0x610e71` fault **0 次**（修复前稳定 1 次）；退出方式从 SIGSEGV(139) 变为 watchdog 超时(142)。
- 游戏推进到 splash 隐藏之后，创建了完整渲染线程体系（RenderPass CenterChar/Shadow/LeftEye…、
  RenderJobThread×7、ObjectCullingThread×6、diva_frame_worker×6）。
- 一次运行中 GPU 提交推进到 **tick 559**（`submitted 559`，`GPU at 558`）——证明真实 draw 提交闭环已打通。

**回归修复**：注册 DIVA X 为 active game profile（`divax_hd.cpp`）后，`diva_smooth_60 = !Game::Active()`
变为 false，导致 frame limit 掉到 0 FPS（修复前应显示 `DIVA smooth 60`）。已给 `Profile` 增加
`rhythm_60fps` 标志（DIVA X=true / Bloodborne 默认 false），`driver.cpp` 据此判断 smooth-60，
恢复 `frame limit 60 FPS (DIVA smooth 60)`。

**当前停点（新）**：渲染线程齐备、fault 消失，但本机多次运行大多停在 splash 隐藏后无持续 draw 提交
（仅一次推进到 tick 559）。疑似时序/等待敏感问题；frame limit 已恢复 60。统一定位记录见 `HANDOFF/FINDINGS.md`。

## 6. 诚实边界

- 已验证：引擎原生编译、镜像加载、导入 100% 解析、GPU 初始化、进入资源加载与渲染线程创建、
  `0x610e71` fault 已消除、一次运行 GPU 提交推进到 tick 559。
- 未达成：**稳定的持续画面与帧率**（本机多次运行渲染推进不稳定，多为 watchdog 超时）；
  lavapipe 软件渲染无法验证真实画质/帧率，需 Adreno + Turnip 真机确认。
- 不谎报为「完全可玩」。
