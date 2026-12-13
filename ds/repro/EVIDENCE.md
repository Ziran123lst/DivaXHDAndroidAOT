# 已证事实（2026-12-11 复核）

> 只写有日志/反汇编/采样支撑的结论。推断一律标注「推断」。

## 0. 一条必须知道的更正

**「`sceVideodec2Decode` 从未被调用」是错的。** 用 `ds/repro/gdb/d_vd2_trace.gdb` 追踪：

```
ALLOC_QUEUE     1
CREATE_DECODER  1
DECODE        209      <- 每个渲染帧 1 次
PICINFO       209      <- 每次 Decode 后 1 次
FLUSH           1
```

时间窗约 80 秒、帧率 2.7 FPS，正好一帧一次。Decode 的 guest 调用者返回地址 `0x800449142`（vaddr `0x449142`），
`decoder=0x271f6640`。CreateDecoder 的返回地址 `0x80044aa2a`（vaddr `0x44aa2a`）。

所以影片阶段不是死锁，而是**正常解码 + 黑帧 + 2.7 FPS 导致片长被拉长 20 倍以上**。
之前那次「断点 0 命中」是因为观察窗口没覆盖到（或断点设在了未命中的符号上）。

## 1. 导入表结构（静态，可复现）

新增开关 `BB_IMPORT_CALLS=<子串>`（`src/probe.c`），启动时打印匹配导入的索引、GOT 槽与所有引用该槽的 `call/jmp`：

```
IMPORT idx=185 got=+0x86ce40 eD+X2SmxUt4#L#M (sceVideodec2AllocateComputeQueue)
IMPORT idx=186 got=+0x86ce48 CNNRoRYd8XI#L#M (sceVideodec2CreateDecoder)
IMPORT idx=187 got=+0x86ce50 852F5+q6+iM#L#M (sceVideodec2Decode)
IMPORT idx=188 got=+0x86ce58 jwImxXRGSKA#L#M (sceVideodec2DeleteDecoder)
IMPORT idx=189 got=+0x86ce60 l1hXwscLuCY#L#M (sceVideodec2Flush)
IMPORT idx=190 got=+0x86ce68 NtXRa3dRzU0#L#M (sceVideodec2GetPictureInfo)
IMPORT idx=191 got=+0x86ce70 RnDibcGCPKw#L#M (sceVideodec2QueryComputeMemoryInfo)
IMPORT idx=192 got=+0x86ce78 qqMCwlULR+E#L#M (sceVideodec2QueryDecoderMemoryInfo)
IMPORT idx=193 got=+0x86ce80 UvtA3FAiF4Y#L#M (sceVideodec2ReleaseComputeQueue)
IMPORT idx=194 got=+0x86ce88 wJXikG6QFN8#L#M (sceVideodec2Reset)
CALLSITE +0x6483e0 jmp sceVideodec2Decode
```

- 10 个 videodec2 导入连续排在 185–194。
- 每个导入只有**一个** PLT 桩（`jmp [GOT]`），桩在 image `+0x6483c0..+0x648450`。
- **桩地址在镜像里没有任何 `call`、`lea`、8 字节指针引用**（已用三种扫描确认）。
  → 推断：游戏在运行时按 NID 动态解析函数指针再调用，静态找不到调用者。
- 因此「谁调用 Decode」只能动态回答（见第 0 节），静态扫描是死路。

## 2. TaskLogo 状态机尾部（guest `0x2a6850`）

| 状态 | 行为 |
|---|---|
| 0x8 | 等 `sega_out` 播完（`0x38c3e0`），再 `0x38c240` 播 `logo_all`，取 `crypton_out` 标记帧 390.0 存 `0xf4`，切 0x9 |
| 0x9 | `AetPlayer::GetCurrentFrame()` >= `0xf4` → 切 0xa |
| 0xa | `AetPlayer::IsFinished()`（`0x3903e0`）→ 调 `0x5d310` → 切 0xb |
| 0xb | `0x5d350()` 返回 0 → 切 0xc |
| 0xc | `0xf4` 当倒计时：`0xf4 -= xmm0`，减到 <=0 置 `-1.0f`；下一帧 `0x5d350()` 返回 0 → 切 **0xe** |
| 0xe | 终态（`seqLogo` 的 `TaskLogo::IsFinished()` 才会放行） |

**实测**：在状态 0 直接写 `0xfc=0xe` 后，`seqLogo` 并没有放行（等 200 秒也没进影片阶段）。
说明 `seqLogo` 除了 `IsFinished()` 还有别的门槛（推断：`0x5d310/0x5d350` 里的资源/淡入状态）。
→ 结论：不要用「直接写终态」跳过 logo，要跳就快进 AET 时间轴（`c_a_skip_logo_fast.gdb`）。

## 3. seqOpening 状态 0x14（guest `0x1d0a0f`）

```
1d0a0f  mov  %rbx,(%r15)        ; *r15 = movie
1d0a12  call 0x1d05e0           ; movie tick（每帧一次）
1d0a17  movl $0x14,0x10(%r13)   ; 序列状态 = 0x14
1d0a1f  mov  (%r15),%rax
1d0a22  test %rax,%rax ; je 0x1d0a78      ; movie == NULL -> 0x1e
1d0a27  cmpb $0,0xd1(%r14) ; jne 0x1d0a68 ; 外部要求结束 -> 收尾
1d0a31  mov  0xc(%rax),%ecx
1d0a34  cmp  $0x1,%ecx ; je 0x1d0a92      ; state==1 (playing) -> 直接返回
1d0a39  test %ecx,%ecx ; jne 0x1d0a5f     ; state!=0 -> 查 ==5
1d0a3d  cmpb $0,0x9(%rax) ...             ; state==0 且 movie+9 != 0 时的额外等待
1d0a5f  cmpl $0x5,0xc(%rax) ; jne 0x1d0a78
1d0a68  call *0x10(%rax)                  ; vtable[2](this, 2) -> 收尾
```

