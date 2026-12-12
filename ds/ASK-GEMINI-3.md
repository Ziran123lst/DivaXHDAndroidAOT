# 向 Gemini 三次求助：Android 真机启动早期 guest fault `0x555370`（空指针自引用）

> 前两轮（`ds/ASK-GEMINI.md`、`ds/ASK-GEMINI-2.md`）解决的是片头卡在 `movie->state=3`，
> 已由提交 `df07d2a`（NGS2 `VoiceParamId::Callback` 保存 + `guest_cpu_call` 单参数派发）解决。
> **本轮是一个新问题**：Android 真机上游戏在到达片头之前、刚创建完线程就崩溃。
> PC 验证器从不出现这个 fault。请先看第 1 节，再决定深挖方向。**不要重复第 7 节已排除的方向。**

---

## 1. 我需要你回答的问题（一句话）

Android 真机（AOT、**native-code-only** 模式）上，游戏在启动早期发生 `guest fault at 0x555370`，
PC 验证器（guest 原生执行）不复现。反汇编看是 C++ 容器节点自链接写入 `[rax+8]`，而 `rax=0`。
**根因是哪个 host HLE / 初始化路径没把对象字段初始化好？host 侧最小修复应改哪里？**

---

## 2. 环境差异（这是本轮的核心，两个平台行为不同）

| 维度 | PC 验证器（能跑通片头） | Android 真机（本轮崩溃） |
|---|---|---|
| guest 执行 | x86-64 guest **原生执行**，guest addr == host addr，gdb 可直接读写对象内存 | AOT **native-code-only**：`libbbaot.so` 57134 units；`native code only: a miss ... stops the game` |
| GPU | lavapipe / llvmpipe | Turnip Adreno 735，Vulkan 1.4.363 |
| guest 代码字节可见性 | 镜像映射在内存，guard 能 `memcmp` 并安装 | guard 读到**全 0**，全部 `not installed`（见 §4.2） |
| 该 fault | **从不出现**（历史唯一 fault 是 `0x610e71`，已由 `7b9351e` 修复） | 启动早期必现 `0x555370` |
| kernel time STUB | 日志里没有 | 多出 3 个未解析 STUB（见 §4.3） |

结论：这不是 PC 上那个已修的 fault，是 **Android / AOT 模式特有**的新问题。

---

## 3. 地址换算（两个平台通用，避免混淆）

- guest vaddr（文档/日志里的偏移，如 `0x555370`）= 反汇编用的 guest 偏移
- 文件偏移 = guest vaddr + `0x4000` → `0x555370 + 0x4000 = 0x559370`
- gdb 地址 = `0x800000000` + guest vaddr = 文件偏移 + `0x7ffffc000`

自检：`0x559370 + 0x7ffffc000 = 0x800555370 = 0x800000000 + 0x555370` ✓
（`ds/ASK-GEMINI-2.md` §2 说的 `guest = file_offset + 0x7ffffc000` 与本条一致。）

---

## 4. 日志证据

本次日志全文（未删改）已随仓库提供：

- `ds/repro/logs/diva-boot-android-fault.txt`（21063 B）
- `ds/repro/logs/bbpresent-diag-android.txt`（728 B）

### 4.1 fault 本体（`diva-boot-android-fault.txt` 第 203–225 行）

```
Guest fault (signal 11) at guest offset 0x555370, address 0x4
  GPR rax=0 rcx=0 rdx=0x7fd3bf2a80 rbx=0x10045c15c0
  GPR rsp=0x80d50ea70 rbp=0x80d517c40 rsi=0x10045be300 rdi=0x10045c15c0
  GPR r8=0x10046093f0 r9=0x100460940c r10=0x1 r11=0x80127e648
  GPR r12=0 r13=0 r14=0 r15=0x6050658488
  frame[0] pc=guest+0x555370 ret=guest+0x551e80 (fp=0x80d517c40)
  frame[1] pc=guest+0x551e80 ret=guest+0x55811d
  frame[2] pc=guest+0x55811d ret=guest+0x1f24c0
  frame[3] pc=guest+0x1f24c0 ret=guest+0x1f2e89
  frame[4] pc=guest+0x1f2e89 ret=guest+0x1f97f7
  frame[5] pc=guest+0x1f97f7 ret=guest+0x77953f
  frame[6] pc=guest+0x77953f (入口 0x779500 附近)
AOT: fault at host pc 0x7ba1199000 (in a unit), guest rsp ..., rip 0x8006593bf, depth 1
AOT: unit +0x555370, offset 0x1dc in it
```

