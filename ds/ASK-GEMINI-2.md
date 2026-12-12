# 向 Gemini 二次求助：片头卡在 movie state 3，如何正确发"音轨结束"事件

> 这是第二轮求助。第一轮（`ds/ASK-GEMINI.md`）我们解决了 H2 音频侧的一部分问题，
> 但片头仍未过。本轮我已用 gdb 把卡点追到**指令级**并纠正了几个早期误判。
> 请先看第 1 节的具体问题，再决定要不要深挖。**不要重复第 4 节已排除的方向。**

---

## 1. 我需要你回答的问题（一句话）

影片视频侧已完全 drain，音频侧的音轨对象**只收到"开始"事件、从未收到"结束"事件**，
导致完成回调不执行、`movie->state` 永久停在 3。
在这个 HLE 移植里，**正确的做法是让哪一段代码/哪个 HLE 在什么时机发这个"结束"事件**？
是 guest 自己在片头计时结束时发，还是某个 host HLE（Audio3d/NGS2/事件）通知？
如果是后者，具体是哪个函数、什么参数？

---

## 2. 环境（不要重新发明）

- 仓库：`/workspace/pdxhd-aot`，GitHub `Ziran123lst/DivaXHDAndroidAOT`，分支 main 最新 `7061592`。
- 本机验证器 `out/bb-probe`：x86-64 guest **原生执行**，guest 地址 == host 地址（gdb 可直接读写对象内存）。
- 不是手机环境；手机沙盒 noexec，别建议在手机上做。
- 运行需 9.1 GB 游戏数据 + lavapipe + Xvfb，方法见 `ds/repro/README.md`。
- 编译：`CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh`。
- **地址换算**：`guest = file_offset + 0x7ffffc000`。
  例：音频判定 file `0x509e40` → gdb `0x800505e40`；movie 状态机 file `0x1d45e0` → `0x8001d05e0`。
  注意：早期文档里"文件偏移 = guest vaddr + 0x4000"是错的，以本条为准。

---

## 3. 已确证的因果链（全部 gdb 动态实测，非推测）

### 3.1 movie 门控

`movie` 状态机（`file 0x1d45e0`）state=3 时每帧：
```
call 0x4476d0       ; 视频检查 -> 实测 al=0（视频已 drain，判定通过）
call 0x508690       ; 音频检查 -> 转 0x509e40
```
`0x509e40` 语义：`return (ch0->st70==1) || (ch0->st74==1)`。
三点探针实测：`VID state40=4 eof3da=1 q330=0`（视频 OK），`AUD st70=0 st74=1`（音频挡住）。
`jne` 使 state 不写 4 → 标题不出现。

### 3.2 st74 的来源

`st74` 由 guest 函数 `0x50a060`（每帧）重算，来源 `0x5b15a0` 读音轨 holder 的 `+0x10` 状态。
实测 `holder+0x10 = 3`（播放中）→ st74=1。
对象链（每次运行地址变）：`ch0 → +0x30 → +0x10 → +0x70 = holder`；本轮 `ch0=0x101cd300a0, holder=0x101ead7fc0`。

### 3.3 决定性证据：+0x14 事件计数器只收到"开始"、从未收到"结束"

holder 的 `+0x14` 是**事件计数器**。tick 函数 `0x5b2470`（guest `0x8005ae470`）：
```
r15d = holder+0x14;  holder+0x14 = 0
if r15d==2: call 0x5b1f00 -> holder+0x10=4 (Normal Finished)  <- 正常收尾
if r15d==1: holder+0x10=1, call 0x5b1ff0, holder+0x10=2      <- 准备转换
if r15d==0: 无动作
```
在**全部 7 个写 +0x14 的位置**下断点，跑完整影片阶段，音轨 `0x101ead7fc0` 轨迹：
```
写0 (初始化) ×2
写1 ("开始"事件, file 0x5b1e98) ×1
tick 读+清零 (file 0x5b24a8) ×546
写2 ("结束"事件) ×0     <- 关键
```
对 `holder+0x14` 下硬件写观察点：影片全程零写入。
=> 音轨从未收到"结束"事件，状态机停在 3。

### 3.4 为什么没有"结束"事件

`opening.ogg`（2,284,429 字节）走 **pread**（不是 read），每次 2048 字节；
实测读到 `off=2282381`（接近 EOF）后回绕到 `off=3885` 重新读——**BGM 被无限循环**。
（有一版 `BB_OGG_LOOP_EOF=1` 实验性代码：检测 offset 回绕时返回一次 EOF，尚未验证出结果。）
ogg 被打开两次。截断开关 `BB_MOVIE_AUDIO_MAX_BYTES` 因反复 open/seek 无法命中 EOF。

---

## 4. 已排除 / 踩过的坑（**不要重复**）

1. **补 NGS2 三个导入 + Audio3d 八个导入**：STUB 全消、`SystemRender` 输出 non-silent，
   但片头仍卡。这些是真修复（已合入），但不是本卡点的解药。
2. **VAGp 波形解析**：已实现，VoiceControl 错误消失，仍不解决。
3. **`VoiceGetState`/`VoiceGetStateFlags`**：从未被调用，st74 不来自 NGS2 查询。
4. **改 `holder+0x14` 判定 / 恒返回"音频已停"**：三个二进制补丁全部试过，均失败/无效（见第 5 节）。
5. **单写 `holder+0x14=2`**：gdb 手动写后仍未过，说明"结束事件"还带别的配套状态，不是单个字段。
6. **终态是 5**：错。movie 正常终态是 4；5 是错误态。
7. **`--patches`（BBPATCH2）**：本机 NAT 执行模式下写不到实际运行的代码，补丁无效。别建议用 patch 文件。
8. **"watchdog 死锁"**：多数是 `--timeout N` 到期假象（`alarm(timeout_seconds)`），用 `--timeout 0` 禁用。
9. **`BB_MOVIE_AUDIO_MAX_BYTES` 截断 ogg**：游戏反复 open/seek，累计截断失效。