- `movie->state`：`0` 初始、`1` 播放中、`5` 结束。
- `1` 时每帧直接返回，所以**只要播放器不把 state 推到 5，序列就永远停在这里**。
- `movie` 指针来自 `seqOpening(this) + 0xc8`。

## 4. movie tick（guest `0x1d05e0`）子状态机

| state | 门槛 |
|---|---|
| 1 | `movie+8 != 0` 时 `0x447730(obj+0xc0)` 必须为真；`movie+9 != 0` 时 `0x5086d0(0)` 必须为真；否则原地返回 |
| 2 | 要求 `movie+0x10 != 0`，然后 `0x573540(movie+0x18)`，切 3 |
| 3 | `0x573510(movie+0x18) * 1000` → `0x447810`，`0x4476d0` 为真则返回，否则切 4 |
| 4/5 | 结束路径，写 `movie+0xc = 5` |

`movie_tick` 有 7 个调用点，全部在 `0x1d03af..0x1d10f2`（seqOpening/影片模块内部）。

## 5. 影片阶段线程图（bt 采样）

| 线程 | 等待点 | guest |
|---|---|---|
| 主线程 | `sem_wait(timeout=...)` | `0x5d1323` |
| `diva_batch` | `kernel_usleep` | `0x51bae2` |
| `posix` | `ev_wait_event_flag(want=2, mode=33)` | `0x59ad89` |
| `posix` ×2 | `posix_nanosleep` | `0x56f99b` |
| `posix` | `sem_wait` | `0x448f87` |
| `posix` | `unresolved(id=430)` 一次性打印 | `0x5b5fbc` |

`unresolved(id=430)` 是 `BB_IMPORT_STUBS=1` 下的打桩返回，不是死等（栈里是 `getenv` 的瞬时帧）。

## 6. 地址换算（踩过两次坑）

- gdb 断点地址 = `0x800000000 + guest vaddr`
- `objdump -D -b binary` 的 `--start-address` 与它打印的地址都是**文件偏移** = `guest vaddr + 0x4000`
- objdump 打印的 `call 0xXXXX` 目标也是**文件偏移**，别再 `+0x4000` 一次
- 例：`TaskLogo::Update` vaddr `0x2a6850` → gdb `0x8002a6850` → objdump `0x2aa850`

## 7. 影片 EOF 路径（2026-12-11 晚）

新增两个默认关闭的开关（`src/runtime_file.c`）：
- `BB_MOVIE_IO=1`：打印 `/app0/rom/movie/*.avc` 的每次 read/pread（fd、偏移、长度、实际字节）。
- `BB_MOVIE_MAX_BYTES=<n>`：对影片文件累计读取到 n 字节后直接返回 0（EOF），**不改游戏文件**。

实测（普通路径）：
```
MovieIO pread fd=4 pos=0 size=524288 off=0        n=524288 path=/app0/rom/movie/opening.avc
MovieIO pread fd=4 pos=0 size=524288 off=524288   n=524288 ...
... 每次 512 KB 顺序读
```
即游戏用 `pread` 顺序流式读 `opening.avc`，EOF 完全可以由 HLE 侧控制。

加 `BB_MOVIE_MAX_BYTES=2097152` 后：最后一次读取被裁成 6144 字节，随后 `pread` 返回 0。
EOF 后 gdb 采样（脚本 `gdb/e_after_eof.gdb`）：
```
SEQ state=0x14 movie=0x10192bfd80 mstate=1 dec=0   <- Decode 停止
SEQ state=0x14 movie=0x10192bfd80 mstate=2 dec=0
（稍后读对象：state=3，movie+0x10 的字节 = 1）
```
所以 demuxer 确实看到了 EOF、播放器也停止喂包，但影片 tick（`0x1d05e0`）停在 state 3 的
收尾等待，始终不写 state=5，`seqOpening` 状态 0x14 就不会结束。

**当前精确卡点**：影片 EOF 后的 drain 阶段（state 3 → 5），不是解码、不是读文件、不是看门狗。
state 3 的两个门槛在反汇编里是 `0x4476d0()` 与 `0x508690(0)`（见本文 §4）。
EOF 后约 230 秒仍未推进到 5；`--timeout` 到期触发的是 `alarm()` 整体超时，不是掉帧检测。

## 8. VAGp 波形解析修复（2026-12-11 夜）

Gemini 的 H2 指向音频。实测发现：

1. `src/ngs2_bridge.cpp` 的 `kExports` 缺 3 个导入
   （`SystemCreateWithAllocator` / `RackCreateWithAllocator` / `ParseWaveformData`），
   全部落 STUB。补齐后 STUB 消失，`SystemRender` 正常执行。
2. `ParseWaveformData` 传入的不是 OGG 而是 **VAGp**（PS4 压缩音频），头为大端：
   ```
   56 41 47 70  "VAGp"
   00 00 36 70  payload size @ +0x0c
   00 00 ac 44  sample rate @ +0x10 (44100)
   00 01        channels @ +0x1d
   ```
   实现真正的 VAG 解析后，`numBlocks=1`、`VoiceControl` 错误
   `0x804a0151 (INVALID_NUM_WAVEFORM_BLOCKS)` 消失。
3. 但 `movie->state` 仍停在 3，`AUD st74=1`。动态采样确认：
   ```
   SRC r14=2 obj=0x101ead4780 voice=0x101ead4440 holder=0x101ead4340 state=3
   ```
   `st74` 由 guest 函数 `0x506060` 每帧重算，读取 `holder+0x10` 的状态值；
   值为 3（播放中）就置 1。对 `holder+0x10` 下硬件观察点，**在影片阶段无命中**，
   说明该状态在启动阶段写成 3 后没有推进逻辑在运行。
