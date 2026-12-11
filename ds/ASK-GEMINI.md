# 向 Gemini 求助：影片 EOF 后 drain 阶段不收尾

> 给接手 AI（Gemini）的任务书。请先读完本文，再决定要不要改代码。
> **不要凭直觉打补丁**：本项目已有 20 条已证伪结论，见 `ds/07-踩坑与误判.md`。

## 0. 我需要你回答的问题（一句话）

PS4 游戏《初音未来 Project DIVA X HD》的 HLE 移植里，开场影片已经能正常解码、也能在 HLE 侧制造 EOF，
但 `movie->state` 从 1 → 2 → 3 后停在 state 3，**永远不写 5**，于是 `seqOpening` 状态 0x14 不结束。
请给出：**谁负责把 state 3 推到 5、它等的条件是什么、最小修复应该改哪里**。

---

## 1. 环境事实（不要重新发明）

- 仓库：`/workspace/pdxhd-aot`，GitHub：`https://github.com/Ziran123lst/DivaXHDAndroidAOT`
- 本机验证器：`out/bb-probe`（x86-64 guest 原生执行），**这台机器不是手机**。
- 手机沙盒不能执行任何二进制（app 私有目录 noexec、`/sdcard` noexec、Shizuku 不可用），
  所以不要建议「在手机上装工具再跑」。
- 运行需要 9.1 GB 游戏数据 + lavapipe + Xvfb；`ds/repro/README.md` 写清了能传/不能传的东西。
- 地址换算（踩过两次坑）：
  - gdb 断点 = `0x800000000 + guest vaddr`
  - `objdump -D -b binary` 的 `--start-address` 和它打印的 call 目标都是**文件偏移**
  - `文件偏移 = guest vaddr + 0x4000`
  - 例：`seqOpening::Update` vaddr `0x1d0750` → gdb `0x8001d0750` → objdump `0x1d4750`

---

## 2. 已经确认的事实（别再查一遍）

### 2.1 Decode 是好的

```
ALLOC_QUEUE 1 / CREATE_DECODER 1 / DECODE 209 / PICINFO 209 / FLUSH 1
```
约 80 秒、2.7 FPS，正好每渲染帧一次 Decode + 一次 GetPictureInfo。
Decode guest 返回地址 `0x800449142`；CreateDecoder 返回地址 `0x80044aa2a`。
**「Decode 从未调用」是旧结论，已推翻。**

### 2.2 影片文件读取是好的

`BB_MOVIE_IO=1` 实测：游戏用 `pread` 按 512 KB 顺序读 `/app0/rom/movie/opening.avc`：

```
MovieIO pread fd=4 pos=0 size=524288 off=0        n=524288 path=/app0/rom/movie/opening.avc
MovieIO pread fd=4 pos=0 size=524288 off=524288   n=524288 ...
```

`BB_MOVIE_MAX_BYTES=2097152` 让最后一次读取裁成 6144 字节，之后 `pread` 返回 0。
demuxer 确实看到 EOF，Decode 随之停止（`dec=0`）。

### 2.3 卡点

EOF 后采样（`ds/repro/gdb/e_after_eof.gdb`）：

```
SEQ state=0x14 movie=0x10192bfd80 mstate=1 dec=0
SEQ state=0x14 movie=0x10192bfd80 mstate=2 dec=0
稍后读对象：mstate=3, movie+0x10 的字节=1
```

`seqOpening` 状态 0x14 的逻辑（vaddr `0x1d0a0f`，文件偏移 `0x1d4a0f`）：

```
1d4a12  call 0x1d45e0          ; movie tick，每帧一次
1d4a31  mov  0xc(%rax),%ecx
1d4a34  cmp  $1,%ecx ; je 返回  ; state==1 playing
1d4a5f  cmpl $5,0xc(%rax)       ; state==5 finished -> 收尾
```

所以只要没人写 5，序列就永远停在 0x14。

---

## 3. 关键反汇编（请重点看这里）

### 3.1 movie tick（vaddr `0x1d05e0`，文件偏移 `0x1d45e0`）

state 1 → 2 → 3 的门槛：

| state | 门槛 |
|---|---|
| 1 | `movie+8 != 0` 时 `file 0x447730(global+0xc0)` 必须真；`movie+9 != 0` 时 `file 0x508690(0)` 必须真 |
| 2 | 要求 `movie+0x10` 字节非零，然后 `file 0x573510(movie+0x18)`，切 3 |
| 3 | `file 0x447810(global+0xc0, 0x573510(movie+0x18)*1000)`，然后 `file 0x4476d0(global+0xc0)`；为真则返回（停在 3），否则检查 `movie+9` 与 `file 0x508690(0)`，都通过后切 4 |

state 4/5 的写入点在同一函数里：

