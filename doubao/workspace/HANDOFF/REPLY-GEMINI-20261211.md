# Gemini 分析报告：影片 EOF 后 `movie->state` 停在 3 的根因与验证方案

> 日期：2026-12-11 · 基线提交：`45c2dcd` · 依据：`eboot.elf` 静态反汇编 + `src/runtime_videodec2.c` / `src/runtime_file.c` / `ds/repro/EVIDENCE.md`
> 约定：下文地址默认标注 **guest vaddr**（`gdb` 断点地址 = `0x800000000 + vaddr`，`objdump -D -b binary` 文件偏移 = `vaddr + 0x4000`）。

---

## 0. 先纠正一个关键前提：正常播完写的是 `state = 4`，不是 `5`

对照 `eboot.elf` 完整反汇编，`movie->state`（`movie + 0xc`）的状态语义如下：

| `movie+0xc` | 真实语义 | 写入点（guest vaddr） |
|---|---|---|
| `1` | **Preparing**（等视频 `0x443730` 与音频 `0x5046d0` 准备就绪） | `0x1d0a08` |
| `2` | **Ready**（等 `movie+0x10 != 0`，随后启动视频/计时器/音频并切 `3`） | `0x1d063d` |
| `3` | **Playing**（每帧更新时间戳并轮询视频 `0x4436d0` 与音频 `0x504690(0)`） | `0x1d0689` |
| **`4`** | **Normal Finished（正常播完）** | **`0x1d06df`**（视频和音频都返回 `0` 时写入） |
| **`5`** | **Error / Failed（错误态）** | `0x1d09a6`、`0x1d09fe`、`0x1d06e8`、`0x1d06f1` |

`seqOpening` 有三个阶段函数（由 `vtable+0x10(this, phase)` 切换）：

1. **Phase 0（`0x1d0750`，Init/Prepare）**：在 `seq_state == 0x14` 等待 `movie->state != 1`。当 `movie->state == 2` 时，`0x1d0a62` 检查 `movie->state != 5`，随后切到 `seq_state = 0x1e` 并调 `vtable+0x10(this, 1)` 进入 **Phase 1**。只有 `movie->state == 5` 才走错误中止路径（`0x1d0a68`）。
2. **Phase 1（`0x1d0ac0`，Playing）**：
   - `seq_state == 0 -> 0xa`：淡入（`0x575d0`），置 `movie+0x10 = 1`，调 `movie_tick`（`0x1d05e0`）把 `movie->state` 从 `2` 推到 `3`，`seq_state` 递增为 **`0xb`**。
   - **`seq_state == 0xb`（`0x1d0b9d..0x1d0bec`）**：
     ```asm
     1d0ba2: cmpl $0x3, 0xc(%rax)   ; movie->state == 3 (Playing)?
     1d0ba6: jne  0x1d0bec          ; 只要离开 3（即变为 4），立刻进入收尾！
     ```
   - 离开 `3` 后进入 `0x1d0bec`：`seq_state = 0x14` → 淡出（`0x57630`）→ `seq_state = 0x15` 等淡出结束（`0x57690 == 0`）→ 销毁 `movie`（`0xc8(%r15)`）→ `seq_state = 0x1e` → 调 `vtable+0x10(this, 2)`（Phase 2 `0x1d0c80` 清理并进入 **`seqTitle`**）。

> **结论**：不需要也不应该有人写 `movie+0xc = 5`。正常收尾链路是 **`movie->state: 3 → 4`（`0x1d06df`）→ `seqOpening` Phase 1（`0x1d0ac0`）state `0xb → 0x14 → 0x15 → 0x1e` → Phase 2（`0x1d0c80`）→ `seqTitle`**。
> 之前第 5 帧强写 `5` 之所以黑屏无后续，是因为当时仍在 Phase 0，触发了错误中止路径而非正常收尾。

---

## 1. 假设排序（H1–H4）

`movie_tick`（`0x1d05e0`）在 `state == 3` 中只有**两个门槛**阻挡它写入 `movie+0xc = 4`（`0x1d06df`）：