4. `VoiceGetState` / `VoiceGetStateFlags` 从未被调用（加了日志 0 命中），
   确认 `st74` 不来自 NGS2 查询，而是游戏自己的音频流状态机。

**当前精确卡点**：guest 音频流状态 `holder+0x10` 停在第 3 态无人推进。
下一步应找谁负责推进这个状态（写 4/5），以及它依赖哪个 HLE 完成信号。

## 9. Audio3d HLE 补齐（2026-12-12）

又发现一类真实缺陷：probe 此前不链接 `port/runtime/hle_audio_divax.cpp`，
导致 8 个 `sceAudio3d*` 导入全部落 STUB：
Initialize / Terminate / PortOpen / PortClose / PortAdvance / PortPush /
ObjectReserve / ObjectSetAttributes / BedWrite / AudioOutOpen / AudioOutClose / AudioOutOutput。

按 shadPS4 头文件签名移植到 `src/runtime_audio.c`（提交 41313d9 / c67beb1）：
- `sceAudio3dAudioOutOutput(handle, void* ptr)` 返回 256 帧
- `sceAudio3dBedWrite(port, ch, format, buf, frames)` 5 参数
- `sceAudio3dPortPush(port, blocking)` 2 参数
- `AudioOutOpen` 不写调用方参数（第一版错误写 a[0] 导致 Host fault，已修）

实测：无 Guest fault，Audio3d STUB 全部消失。

**但影片卡点不变**：三点探针仍是 `AUD st70=0 st74=1`、`movie->state=3`、
`VID state40=4 q330=0 eof3da=1`。NGS2 `SystemRender` 仍 `nonzero=0`。
说明 BGM 的 Audio3d 通道虽然打通，但没有实际音频数据被消费，
音频流状态 `holder+0x10=3` 仍无人推进。

当前最窄卡点未变：guest 音频流状态停在第 3 态；已排除 NGS2 VoiceGetState、
Audio3d 缺失、波形块设置错误。下一步应查 `SystemRender nonzero=0`——
即 sampler voice 为什么没有渲染出非静音样本。

## 10. 精确定位 movie 卡点的状态机（2026-12-12 续）

本轮用 gdb 断点 + 静态反汇编，把卡点从"NGS2/Audio3d 导入缺失"
推进到一个**具体的、可判定的函数级根因**。地址换算：guest = file + 0x7ffffc000。

### 10.1 movie 状态机的真实门控（file 0x1d45e0 / guest 0x8001d05e0）

movie->state=3 时每帧执行：
```
1d46c5: call 0x4476d0        ; 视频结束检查 -> 实测 al=0（视频已结束，通过）
1d46d6: call 0x508690        ; 音频结束检查
1d46dd: jne 1d46f8           ; 返回非0 => 不推进
1d46df: movl $0x4,0xc(%rbx)   ; 两者都为0才写 state=4
```
在两个判定点下断点的实测（每帧）：
```
VCHK al=0 mstate=3        <- 视频侧 OK
ACHK al=1 st70=0 st74=1   <- 音频侧 al=1 挡住 3->4
```

### 10.2 音频判定 0x509e40 的语义

```
0x508690(idx=0):
  obj = 0x5093e0(0) = 全局表 0x98e6d0[0]
  return 0x509e40(obj)
0x509e40(obj):
  return (obj->st70 == 1) || (obj->st74 == 1)   ; 仍在播放返回 1
```
即 movie 认为"音频还在播"当且仅当 st70 或 st74 为 1。实测 st74=1。

### 10.3 st74 的来源链

```
ch0(0x101cd300a0)+0x74 = st74
  <- guest 0x800506060 (file 0x50a060) 每帧重算
     <- call 0x5b15a0 (guest 0x8005ad5a0) 读 holder+0x10 状态
        状态 ∈ {1,2,3,4} => st74=1
holder = voiceWrap(ch0+0x30) -> +0x10 -> +0x70
实测 holder=0x101ead7fc0, holder+0x10 = 3（播放中）
```

### 10.4 根因：状态 3 无人推进到 4

- 对 holder+0x10 下硬件观察点：**影片阶段零命中**。
  状态 3 是启动早期写入的，之后没有任何逻辑推进它。
- 全模块静态扫描找到唯一能把 holder+0x10 写成 **4（完成）** 的位置：
  ```
  file 0x5b1f2a: movl $0x4,0x10(%rax)   ; 函数 0x5b1f00, guest 0x8005adf00
  5b1f00: test %sil,%sil; je 0x5b1fc6    ; 第二参数 bool 为 true 才写完成态
  ```
  写成 5（错误/停止）的是 0x5b1f50 / guest 0x8005adf50。
- `0x5b1f00` 全局只有一个直接调用者（file 0x5ae4c2 / guest 0x8005aa4c2），
  位于一个遍历对象链表并按 `+0x58` 的 id 匹配的回调分发函数中。

**结论**：音频流"完成"回调（写状态 4/5 的函数）从未被触发，
holder 状态永久停在 3，st74 永久为 1，movie 永久停在 state 3。

此前补齐的 NGS2(3) + Audio3d(8) 导入消除了 STUB 与 fault，
SystemRender 也已输出 non-silent 样本，但**这些都没能触发完成回调**。

### 10.5 下一步（最窄卡点）

验证 `0x8005adf00`（写完成态 4）与 `0x8005adf50`（写错误态 5）
在运行期间是否被调用（本轮已挂断点 /tmp/done/watch.log 待结果）。
- 若两者都不调用：查唯一调用者 0x8005aa4c2 的链表匹配条件，
  为什么找不到匹配对象 / 为什么分发不到完成回调。
- 若调用但 sil=0：查传入的 bool 完成标志由哪个 HLE 事件置位。