fault 前刚发生：NGS2 `SystemCreate`/`RackCreate`、大量 `SoundCue` 线程、
5 个 `renderer_worker` 线程创建，以及 9 次 GPU driver write。fault 发生在主线程 `tid 30550`。

### 4.2 guard / patch 全部失效（第 75–80 行）

```
Frame rate: hooks off (the pacer's mode (0x203493d) is not the expected code)
Guest guards: blur-kernel sample clamp not installed: +0xbbc3e0 is not the expected code (00 00 00 00 00 00 )
Guest guards: GX command node guard not installed: +0x2199310 is not the expected code (00 00 ...)
Guest guards: effect initialization not installed: +0xebbc86 is not the expected code (00 00 ...)
Guest guards: GX occlusion query guard not installed: +0xe2f134 is not the expected code (00 00 ...)
Engine fixes: ... not installed (other code there)
```

源码 `gpu/shim/bbport_engine_fixes.cpp:148` 用 `memcmp(image_base + offset, code, len)` 检查，
读到全 0 说明 **AOT native-code-only 模式下 guest 代码段没有以原始 x86-64 字节映射**，
所有基于原始字节的 hook/patch 都装不上。

### 4.3 三个 PC 侧没有的 STUB（都返回 0）

```
STUB import: 0NTHN1NKONI#m#I  (sceKernelConvertLocaltimeToUtc)      arg0=0x4d1e6e80
STUB import: -o5uEDpN+oY#m#I  (sceKernelConvertUtcToLocaltime)      arg0=0x6050658488
STUB import: hHrGoGoNf+s#p#F  (sceSysmoduleLoadModuleInternalWithArg) arg0=0xd7
```

`unresolved()` 在 `BB_IMPORT_STUBS` 下返回 0（`src/probe.c:180`）。NID 由 shadPS4 字典解析：
`-o5uEDpN+oY` = `sceKernelConvertUtcToLocaltime`，`hHrGoGoNf+s` = `sceSysmoduleLoadModuleInternalWithArg`。

### 4.4 presenter 诊断（`bbpresent-diag-android.txt` 全文）

```
frame 1 SHOW idx=0 ... frame 5 SHOW idx=1   ← 前 5 帧正常
on_complete #1..#5 (release ...)
setSurface: null surface   ← 连续 3 次
```

说明 native 进程 fault 后 Activity 被销毁，不是 presenter 本身的问题。

---

## 5. 反汇编证据

guest 镜像 `0x555370`（文件偏移 `0x559370`，`eboot.elf`）：

```asm
559352: test   %rax,%rax
559355: jne    0x55949c
55935b: mov    0x10(%r14),%rax     ; rax = 对象 +0x10 字段
55935f: lea    0x8(%r14),%rdi
559363: mov    0x8(%rax),%rsi      ; 若 rax=0 → 读 [0x8]
559367: call   0x55eae0            ; 递归：cmpb $0x0,0x19(%r15) = 红黑树节点颜色位
55936c: mov    0x10(%r14),%rax
559370: mov    %rax,0x8(%rax)      ; ← fault 点：若 rax=0 → 写 [0x8]
559374: mov    0x10(%r14),%rax
559378: mov    %rax,(%rax)
55937f: mov    %rax,0x10(%rax)
559383: movq   $0x0,0x18(%r14)
```

这是 C++ 容器（`std::_Rb_tree` 之类）节点插入后的**自链接**代码：新节点的 parent/left/right 指回自身/父节点。
`rax` 来自 `[r14+0x10]`，为 NULL 时 self-link 崩溃。调用者 `0x55eae0` 的 `cmpb $0x0,0x19(%r15)`（节点颜色位）佐证这是红黑树操作。

---

## 6. 强线索与疑点（请帮我判断哪个是真因）

**线索 A（强，但未证实因果）**：fault 时 `r15 = 0x6050658488`，**正好等于** `sceKernelConvertUtcToLocaltime` STUB 的 `arg0`。
`r15` 是 callee-saved 寄存器，可能只是跨调用保留了旧值，也可能就是那条路径的对象指针。

**线索 B**：三个 kernel time / sysmodule STUB 作为空桩返回 0 且不写输出参数。
注意 `sceSysmoduleLoadModuleInternalWithArg` 在 shadPS4 语义里成功也可能返回 0，"返回 0"未必是错误。
但 `sceKernelConvertUtcToLocaltime(utc, local, tz)` 作为 STUB 不写 `local`，guest 拿到未初始化时间结构是否会导致后续对象字段为 NULL？