```asm
; 门槛 1：视频 (movie+8 != 0)
1d06c5: call 0x4436d0          ; Video::IsPlaying(global+0xc0)
1d06ca: test %al, %al
1d06cc: jne  0x1d06f8          ; 返回 1 -> 留在 state 3

; 门槛 2：音频 (movie+9 != 0)
1d06ce: cmpb $0x0, 0x9(%rbx)
1d06d2: je   0x1d06df
1d06d4: xor  %edi, %edi
1d06d6: call 0x504690          ; Audio::IsPlaying(0) -> rom/sound/bgm/opening.ogg
1d06db: test %al, %al
1d06dd: jne  0x1d06f8          ; 返回 1 -> 留在 state 3

1d06df: movl $0x4, 0xc(%rbx)   ; 两者均返回 0 -> 写 4（正常结束）
```

按可能性排序：

### 排序 1 — **H2（最高概率，且代码级已证实存在）**：音频轨 `rom/sound/bgm/opening.ogg` 未结束，`0x504690(0)` 持续返回 `1`

- **反汇编证据**：
  - `0x1d09b4..0x1d09cb` 在 `seqOpening` 初始化时调用 `0x5045a0(0, "rom/sound/bgm/opening.ogg", 1)`（字符串位于 vaddr `0x6692b0`），成功后置 `movie+9 = 1`。
  - `0x504690(0)` 先检查全局对象 `*(void**)0x98a6b8` 的 `+0x24`（通道 0 启用标志），再调 `0x5053e0(0)` 拿到通道 0 对象 `ch0`，最后调 `0x505e40(ch0)`：
    ```asm
    505e40: cmpl $0x1, 0x70(%rdi)  ; ch0->state_a == 1?
    505e44: sete %cl
    505e47: cmpl $0x1, 0x74(%rdi)  ; ch0->state_b == 1?
    505e4b: sete %al
    505e4e: or   %cl, %al
    505e50: ret
    ```
    只要 `ch0+0x70 == 1` 或 `ch0+0x74 == 1`，`0x504690(0)` 就返回 `1`。
- **代码证据**：`src/runtime_file.c:484` 中 `BB_MOVIE_MAX_BYTES` 仅过滤 `strstr(f->path, "movie") || strstr(f->path, ".avc")`，**不会截断 `rom/sound/bgm/opening.ogg`**。
- **待确认**：为什么 EOF 后过了 230 秒（超过正常 90 秒片长）仍未结束——可能是 `opening.ogg` 通道因 `libSceNgs2`（`src/runtime_ngs2.c` 为空桩）或音频流消耗停滞导致 `ch0+0x70 / +0x74` 永不归零，或同时叠加了 H1。实验可直接区分。

### 排序 2 — **H1（次高概率）**：视频侧 `global+0xc0 + 0x40` 未进入 `4`（`avc_player+0x3d0 != 4`）

- **对象与写入链（已反汇编确认）**：
  - `0x4436d0(global+0xc0)` 检查 `*(uint32_t*)(global+0xc0 + 0x40)`：只有等于 `4`（或 `0` / `>=6`）时返回 `0`；为 `1/2/3/5` 时返回 `1`。
  - `global+0xc0 + 0x40` 每帧由 `0x442c56` 调用 `0x445040 -> vtable+0x10 (0x449370)` 从 **`avc_player = *(void**)(*(void**)(global+0xc0 + 0x48) + 0x8)`** 的 **`+0x3d0`** 原子读回。
  - **全二进制唯一把 `avc_player+0x3d0` 写成 `4` 的位置**是 `0x449ea3..0x449eb0`（位于每帧更新函数 `vtable+0x48 = 0x449c30`，由 `0x442d40 -> 0x445060` 调用）。
  - 写入 `4` 必须**同时满足两个条件**：
    1. **`avc_player+0x330 == 0`**（已解码帧队列已排空：`0x449d54` 把所有 `frame->0x34 <= target_frame(%r12d)` 的帧弹出，其中 `target_frame = *(uint32_t*)(global+0xc0 + 0xbc)` 由 `0x443810` 根据 `0x56f510(&movie+0x18)*1000` 查表计算）；
    2. **`avc_player+0x3da == 1`**（解码线程 EOF 标志：由解码线程 `0x44a0fe..0x44a112` 在 `0x4489e0` 返回 **`0`** 时置 `1`）。
  - 若 `avc_player+0x3da == 0` 或 `avc_player+0x330 > 0`，`avc_player+0x3d0` 就停在 `3`，`0x4436d0` 持续返回 `1`。