---

## 5. 我试过的三个补丁（都失败，原因已查明）

| 补丁 | 结果 | 原因 |
|---|---|---|
| tick `cmp $2`→`cmp $0` | 卡住 | 全局影响所有音轨 |
| `0x509e40` 恒返回 0 | 卡在启动 | 该函数启动阶段被复用 |
| movie 调用点 `0x1d46d6` 恒返回 0 | 无效 | `--patches` 在 NAT 模式写不到执行代码（第 4.7 条） |

关键教训：这些判定函数在启动阶段被复用，任何"恒返回已停"的全局改动都会破坏启动。
必须**只针对影片音轨对象、在正确时机、发完整结束事件**。

---

## 6. 我需要你给的具体东西

1. **判断**：正常情况下（原版 PS4 / shadPS4 / 其他 DIVA 移植），片头 BGM 循环时，
   "停止音轨"是谁触发的？是 seqOpening 在视频 drain 后主动 stop，还是音频系统自己在某个计时点结束？
2. **定位**：在 guest 代码里，哪个函数负责写 `holder+0x14=2`（或调用等价的"音轨结束"回调）？
   我已知写2的三条路径 `file 0x5b1dbd/0x5b20d1/0x5b26f8` 都没有直接调用者（疑似 vtable 间接），
   且整场零命中。请帮我理清它们的调用链或等价入口。
3. **修复**：在本 HLE 移植里，最小改动应该改哪里？
   我倾向在 `src/runtime_file.c` 的 `do_pread` 检测 ogg 回绕时做点什么，
   但不知道该发什么信号、怎么发给 guest。如果你认为应该在别处（比如补某个 HLE 完成回调），请明确指出文件和函数。
4. **约束**：修复必须落在 host 侧 HLE 代码（`src/*.c`），能用 `--patches` 的改 guest 方案在本环境不可行。
   gdb 改内存只能用于诊断，不能作为交付。

---

## 7. 参考文件

- 完整证据链：`ds/repro/EVIDENCE.md` §8–§12（含每次断点实测数据、所有地址、补丁测试记录）
- 第一轮求助与回复：`ds/ASK-GEMINI.md`、`doubao/evidence/REPLY-GEMINI-20261211.md`
- 当前状态与卡点：`ds/05-当前状态与卡点.md`
- 踩坑与误判（20+ 条）：`ds/07-踩坑与误判.md`
- 移交包：`doubao/README.md` §0（最新进展）、`doubao/evidence/EVIDENCE.md`

---

## 8. 追问：你给的方案已实现，回调触发了但播放时间不推进（2026-12-12 晚）

按你的方案实现了 3 处改动（提交 `df07d2a`）：Callback case 保存回调、Render 记录完成块、
SystemRender 用 `guest_cpu_call` 派发。

**一个关键坑（已解决）**：直接调用 `pc.handler(&info)` 时 `0x8005b5620` 断点**零命中**；
改用 `guest_cpu_call((uintptr_t)handler, 1, &arg)` 后 `0x8005b5620` **命中 6000+ 次**。
所以 guest 回调必须通过 guest_cpu_call 进入（guest 栈/TCB）。

**新卡点**：回调虽然命中，但 `holder+0x14=2`（`0x8005ae6f8`）仍 0 命中，st74 未归零。
追踪 callbackData 对象 `0x101eadcec8`（CB#1/#2000/#5000 三次内容完全相同）：
```
+0x08 voiceHandle=0x208, +0x48=0x485d4200, +0x50=0x4861a790
```
反汇编回调 handler body（注意 `0x5b5620` 处字节是乱的，函数体实际在 `0x5b5630`）：
```
5b5641: mov %rcx,%r12      (第4参数)
5b564b: mov %rdx,%r14      (第3参数)
5b564e: mov %rsi,%r15      (第2参数)
5b5654: mov %rdi,%rbx      (第1参数)
5b5657: test %r15,%r15; je 0x5b571d (早退)
5b5667: test %r14,%r14; je 0x5b571d (早退)
5b5670: mov 0x48(%rbx),%r13
5b569c: call 0x5b6d10       (传 rdi=&local, rsi=r15, rdx=r14)
```

**问题**：这个 handler 期待 **4 个参数**（rdi/rsi/rdx/rcx 都非0才走完整路径），
但 NGS2 SDK 的 `OrbisNgs2VoiceCallbackHandler` 是单参数 `void(*)(const Info*)`。
我只用 guest_cpu_call 传了 1 个参数 → rsi/rdx=0 → handler 早退 → 时间不推进。

**请明确**：
1. `0x5b5620`（或实际 body `0x5b5630`）这个 handler 的 4 个参数**分别是什么**？
   是 SDK thunk 解包后的 (voiceHandle, flag, data, dataSize)，还是别的？
2. 正确的派发方式：应该给 guest_cpu_call 传几个参数、每个参数填什么？
   （我猜可能是 `guest_cpu_call(handler, 4, {info_ptr, cbData, flag, ...})`，但不确定顺序）
3. 或者：这个 handler 根本不是标准 NGS2 回调入口，注册时传的 function pointer
   需要经 `guest_cpu_host_function` 转换？我是否调用错了地址？