```
file 0x1d46e8: movl $5,0xc(%rbx)   ; 错误路径 A
file 0x1d46f1: movl $5,0xc(%rbx)   ; 错误路径 B
file 0x1d49fe: movl $5,0xc(%rbx)   ; 另一序列状态
```

### 3.2 两个门槛函数

`file 0x4476d0`（vaddr `0x4436d0`）：

```asm
mov 0x40(%rdi),%ecx
dec %ecx
cmp $4,%ecx
ja  return_0
mov $0x17,%al
shr %cl,%al
and $1,%al
ret
```
只有 `obj+0x40 == 4` 时返回 0；其余 2..6 返回 1。也就是说**它要求那个对象进入 state 4 才放行**。

`file 0x508690`（vaddr `0x504690`）：

```asm
cmp $2,%edi
jbe ok
xor %eax,%eax; ret          ; arg>2 -> false
ok:
mov 0x98e6b8(%rip),%rcx     ; 文件偏移 0x98e6b8 = guest 0x98a6b8
cmpb $0,0x24(%rcx,%rax,1)
je  false
call 0x5093e0
test %rax,%rax
je  false
mov %rax,%rdi
call 0x509e40              ; 返回值来自这里
ret
```
调用时 arg=0，所以它读全局数组的第 0 项 flag `+0x24`。

---

## 4. 我已经排除的东西

| 假设 | 证据 | 结论 |
|---|---|---|
| 影片文件坏 / 路径错 | `File trace` 显示打开成功，512 KB 顺序读 | 排除 |
| Decode 没调用 / 返回错 | 209 次 Decode，每次配 GetPictureInfo | 排除 |
| HLE 只绑定部分符号 | 10 个 videodec2 导入 185–194 全绑定 | 排除 |
| 看门狗误杀 | `alarm(--timeout)` 是整体超时，不是掉帧检测 | 排除 |
| 直接把 movie state 写 5 就能进标题 | 在第 5 帧强写 5，画面变黑但没有新分配/线程，标题没出现 | 不够，可能时机不对或漏了 drain |
| 强改 TaskLogo 状态 | `0xfc=0xe` 从状态 0 写入时 seqLogo 不放行；快进 AET 时间轴也没缩短 | 排除 |
| 68.8 MB/帧上传是主瓶颈 | 哈希跳过只省约 90 ms；降分辨率无效；进程占约 4 核 | 不是主因 |

---

## 5. 我需要你做的事（按顺序）

1. **先给假设排序**，不要直接改代码。至少覆盖：
   - H1：`file 0x4476d0` 检查的那个 `global+0xc0` 对象是谁、谁把它置成 4；
   - H2：`file 0x508690(0)` 的全局 flag 是什么、为什么 EOF 后不满足；
   - H3：state 4 的 handler 在哪个函数，谁真正写 `movie+0xc = 5`；
   - H4：HLE 的 `GetPictureInfo` / `Flush` 返回值语义不对，导致 drain 不结束。

2. **每个假设给一个最小验证实验**，写清：
   - gdb 断点地址（guest vaddr / gdb 地址）；
   - 要打印的字段（偏移）；
   - 预期结果如何区分 H1/H2/H3/H4。

3. **给出代码级修复建议**：
   - 优先改 HLE 契约（`src/runtime_videodec2.c` 或 `src/runtime_file.c`）；
   - 如果必须改 guest 内存，说明为什么这是唯一办法；
   - 明确哪些诊断开关要保留、默认是否开启。

4. **报告写到** `HANDOFF/REPLY-GEMINI-YYYYMMDD.md`，并在 `ds/05-当前状态与卡点.md`
   追加「Gemini 结论」小节。不要覆盖现有结论。

---

## 6. 现成工具

```sh
# 构建（GCC 12 会 -Werror 误报，用 clang）
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh

# 跑到影片阶段并制造 EOF
sh ds/repro/run.sh     # 另加 BB_MOVIE_MAX_BYTES=2097152 BB_MOVIE_IO=1

# 现成 gdb 脚本
ds/repro/gdb/d_vd2_trace.gdb       # 统计 videodec2 调用并打返回地址
ds/repro/gdb/e_after_eof.gdb       # EOF 后看 Decode/seqOpening/movie state
ds/repro/gdb/b_watch_movie.gdb     # movie+0xc 硬件观察点
```

证据原文在 `ds/repro/EVIDENCE.md`，日志摘录在 `ds/repro/logs/videodec2_trace.txt`。

---

## 7. 不要做的事

- 不要说「Decode 没调用」「白屏是渲染坏了」「68.8 MB 上传是主因」——都已证伪。
- 不要用 gdb 改 guest 内存当作最终修复；诊断可以，修复必须落到代码、可重复运行。
- 不要为了让画面过去而强写 `0xfc`、`movie+0xc`、`this+0xd1`——`ds/07` 有后果记录。
- 不要改游戏原始文件；必须替换时先备份、实验后还原。
- 不确定就写「待确认」，不要用「应该」「可能」掩盖。