### 10.6 因果链闭合：完成计数器 holder+0x14 卡在 0

动态实测（进程已过 EOF，影片阶段）：
```
holder=0x101ead7fc0  state(+0x10)=3  c14(+0x14)=0
完成回调 0x8005adf00（写4）、0x8005adf50（写5）：整个生命周期 0 命中
```

反汇编完成回调的**唯一调用点**（真实 file 0x5b24c2 / guest 0x8005b4c2，
修正 §10.4 中误写的 0x5ae4c2）：
```
5b24a4: r15d = holder->+0x14      ; 取出完成计数器
5b24a8: holder->+0x14 = 0         ; 清零
5b24b4: cmp $0x2, r15d
5b24b8: jne skip                  ; 只有 ==2 才继续
5b24ba: mov $1, esi               ; 完成标志 true
5b24c2: call 0x5b1f00             ; -> 写 holder+0x10 = 4（Normal Finished）
5b24c9: cmp $0x1, r15d            ; ==1 走错误/停止路径 -> 写 5
```

**完整因果链**：
1. movie state=3 音频门控 0x509e40 = (st70==1)||(st74==1)，实测 st74=1 -> 卡住
2. st74 来自 holder+0x10 = 3（播放中）
3. 唯一把 +0x10 写成 4（完成）的回调 0x5b1f00，要求调用前 holder+0x14 == 2
4. 实测 holder+0x14 = 0，完成回调零命中
5. => 完成计数器 +0x14 从未被加到 2 => 完成回调不触发 => 状态永久 3 => 标题不出现

**下一步最窄卡点**：找谁对 holder+0x14 做 +1（应由音轨播放结束事件驱动）。
这是纯 guest 状态机/HLE 事件契约问题。补齐 NGS2/Audio3d 导入虽让
SystemRender 输出 non-silent，但没有产生把 +0x14 加到 2 的完成事件。

### 10.7 排除"写错值"：holder+0x14 影片期间零写入

对 `holder+0x14`（动态地址 0x101ead7fd4）下硬件写观察点，从影片阶段
持续到进程 EOF（`n=6144` 命中）：

```
HOLDER=0x101ead7fc0 c14=0 state=3
W14# 零命中
```

即完成计数器 `+0x14` 不是"被写成错值"，而是**根本没有任何写入事件**。
驱动它递增的 HLE 回调（音轨播放进度/结束通知）从未到达 guest。

补充：`incl 0x14(%rbx)` 的静态点（0x505e43/0x505e6d）属于另一个
"音轨加载器"对象（该段先写 +0x14=0xa 再判定增减），并非这个 holder；
对 0x505e3b/0x505e65 下断点整场零命中，确认影片 BGM 不走那条路径。

**结论（最终）**：片头卡死 = 影片 BGM 音轨的播放进度/结束 HLE 通知
从未触发 -> holder+0x14 停在 0 -> 完成回调 0x5b1f00 不执行 ->
holder+0x10 停在 3 -> st74=1 -> movie 停在 state 3。

**下一步**：定位影片 BGM 音轨（opening.ogg，走 Audio3d/NGS2）播放结束时
应触发的那个 guest 回调/事件，补上对应的 HLE 完成通知。
不要再补通用导入（NGS2/Audio3d 已齐）。

### 10.8 三条写完成计数器=2 的路径整场零命中

把三条能把 holder+0x14 置 2 的 guest 路径全部下断点（进程跑到影片 EOF）：
```
W2A 0x8005addbd (file 0x5b1dbd, CAS 成功路径)   命中 0
W2B 0x8005ae0d1 (file 0x5b20d1, 直接置2函数)    命中 0
W2C 0x8005ae6f8 (file 0x5b26f8)                 命中 0
```
注意：此前曾因心算 hex 加法错误把地址写成 0x8005bdbd（多 0x1000），
无法插入断点；正确 delta=0x7ffffc000，用脚本换算后地址如上。

结合 §10.7（holder+0x14 硬件观察点零写入）可最终确认：
影片 BGM 结束时，guest 侧没有任何"标记音轨完成"的代码执行。
根因在最上游：**应由 HLE 触发的音轨播放结束事件/回调从未送达 guest**。

下一步方向：找 guest 里注册"播放结束回调"的导入桩/orbis 事件，
确认哪个 HLE（Audio3d/NGS2/sceKernelEvent）负责在 BGM 流耗尽时回调 guest。
不要再在 guest 状态机内部打转——它本身没坏，是缺一个外部完成信号。

### 10.9 重大发现：opening.ogg 走 pread 且被无限循环读取

加 `BB_AUDIO_TRACE` + OggIO 日志（read/pread 都加）实测：
```
Audio trace: open(/app0/rom/sound/bgm/opening.ogg) -> fd 3, 2284429 bytes  (打开两次)
OggIO pread fd=3 req=2048 ... off=0,2048,...,2280333,2282381  (读到接近 EOF)
OggIO pread fd=3 req=2048 ... off=3885,5933,24576,...        (回绕，从头重读)
OggIO read: 0 命中；OggIO pread: 大量
```
结论：
1. ogg 数据走 **pread**（不是 read），所以此前 `BB_MOVIE_AUDIO_MAX_BYTES`
   虽在 do_pread 里有拦截，但游戏读法特殊，截断开关观察不到效果。
2. **ogg 被 guest 无限循环读取**（读到 EOF 前回绕），BGM 永不自然结束。
   这解释了为什么完成计数器 holder+0x14 永远停在 0（§10.7/10.8）。

**根因重新定位**：正常流程下，片头视频结束时 seqOpening 应**主动停止**
BGM 音轨（调用音轨停止/写完成信号），而不是等 ogg 自然 EOF。
当前 video 侧已 EOF（eof3da=1），但"停止 BGM 音轨"的动作没发生。
下一步：查 movie state 4 之后 / 视频 EOF 时，谁负责停止音频通道，
以及它依赖的 HLE 通知。

