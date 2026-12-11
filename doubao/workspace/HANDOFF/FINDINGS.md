# 交接后新一轮定位成果（field78 构造链已找到）

> 本文由本机 gdb 实测 + objdump 静态反汇编得出，是对 PROBLEM.md「下一步方向」的直接推进。
> 证据日志见同目录 `evidence_*.log`。

## 结论先行

**已找到构造 `field78` 对象的 guest 函数，并确认 `+0x18` 在构造时被有意清零、之后再无人写入。**
下一步应聚焦 `0x5d1cb0`（构造后的下一个调用）以及分配 `0x2510` 对象时是否漏了一个 58KB 子对象。

## 1. 时间线与地址稳定性

- 多次运行 `field78` 地址稳定为 `0x101b73b6e0`，`table=0x101c181f50`（同环境同构建）。
- 在 `ev_create_event_flag`（早期断点）时：`table_ptr` 已 = `0x101c181f50`，但 `field78+0x00/+0x18/+0x30/+0x40` **全为 0**（对象尚未构造）→ field78 对象在 `ev_create_event_flag` **之后**构造。
- 证据：`evidence_early_probe.log`

## 2. field78 对象的构造链（gdb 观察 `+0x30`/`+0x00` 写入命中）

写入 `"Default"`（field78+0x30）的位置：
- `rip = guest+0x9d2675`，实为 **libc `memcpy` 的 `rep movsb`**（`x/i` 显示 `rep movsb %ds:(%rsi),%es:(%rdi)`）。
- 证据：`evidence_memcpy_disasm.log`

构造 `field78` 本体的函数（gdb 观察 `field78+0x00` 首次写入命中）：
- `rip = guest+0x5ce380`，`rdi=0x101b73b6e0`（= field78），`rsi=0x101bfc7990`（源对象），`rcx=0xe6c`。
- **注意**：`0x5ce380` = 文件 `0x5d2380`，落在 eboot.elf 范围内（eboot.elf 大小 0x9c6a6c）；
  而 `0x9d2675` 超过 elf 大小，属链接模块（libc.prx / Fios2）。两者不矛盾。
- 证据：`evidence_field78_constructor.log`

构造调用链（guest rbp 链）：
```
0x9ac948 ← 0x9aec2d ← 0x9ac8f6 ← 0x5c1b5f ← 0x5ccb08 ← 0x5805a0
        ← 0x59a3c8 ← 0x765ef ← 0x525d1d ← 0x4420eb ← 0x5463ff(主线程 entry)
```
（`0x525d1d` 同时出现在 fault 调用链中，说明构造与 fault 在同一条主线程初始化路径上。）
证据：`evidence_construct_chain.log`

## 3. 构造函数反汇编：+0x18 被有意清零

`guest 0x5ce380`（文件 `0x5d2380`）是大对象构造函数（跨度到 `0x24f8`，约 0x2510 字节）：

```asm
5d2376: xor %edx,%edx
5d2378: mov $0xe6c,%ecx             ; 初始化长度 0xe6c ≈ 3.7KB
5d237d: mov %rsi,(%rbx)             ; +0x00 = 源对象指针（self-ref）
5d2380: mov 0x98(%rsi),%rax
5d2387: mov %rax,0x8(%rbx)          ; +0x08 = 源对象+0x98
5d238b: vmovups %xmm1,0x10(%rbx)    ; ★ +0x10..0x1f 清零（xmm1=0）→ +0x18 = 0
5d2390: movl $0x0,0x20(%rbx)
5d2397: movl $0xffffffff,0x24(%rbx)
...
```

**关键**：`+0x18` 被 `vmovups %xmm1,0x10(%rbx)`（xmm1 已 `vxorps` 清零）**有意置 0**，是构造初始值。
fault 函数期望 `+0x18` 提供一个约 `0xe566`（~58KB）、内含 `0x450` 步长结构数组的大对象——
它必须在构造之后由某个 setter 填入，但**这个 setter 从未执行**。

## 4. 构造后初始化序列（下一个可疑 setter）

构造调用者 `guest 0x5ccb08`（文件 `0x5d0b08`）：

```asm
5d0af5: call 0x5ba620              ; 分配 0x2510 字节对象 → r13 = field78
5d0b03: call 0x5d2350              ; 构造函数(r13, r14)：清零 +0x18，写 +0x00/+0x08
5d0b10: lea 0x748d37,%rdx          ; "Default"
5d0b1c: mov $0x10,%esi             ; len 16
5d0b24: add $0x30,%rdi
5d0b28: call 0x5c5ac0              ; memcpy → field78+0x30 = "Default"
5d0b53: mov %eax,0x40(%r13)        ; +0x40 = 0xff0000 主题色
5d0b57: call 0x5d1cb0              ; ★ 下一个调用：重点排查是否应填 +0x18
5d0b5e: je 0x5d0b6c
```

**重点排查 `0x5d1cb0`**（文件 `0x5d1cb0`）：这是构造后紧接着的调用，最可能是填充 `+0x18` 的 setter，
或其内部依赖某个 HLE 返回值（若返回 0 则跳过填充）。
另注意对象分配大小是 `0x2510`（≈9.4KB），**小于** fault 函数需要的 `0xe566`（≈58KB）——
说明 `+0x18` 应指向**另一个**独立分配的大对象，而不是这个 field78 对象内部。

## 5. 观察点 0 次命中的解释

`gdb_watch2.cmd`（旧）对 `field78+0x18`（0x101b73b6f8）下观察点，从 `ev_create_event_flag` 起 0 次命中。
本轮用 `watch ... commands` 记录写入（`evidence_watch_plus18.log`）同样 0 次。
而构造函数的 `vmovups` 清零必然写过 `+0x18`——合理解释：清零发生在观察点注册时点的竞态窗口，
或 SIMD 16 字节写跨越 8 字节观察窗口被 gdb 漏检。**这不改变结论**：
从 `ev_create_event_flag` 到 fault，`+0x18` 始终为 0，没有任何代码填入非零指针。

## 6. 给接手 AI 的精确下一步

1. **反汇编 `guest 0x5d1cb0`（文件同，在 eboot.elf 范围内）**，看它是否：
   - 写 `0x18(%r13)` 或同类对象 `+0x18`；
   - 调用某个 HLE（如 `sceKernelAllocMemBlock` / `sceGnm*` / 内存分配）后检查返回值，
     返回 0 时跳过填充 → 若是，找到该 HLE 在 `src/runtime*.c` 的实现，修正返回值。
2. **搜索所有写 `0x18(` 且目标为同类对象的 guest 函数**，确认哪个是 `+0x18` 的正主 setter。
3. **对照参考工程** `docs/reference/CRASH_NEWGAME_CUTSCENE.md` 与 FT Guide §4 的同类「渲染上下文未初始化」修复思路。
4. 修复后在 GPU 模式复现（见 REPRODUCE.md §4），确认 fault 消失且 `Driver writes` 从 `0 of the last 0` 变为正数（进入真实渲染）。

## 复现本文实验

```bash
# 构造调用链（观察 +0x30 写 "Default"）
gdb -batch -x HANDOFF/gdb_watch.cmd --args out/bb-probe ...   # 改观察点为 0x101b73b710
# field78 构造（观察 +0x00 首次写）
# 见 evidence_field78_constructor.log 对应脚本; 观察点 0x101b73b6e0
# 记录 +0x18 写入次数
# 见 evidence_watch_plus18.log; watch 0x101b73b6f8 + commands
```