### 排序 3 — **H4（低概率，静态已基本排除，留作交叉验证）**：`sceVideodec2Flush` / `GetPictureInfo` 返回值语义

- `0x448dbf..0x448ec9` 调用 `sceVideodec2Flush`（`0x648400`）后只检查 `out->is_valid`（`out + 0x8`）。`src/runtime_videodec2.c:243` 的 `vd2_flush` 已将 `out->is_valid = 0`、`picture_count = 0` 并返回 `0`，会走到 `0x448eb0` 释放帧信号量并退出 Flush 循环。
- **唯一需验证的边界**：若 `Flush` 与最后一次有效 `Decode` 发生在同一次 `0x4489e0` 调用里，`-0x158(%rbp)`（`r14`）仍为上一帧的非 0 `pts_data`，该次 `0x4489e0` 返回非 0，需要下一次进入 `0x4489e0` 再次触发 `Flush` 才返回 `0` 并置 `0x3da = 1`。因此需确认 EOF 后 `avc_player+0x3da` 是否已经为 `1`。

### 排序 4 — **H3（原假设已证伪并厘清）**：state 4 handler 与 `movie+0xc = 5`

- 见第 0 节：`movie+0xc = 4` 是正常结束态，消费点在 `0x1d0ac0`（`seqOpening` Phase 1）的 `0x1d0ba2`；`5` 是错误态。无悬念。

---

## 2. 最小验证实验（一次 gdb 采样同时区分 H1 / H2 / H4）

在 `BB_MOVIE_MAX_BYTES=2097152` 触发 EOF、且确认 `movie->state == 3` 之后，对进程执行一次 2 秒 `gdb -batch` 采样：

- **断点 1（`movie_tick` 入口）**：vaddr `0x1d05e0` → gdb `*0x8001d05e0`
  - 打印 `movie`（`$rdi`）的 `+0x8`（has_video）、`+0x9`（has_audio）、`+0xc`（mstate）、`+0x10`（play_req）。
- **断点 2（视频门槛 `0x4436d0` 入口）**：vaddr `0x4436d0` → gdb `*0x8004436d0`
  - `$rdi` 即 `global+0xc0`，打印：
    - `*(uint32_t*)($rdi + 0x40)`（视频状态，需为 `4` 才放行）
    - `*(uint32_t*)($rdi + 0xbc)`（`target_frame`）
    - `wrap = *(void**)($rdi + 0x48)` → `avc = *(void**)(wrap + 0x8)`：
      - `*(uint64_t*)(avc + 0x3d0)`（`avc_player` 状态）
      - `*(uint64_t*)(avc + 0x330)`（待排空帧队列长度，需为 `0`）
      - `*(uint8_t*)(avc + 0x3da)`（解码 EOF 标志，需为 `1`）
      - `*(uint32_t*)(avc + 0x3dc)`（已解码总帧数）
- **断点 3（音频门槛 `0x504690` 返回或 `0x505e40` 入口）**：vaddr `0x505e40` → gdb `*0x800505e40`
  - `$rdi` 即 `ch0`，打印 `*(uint32_t*)($rdi + 0x70)`、`*(uint32_t*)($rdi + 0x74)`（两者均需 `!= 1` 才放行）。