### 10.10 停止通知到达 guest，但分发器未触发完成

函数入口断点（完整流程）：
```
DISPATCH#1 rdi=0x101ead80c0   <- 0x5b2470 分发函数被调用一次（holderWrap）
TRACK_STOP 0x5b1d30: 0 命中
SET14_FN   0x5b20b0: 0 命中
```
即"停止/完成通知"确实到达了 guest 并进入分发器（rdi=holderWrap），
但分发器遍历 listener、调 `vtable+0x18` 时，没有走到写 +0x14=2 的路径。

下一步：在 DISPATCH 内部（0x5add67 / 0x5addb8 的 `call *0x18(%rax)`）
下断点，打印每个 listener 的 vtable 与目标地址，确认为什么 set14 listener
不在其中 / 未被调用。

### 10.11 截断开关无法可靠截断循环 ogg（诊断路线终止）

`BB_MOVIE_AUDIO_MAX_BYTES=65536` 实测：
```
MOVIECUT enabled=1 limit=65536 fd=3 totals=0/2048/4096/... left 递减（开关本身正确）
但 ogg 仍读到 off=2272141，未见 got=0
```
原因：ogg 被游戏**打开两次 + 循环 seek**（读到末尾回绕到 off≈3885），
`movie_audio_limit` 按累计字节截断，游戏反复 open/seek 使其无法命中 EOF。
结论：ogg 循环读取是游戏设计（BGM loop），截断开关这条路线不能验证完成信号，
终止该方向。核心问题仍是"片头结束时谁主动 stop 音频通道"，
而非等待 ogg 自然 EOF。

### 10.12 决定性：+0x14 事件计数器只收到"开始"从未收到"结束"

在全部 7 个写 +0x14 的位置下断点，跑完整影片阶段，音轨对象 0x101ead7fc0 轨迹：
```
W0A (file 0x5b1bc0)  x1   +0x14=0   初始化
W0B (file 0x5b1c03)  x1   +0x14=0   初始化
W1A (file 0x5b1e98)  x1   +0x14=1, +0x10=1   "开始播放"事件
W0C (file 0x5b24a8)  x546 读计数并清零        DISPATCH tick
W2A/W2B/W2C (写 +0x14=2)  x0  "结束"事件从未写入
```

tick 0x5b2470 状态机：
```
r15d = holder+0x14; holder+0x14 = 0
if r15d==2: call 0x5b1f00 -> holder+0x10=4 (Normal Finished)
if r15d==1: holder+0x10=1, call 0x5b1ff0, holder+0x10=2 (准备)
if r15d==0: 无动作
```

**根因确凿**：影片 BGM 音轨只收到"开始"事件（+0x14=1），
从未收到"结束"事件（+0x14=2）。因为 ogg 被无限循环读取（§10.9），
guest 的 ogg 解码器认为音轨还在播放，不发出"结束"事件。
=> tick 每次读到 0，状态机停在 holder+0x10=3，st74=1，movie 卡 state 3。

正常 PS4 上，片头视频结束时上层应主动 stop BGM 音轨（写结束事件），
这个动作在当前移植里没发生。

下一步：找"主动 stop 音轨"的触发者（写 +0x14=2 的函数 0x5b20b0 的调用链），
或确认应由视频结束/seqOpening 阶段切换驱动。

## 11. 快速修复尝试与排除（2026-12-12）

用户要求快速修复。基于 §10 的根因（音轨只收到开始事件、无结束事件），
尝试了三个二进制补丁，全部失败并记录了原因：

### 11.1 patch tick 判定 cmp $2 -> cmp $0（file 0x5b24b4）
改 `0x5b24b4` 末字节 02->00，让 tick 读到计数0也走完成路径。
结果：watchdog timeout，主线程卡 `0x5b1a6f`（音轨对象初始化）。
原因：全局影响所有音轨，启动时系统音轨被误判完成，破坏音频初始化。
结论：不可行（副作用太大）。

### 11.2 patch 音频判定函数 0x509e40 -> xor eax,eax;ret
结果：0 帧统计，启动阶段就卡死。
原因：该函数在启动阶段就被调用，恒返回0破坏早期音频流程。
结论：不可行。

### 11.3 精准 patch movie 状态机调用点 file 0x1d46d6
`call 0x508690` -> `xor eax,eax;nop*3`，只在 movie 判定处返回"音频已停"。
分别用 gdb 运行时改字节、BBPATCH2 启动补丁两种方式验证。
结果：两者都 watchdog timeout、0 帧统计。
原因：该调用在启动阶段也走到，恒返回0仍破坏早期流程。
结论：不可行。

### 11.4 关键教训
片头音频判定函数/调用点在启动阶段就被复用，任何"恒返回已停"的
全局/半全局 patch 都会破坏启动。真正可行的修复必须是**只在影片音轨
循环时、针对该音轨对象**发结束事件，即：
- 在 do_pread 检测 ogg offset 回绕（影片 BGM 循环点）
- 在该时刻仅对该音轨 holder 写 +0x14=2（需解决 holder guest 地址定位）
而不是改任何全局判定分支。

### 11.5 仍未解决
片头无法跳过；以上补丁均未合入（工作区保持干净）。
next: 定位 holder guest 地址的可达路径（全局表 0x98e6d0 属 guest 段，
gdb 直读失败；对象在 mmap 高地址可直读），在 ogg 回绕时定点写结束事件。

## 12. 关键纠正：watchdog 假象与 BBPATCH2 在 NAT 模式无效（2026-12-12）