**疑点 C（需要你解释）**：日志报 `address 0x4`，但 `mov %rax,0x8(%rax)` 空指针写应访问 `0x8`；
且 `rip 0x8006593bf` → vaddr `0x6593bf` 与日志报的 `guest offset 0x555370` 不一致，
AOT 还报 `unit +0x555370 offset 0x1dc`。按 `vaddr+0x4000` 反汇编 `0x6593bf` 落在数据段（乱码）。
我的判断是：AOT 模式下 guest 内存里的代码字节布局与镜像文件不同，所以 rip 不能直接套文件偏移换算；
**以日志的 `guest offset 0x555370` 为准**，但 `0x1dc` unit 偏移带来歧义。请确认这个判断。

**疑点 D**：这是启动早期、从入口 `0x779500` 下来的调用链（`0x1f97f7 → 0x1f2e89 → 0x1f24c0 → 0x55811d → 0x551e80 → 0x555370`），
低位地址（如 `0x1f24c0`）看起来在 libc / 静态初始化区。是否与 C++ 全局对象构造顺序有关？

---

## 7. 已排除 / 不要重复

1. **片头 P0（`movie->state=3`）已解决**（`df07d2a`），本轮在它之前就崩了，无关。
2. **PC 上那个 `0x610e71` fault** 已由 `7b9351e`（`sceKernelCreateEventFlag` ABI）修复，与 `0x555370` 无关。
3. **guard 地址与 fault 地址不同**（guard 在 `0xbbc3e0` 等，`0x555370` 是容器代码），guard 缺失不是直接因果，但可能是同一"代码段不可见"根因的表现。
4. **`--patches` / BBPATCH2**：本机 NAT 执行模式写不到实际运行代码，无效。
5. **`--timeout N` 到期**会产生 `STOP: watchdog timeout`，不等于死锁；用 `--timeout 0` 禁用。
6. **不要硬写 guest 内存 / 对象状态当修复**（如强写 `movie->state`），诊断可以，交付必须落 host 侧代码。
7. **不改游戏原始文件，不提交游戏数据/密钥**。

---

## 8. 我需要你给的具体东西

1. **根因判断**：`0x555370` 这个红黑树节点 self-link 空指针，最可能是哪个 host HLE / 初始化路径没把对象（`/[r14+0x10]` 指向的节点或它的容器头）初始化好？§6 的线索 A / B / D 哪个方向对？
2. **STUB 处理**：`sceKernelConvertUtcToLocaltime` / `sceKernelConvertLocaltimeToUtc` 作为空桩不写输出，是否足以导致这个崩溃？正确的 host 实现应该写哪些字段？`sceSysmoduleLoadModuleInternalWithArg(arg0=0xd7)` 应该返回什么、是否需要真的加载模块？
3. **AOT 代码段不可见**：§4.2 的 guard 全失效是否与本 fault 同源（guest 代码段没映射成原始字节）？如果是，host 侧该怎么让 guest 代码字节可见 / 或让 guard 走 AOT 路径？
4. **本机复现**：我这边验证器卡在 SDL3 窗口初始化（`Failed to initialize SDL video: x11 not available`，但单独测 `SDL_InitSubSystem(SDL_INIT_VIDEO)` 返回 ok），给一个**不依赖窗口 / headless** 的复现方法，让我能在本机实测修复（真机我这边跑不了）。
5. **修复落点**：明确改哪个文件 / 函数（`src/*.c` 等 host 侧 HLE），以及验证到什么现象才算修好（预期：越过 `0x555370`，继续走到片头 / 标题）。

---

## 9. 参考文件

- **本轮日志**：`ds/repro/logs/diva-boot-android-fault.txt`、`ds/repro/logs/bbpresent-diag-android.txt`
- 前两轮求助与回复：`ds/ASK-GEMINI.md`、`ds/ASK-GEMINI-2.md`、`doubao/evidence/REPLY-GEMINI-20261211.md`
- 片头修复提交：`df07d2a`（NGS2 Callback）；早期 fault 修复：`7b9351e`（EventFlag ABI）
- 地址换算与反汇编速查：`ds/04-调试手册.md` §1 / §4
- 已排除的误判（20+ 条）：`ds/07-踩坑与误判.md`
- 当前状态与卡点：`ds/05-当前状态与卡点.md`；证据总链：`ds/repro/EVIDENCE.md`
- 关键源码：`src/probe.c`（`unresolved`）、`gpu/shim/bbport_engine_fixes.cpp`（guard `memcmp`）、
  `gpu/shim/bbport_frame_rate.cpp`（pacer hook）、`src/runtime_rtc.c`（RTC 转换实现参考）