```bash
gdb -batch -p <PID> \
  -ex 'set pagination off' \
  -ex 'set $n = 0' \
  -ex 'b *0x8001d05e0' \
  -ex 'commands' \
  -ex 'silent' \
  -ex 'printf "TICK movie=%p has_vid=%u has_aud=%u mstate=%u play=%u\n", $rdi, *(unsigned char*)($rdi+8), *(unsigned char*)($rdi+9), *(unsigned int*)($rdi+0xc), *(unsigned char*)($rdi+0x10)' \
  -ex 'set $n = $n + 1' \
  -ex 'if $n >= 3' \
  -ex '  detach' \
  -ex '  quit' \
  -ex 'end' \
  -ex 'continue' \
  -ex 'end' \
  -ex 'b *0x8004436d0' \
  -ex 'commands' \
  -ex 'silent' \
  -ex 'set $wrap = *(unsigned long long*)($rdi + 0x48)' \
  -ex 'set $avc = ($wrap != 0) ? *(unsigned long long*)($wrap + 8) : 0' \
  -ex 'printf "VID  obj=%p state(0x40)=%u target_frame(0xbc)=%u avc=%p", $rdi, *(unsigned int*)($rdi+0x40), *(unsigned int*)($rdi+0xbc), $avc' \
  -ex 'if $avc != 0' \
  -ex '  printf " avc_state(3d0)=%llu qsize(330)=%llu eof(3da)=%u dec_cnt(3dc)=%u\n", *(unsigned long long*)($avc+0x3d0), *(unsigned long long*)($avc+0x330), *(unsigned char*)($avc+0x3da), *(unsigned int*)($avc+0x3dc)' \
  -ex 'else' \
  -ex '  printf "\n"' \
  -ex 'end' \
  -ex 'continue' \
  -ex 'end' \
  -ex 'b *0x800505e40' \
  -ex 'commands' \
  -ex 'silent' \
  -ex 'printf "AUD  ch0=%p st70=%u st74=%u\n", $rdi, *(unsigned int*)($rdi+0x70), *(unsigned int*)($rdi+0x74)' \
  -ex 'continue' \
  -ex 'end' \
  -ex 'continue'
```

### 预期结果判据

| 观测结果 | 定位结论 |
|---|---|
| `VID state=4, qsize=0, eof=1` 且命中 `AUD st70=1 或 st74=1` | **确认 H2**：视频已完全 drain 结束，纯粹被 `opening.ogg` 音轨挡住。 |
| `VID state=3, eof=1, qsize>0`（未命中 `AUD`） | **确认 H1（排空受阻）**：解码已 EOF，但 `target_frame(0xbc)` 未超过队列尾帧（查 `0x56f510` 计时器或时间戳表）。 |
| `VID state=3, eof=0`（未命中 `AUD`） | **确认 H1/H4（解码线程未置 EOF）**：`0x4489e0` 未返回 0，需补打 `*0x80044a0fe` 与 `*0x800448dbf` 看 Flush 返回路径与解码线程卡点。 |

---

## 3. 代码级修复建议（等上面 2 秒采样确认后再落地）

1. **若采样确认为 H2（`opening.ogg` 阻挡）**：
   - **短期验证/加速通道（HLE `src/runtime_file.c`）**：在 `BB_MOVIE_MAX_BYTES` 的 `movie_limit()` 中，如果用户同时想快速结束开场动画，可增加独立开关（如 `BB_MOVIE_SKIP_AUDIO=1` 或同步截断 `opening.ogg`）——**但注意不能盲目把 `.ogg` 截成半截导致 Vorbis 解析报错卡死**，需先确认 `opening.ogg` 在完整播放 230s 后仍 `st70/st74 == 1` 的根本原因：
   - **根因修复（HLE `src/runtime_audio.c` / `src/runtime_ngs2.c`）**：核查 `rom/sound/bgm/opening.ogg` 走的是 `libSceAudioOut` 还是 `libSceNgs2`（`BB_AUDIO_TRACE=1` 可直接看）。如果是 `libSceAudioOut` 线程推进过慢或 `libSceNgs2` 空桩导致 BGM 状态机永远停在 `state=1`，修复对应音频 HLE 的缓冲消耗/完成回调即可，**完全不需要改 guest 内存**。
2. **若采样确认为 H1（`eof=0` 或 `qsize>0`）**：
   - 若 `eof=0`：检查 `0x4489e0` 返回值与 `vd2_flush`（`src/runtime_videodec2.c`）及解码线程信号量唤醒逻辑，在 `src/runtime_videodec2.c` 修正 HLE 契约。
   - 若 `eof=1, qsize>0`：检查 `0x56f510` 调用的 `0x648a40`（`sceKernelGetProcessTime` / `sceKernelReadTsc`）在 `src/runtime_time.c` 中的时间单位与频率换算，修正 HLE 时钟契约。
3. **诊断开关保留策略**：
   - 保留 `BB_MOVIE_IO`（默认关闭）与 `BB_MOVIE_MAX_BYTES`（默认关闭），它们不改游戏文件、仅作受控 EOF 复现开关；
   - 保留 `BB_AUDIO_TRACE`（默认关闭），用于验证 `opening.ogg` 读取与通道生命周期；
   - `BB_VD2_MAX_FRAMES`（默认关闭）建议在确认 H1/H2 后评估是否保留为纯测试开关。