### 12.1 之前的"watchdog 死锁"多数是 `--timeout` 到期假象
probe.c: `alarm(timeout_seconds)`，watchdog 就是 `--timeout N` 的闹钟；
`--timeout 0` 禁用。之前用 `--timeout 300/470` 跑，到点就打印
"STOP: watchdog timeout" —— 这不是死锁，只是运行时间上限到了。
用 `--timeout 0` + 外部 `timeout` 后，补丁版能连续跑 76 帧无 STOP。
=> §11 里"三个补丁 watchdog 死锁"的结论需修正：其中相当一部分只是超时。

### 12.2 BBPATCH2 补丁在 NAT 执行模式下写不到实际运行的代码（决定性）
用 `--patches` 应用精准补丁（file offset 0x1d46d6，把 movie 音频判定
`call 0x508690` 换成 `xor eax,eax;nop*3`），日志显示
"1 writes, 5 bytes applied, 0 pointers rebased"，但 gdb 读执行地址
`0x8001d06d6` 仍是原始字节 `e8 b5 3f 33 00`（未修改）。
三点探针确认补丁版 300s 后仍是 `mstate=3 st74=1`，画面全黑。
原因：NAT 模式下 guest 从 `image` 的镜像副本执行（`0x800xxxxx` 地址），
BBPATCH2 写的是 `image+offset`（另一处），二者不是同一份代码。
=> 本环境的 `--patches` 对 movie 代码不生效；只有 gdb 运行时写内存能改执行代码，
   但那不是可交付的修复。

### 12.3 结论与唯一可行路径
- 片头仍未过（画面全黑，mstate=3）。
- 可交付修复不能靠 `--patches`（NAT 模式无效），必须落在能被真实执行的
  地方：即 **host 侧 HLE 代码**（src/*.c），在 ogg 回绕时通过正确接口
  向 guest 发完整"音轨结束"事件。
- 需解决 host 定位音轨对象：ch0 可从 0x509e40 的 rdi 捕获，
  holder=*(ch0+0x30)→+0x10→+0x70；guest 对象地址在原生执行下 host 可读写
  （gdb 已验证 0x101ead7fc0 可读），但需用 runtime 提供的 guest 内存接口，
  且要还原完整结束事件语义（单写 +0x14=2 曾触发后续卡死）。

## 13. 根因确认与修复：NGS2 VoiceParamId::Callback 空桩（Gemini 分析）

Gemini 定位：root cause 在 host 侧 NGS2 HLE，不是 seqOpening 漏调 stop，也不是 ogg 自身循环。

### 13.1 根因
`src/ngs2/ngs2_impl.cpp` 的 `VoiceParamId::Callback`(id=7) 是空桩
（"Voice callbacks are not implemented"），游戏在 `0x5b5580` 注册的
块完成回调 `0x5b5620`（flags=1，waveform block 完成通知）从未保存/触发。
流式 BGM 靠该回调拉取下一块 PCM：`0x5b5620→0x5b4600→0x5aedf0→0x5ae720→0x5ae600`，
推进 holder+0x50（已播时间）；到 >= holder+0x48（总时长）时 `0x5ae600`
在 `0x5b26f8` 写 holder+0x14=2（"结束"事件）。回调不触发=>拉块链停摆=>
时间停在首块=>结束事件永不产生=>movie 卡 state3。
（ogg 读到尾部回绕 3885 是 ov_time_total 扫尾后 seek 回首音频页，属正常。）

### 13.2 修复（提交 df07d2a）
- `ngs2_runtime.h`: VoiceRuntime 加 callbackHandler/callbackData/callbackFlags/
  voiceHandle；SamplerVoice 加完成块队列 FinishedBlock{data,dataSize}
- `ngs2_impl.cpp`: Callback case 保存回调（允许 null 覆盖=注销）；
  RenderSystem 在 rack 遍历结束后派发块完成事件
- `ngs2_sampler.cpp`: Render 的 pop_front（非循环块播完）记录完成事件；
  AddBlocks 填 dataSize

**关键坑**：必须用 `guest_cpu_call` 而非直接调用 guest 函数指针。
实测直接 `pc.handler(&info)` 时 0x8005b5620 断点零命中；
改用 `guest_cpu_call((uintptr_t)handler,1,&arg)` 后 0x8005b5620 命中 6000+ 次
（回调链真正活了）。原因：guest 回调需 guest 栈/TCB，且内部重入 VoiceControl。

### 13.3 验证状态
- 已确认：`0x8005b5620` 从 0 命中变为持续命中（6000+），回调机制打通。
- 待确认：holder+0x50 是否推进到 +0x48、holder+0x14 是否写 2、st74 是否归零、是否进 title
  （最后一轮长跑采样中）。

### 13.4 后续验证：回调命中但播放时间未推进（新卡点）

用 `guest_cpu_call` 后实测（/tmp/vcb2）：
```
0x8005b5620 命中 CB#1..CB#6100（持续触发，回调链活了）
```
但 `holder+0x14=2`（0x8005ae6f8）仍 0 命中，st74 未归零。

追踪 callbackData 对象 0x101eadcec8（CB#1/#2000/#5000 三次内容完全相同，未推进）：
```
+0x08 voiceHandle=0x208, +0x48=0x485d4200, +0x50=0x4861a790
```

反汇编真正的回调 handler body（注意 0x5b5620 是乱字节，函数体在 0x5b5630）：
```
5b5641: mov %rcx,%r12      (第4参数)
5b564b: mov %rdx,%r14      (第3参数)
5b564e: mov %rsi,%r15      (第2参数)
5b5654: mov %rdi,%rbx      (第1参数)
5b5657: test %r15,%r15; je 早退
5b5667: test %r14,%r14; je 早退
```
**handler 期待 4 个参数**（rdi/rsi/rdx/rcx），而 NGS2 SDK 的
`OrbisNgs2VoiceCallbackHandler` 类型是单参数 `void(*)(const Info*)`。
我目前只传 1 个参数（guest_cpu_call count=1），rsi/rdx 为垃圾/0 →
`test r15/r14` 早退 → 不推进播放时间 → holder+0x14 写不到 2。

**下一步**：确认 handler 的 4 个参数真实含义（可能是 SDK 回调经包装后的
voiceHandle/flag/data/size，或需要按 shadPS4 的 VoiceCallbackInfo 全字段填充
让 SDK thunk 正确解包）。这是当前最窄卡点。

### 13.5 精确对象链测量（按 Gemini 指出的正确层级）

在 0x8005b5620 回调断点，沿正确链 callbackData→+0x38→+0x10→+0x70→holder：
```
CB#10:   state=3 pause=0 loop8c=1 sr=48000 cur=26.861 dur=58.182
CB#2000: state=3 pause=0 loop8c=1 sr=48000 cur=48.087 dur=58.182
cb=0x101eade1c8 strm=0x101e5ca680 vw=0x101ead80c0 holder=0x101ead7fc0
```
结论：
- cur 在涨（26.8→48.1），拉块与时间累加链**正常**（回调修复生效）
- state=3 pause=0，播放状态正常
- **loop8c=1** ← voiceWrap+0x8c 循环标志为1，
  使 0x5ae6b1 的 je 不跳到 0x5ae6f8，结束事件永久不写
- 但 opening.ogg 的 Vorbis comment **只有 ENCODER 标签，无 loop_end**！
  ffprobe: duration=91.835s；文件无 loop 标签。

矛盾：文件无 loop 标签，但 loop8c=1。
loop8c 来源：0x5b2091 call 0x5b6810（读 ogg_dec+0x60 >=0）→ mov %al,0x8c(rbx)。
即 ogg_dec+0x60 >= 0 被误置。需动态确认 ogg_dec(=vw+0x78)+0x60 实际值。
=> 卡点收敛到：loop 标志被错误置1（应为0），导致循环曲分支，结束事件不触发。

## 14. 突破：回调修复后完整因果链打通，movie state 3→0

### 14.1 按 Gemini 纠正，测量方式修正
- 调用方式 `guest_cpu_call(handler, 1, &arg)`（1 参数）**正确**，未改。
- 之前"4 参数 handler"是反汇编错位：guest vaddr 0x5b5620 = file 0x5b9620，
  我错看了 file 0x5b5620（无关函数）。
- 正确对象链：callbackData→+0x38→streamObj→+0x10→voiceWrap→+0x70→holder。

### 14.2 精确测量（/tmp/we）
```
CB#1000 loop=0 cur=10.7 dur=91.8 st=3 c14=0
...
CB#8000 loop=0 cur=85.3 dur=91.8 st=3 c14=0
SET14_2#1 HIT    <- 0x8005ae6f8 写入 holder+0x14=2！
```
cur 稳定增长到 dur，loop=0（非循环），结束事件成功写入。
（注：opening.ogg Vorbis comment 只有 ENCODER 标签，无 loop_end，
所以 loop8c 正确为 0；此前一次测到 loop8c=1 是看了不同对象/时机。）

### 14.3 最终验证（/tmp/fv）：movie 状态推进
```
SET14_2#1 HIT at frame
MOVIE_TICK mstate=0   (全部 16 次采样均为 0)
```
**movie->state 从长期卡住的 3 变成了 0** —— seqOpening 影片阶段结束，
完整因果链打通：NGS2 回调→拉块→时间累加→写+0x14=2→tick 完成态→movie 推进。

### 14.4 待最终确认
mstate=0 后是否进入 seqTitle / 标题界面有实际 draw（本轮截图是进程退出后的空屏）。
下一步：开 BB_FILE_TRACE 重跑，确认 mstate=0 后有 title 资源加载与画面。

### 14.5 最终确认（/tmp/ft）：片头结束，进入加载/通知阶段

开 BB_FILE_TRACE + 断点 SET14_2，命中后截图：
```
SET14_2 HIT
加载资源: aet_cmn_loadsc.farc / aet_vr_loadsc.farc / aet_vr_notice.farc /
          spr_cmn_loadsc.farc / spr_vr_loadsc.farc / spr_vr_notice.farc
命中后截图: mean RGB=(110,110,110) stddev=0.4  <- 纯灰加载画面（非原先的全黑 0,0,0）
```
结论：片头影片已结束（ movie state 3→0），游戏进入 loadsc/notice（加载/通知）
阶段。此前卡在 state3 时这些资源从未加载、画面全黑。

**P0（片头卡死）已解决**：根因是 NGS2 VoiceParamId::Callback 空桩，
修复见 df07d2a（实现回调保存 + guest_cpu_call 派发块完成事件）。
灰色加载画面为何不再继续（是否等待输入/网络/下一序列）属于新的后续阶段，
不再是本 P0 的影片卡死问题。

### 14.6 片头后流程确认：进入 ADV 剧情阶段，画面持续渲染

带 BB_FILE_TRACE + 按键实验（/tmp/key）：
- 片头结束（SET14_2 HIT）后加载了大量资源：
  loadsc/notice（加载/通知）+ **adv_cmn_camera.farc / voice_adv_cmn.farc /
  se_adv_cmn.farc / eff_advcmn.farc / spr_adv_cmn.farc**（ADV 剧情对话资源）
- 截图序列（不同时间点，画面各异且在动）：
  before 纯灰(196,196,196) → cross 发光球体 → circle 青绿隧道特效 → options 青色
  说明画面是随时间推进的真实 3D 演出，不是静止卡死。
- 帧数持续推进到 124。

结论：游戏在片头后进入了**剧情对话(ADV)阶段**并持续渲染真实内容。
DIVA X HD 的实际流程是「开场影片→通知→ADV剧情」，不一定是直奔标题界面。
原 DoD「进标题」需按游戏真实流程重新理解；P0（影片卡 state3 黑屏）已彻底解决。

## 15. 视频画面本身：影片播放期间实测白屏（未显示影片内容）

用户问"视频能正常播放吗"，实测（/tmp/vid）：
- 影片音频阶段（OggIO pread 开始，t=230s）后间隔 30s 截 3 张：
  ```
  m1/m2/m3: mean=(255,255,255) std=0.9  三张完全相同
  非纯白像素仅 3848/2073600 (0.19%)，均为 234 灰、散布边缘
  ```
- 即：**视频数据侧正常解码、EOF 正常 drain，但画面上没显示影片内容，是白屏**。
- EOP fences 持续解码（GPU 侧正常），Recording ~2 submissions/frame。

注意与踩坑 §1 的区别：踩坑说"白屏是 logo_all 自己的白底（std=0.135）"，
这次 std=0.9 且发生在影片音频播放阶段（ogg pread 期间），需确认是同一白底 AET
还是影片画面未渲染。这是一个**独立于音频卡点的问题**。

结论：视频状态机（Decode/EOF/drain）正常，但**画面显示（白屏）未确认正常**。
若用户要求"视频画面正常播放"，这是下一个待查问题：
- 查影片解码出的 picture 是否被送到渲染/合成
- 或确认该白屏阶段其实是设计中的白底 logo（需比对 std 与帧号）

## 16. Android 真机 0x555370 崩溃 = 误跑 FTDX payload（非 HLE bug，已修打包层）

用户上传两份真机日志（`ds/repro/logs/diva-boot-android-fault.txt`、
`bbpresent-diag-android.txt`）。`bbpresent` 前 5 帧正常 SHOW 后连续
`setSurface: null`（native fault → Activity 销毁）；`diva-boot` 在启动早期
`guest fault at 0x555370, address 0x4, rax=0`。

初次反汇编 `0x555370`（文件 `0x559370`）见 `mov %rax,0x8(%rax)`（红黑树节点
self-link 空指针），一度怀疑 HLE/静态构造。交叉验证后**定性为配置错误**：

| 指标 | 真 CUSA02908 | 本次崩溃日志 | FTDX CUSA08053 |
|---|---|---|---|
| AOT units | 无专属 ARM64 AOT | 57,134 | 57,134（FTDX 全量） |
| 镜像映射 | ~12 MB / 44,662 reloc | 211,125,548 B / 21,091 reloc | FTDX 211,904,412 B |
| Guest 入口 | 0x5463c0 / 0x3e2ff0 | **0x779500** | FTDX 入口 |
| 首个 DMEM | 450 MB | 2.5 GB | FTDX 分配 |
| 配置目录 | XHD 数据目录 | `...未来音符DX中文5.05CUSA08053...` | CUSA08053 |

根因：`DIVA-Launcher-XHD-custom.apk` 从 base APK 继承 `assets/payload/*`，而它们是
**FTDX (CUSA08053)** 的 `boot-linked.bin`(211.9 MB) / `libbbaot.so`(46.7 MB)。
`MainActivity.requirePayload()` 在数据/游戏目录找不到 XHD payload 时静默回退解压这份
FTDX payload，用 FTDX 代码跑 XHD 数据，启动早期空指针崩溃。

疑点全部解释：
- 反汇编 `0x555370` 用的是 CUSA02908 的 eboot，真机跑的是 CUSA08053，**对错了文件**；
  `AOT: unit +0x555370 offset 0x1dc` 是 AOT 函数体内 ARM64 偏移，非 x86 指令。
- 三个多出的 STUB（ConvertLocaltimeToUtc/ConvertUtcToLocaltime/
  SysmoduleLoadModuleInternalWithArg）是 FTDX 启动导入，XHD 不触发，非根因。
- guard 读到全 0 是因那些偏移（0xbbc3e0 等）是 Bloodborne 的硬编码，落在 DIVA 的
  `.bss`/空白区；`AOT: image checked 0 differ` 已证明原始 x86 代码段完整映射。

修复（已落地，两版）：
- `scripts/android/package_apk.sh`：默认剥离 base 继承的 FTDX payload，并把仓库内
  `divaft-port/aot/launcher/assets/payload/` 的真 CUSA02908 三件套注入 `assets/payload/`；
  `KEEP_BUNDLED_PAYLOAD=1` 可保留 base 自带 payload（勿用）。
- 真 XHD 三件套随源码入库（`libbbaot.json`: game_id=CUSA02908, image_size=12682608,
  unit_count=34526, so_sha256 与 .so 一致）：boot-linked.bin 80f2d6b6…,
  libbbaot.so 51ee200a…, content.bin cdf64cc6…。
- `stubs/android/view/SurfaceView.java`：补编译期 stub。
- 产物：
  - `DIVA-Launcher-XHD-embedded.apk`（49 MB，内置真 XHD payload，推荐），
    SHA-256 `69fb7f455a6ff0788c032d065be167ccf0e79dba57417b166a59f3a66fd222f2`。
    启动器 `requirePayload()` 直接从 APK assets 解压正确的 XHD 程序代码，无需手动放置。
  - `DIVA-Launcher-XHD-clean.apk`（33 MB，无 payload，备选），
    SHA-256 `4b92049650fbb4c83e3c0c6f8eb035e29d38b89389803e90dbd4f40c9cb3495b`。

真机用 embedded 版时仍需**清除旧 FTDX 私有缓存**（files/payload/ 与 files/libbbaot.so），
否则其优先级高于 APK 内置文件。
验证标准：日志 `Game profile: DIVA X HD (CUSA02908)`、`Mapped 12682608 bytes`、
`34526 units`、入口非 `0x779500`、无 `0x555370` fault。
求助材料：`ds/ASK-GEMINI-3.md`。
