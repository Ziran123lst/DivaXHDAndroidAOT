# Doubao 接手包

> 生成时间：2026-12-11 20:45 · **最新更新：2026-12-12**（见下方「最新进展」）
> 用途：把当前 PS4→Android AOT/HLE 移植的全部可上传工作文件交给另一个 AI，无需回溯聊天记录。

---

## 0. 最新进展（2026-12-12）— 接手必读，优先于下文旧状态

经过大量 gdb 动态追踪，卡点已被精确定位到**指令级**，并排除了多条弯路。
完整证据见 `evidence/EVIDENCE.md` §8–§11（已同步本包）。核心结论：

**因果链（全部实测确认）**：
1. movie 状态机（`guest 0x8001d05e0`）state=3 时，视频检查返回 0（已 drain ✓），
   音频门控 `0x509e40 = (st70==1)||(st74==1)` 返回 1，挡住 `3→4`。
2. `st74` 来自音轨对象 holder 的 `+0x10==3`（播放中）。
3. holder 的 `+0x14` 是**事件计数器**：tick（`guest 0x8005ae470`，file `0x5b2470`）
   读到 2 才写完成态 `+0x10=4`；读到 1 做"准备"转换；读到 0 无动作。
4. **决定性证据**：全断点轨迹显示影片音轨 `0x101ead7fc0` 只收到 1 次"开始"事件
   （写 `+0x14=1`），tick 消费 546 次（每次读后清零），**"结束"事件（写 `+0x14=2`）零次**。
5. 根因：`opening.ogg` 被游戏**无限循环读取**（走 pread，读到 EOF 前回绕到 off≈3885），
   ogg 解码器认为音轨还在播放，从不发"结束"事件。正常 PS4 应在片头视频 drain 后
   由上层**主动 stop 音轨**，该动作在当前移植里没发生。

**已排除/失败的方向（不要重复）**：
- 补齐 NGS2(3)+Audio3d(8) 导入：STUB 清零、`SystemRender` 输出 non-silent，但片头仍卡。
- `BB_MOVIE_AUDIO_MAX_BYTES` 截断：ogg 被反复 open/seek，累计截断无法命中 EOF。
- 三个二进制补丁（改 tick 判定 / 判定函数恒0 / movie 调用点恒0）：**全部 watchdog 死锁**。
  原因：这些判定在启动阶段被复用，恒返回破坏早期音频流程。补丁均未合入。
- 手动 gdb 写 `holder+0x14=2`：仍 watchdog，说明真实"结束事件"还需配套状态/通知，
  单写一个字段不够。

**下一步（唯一正确方向）**：
在 `do_pread` 检测 ogg offset 回绕（影片 BGM 循环点）时，**仅对该音轨对象**发完整结束事件。
需解决：从 host 代码定位 holder guest 地址。已确认 `ch0` 可从音轨判定函数 `0x509e40`
的 rdi 捕获（实测 `0x101cd300a0`），holder = `*(ch0+0x30)→+0x10→+0x70`。
地址换算：`guest = file_offset + 0x7ffffc000`（如全局表 file `0x98e6d0` → guest `0x80098e6d0`，
可 gdb 访问）。注意补 HLE 时要还原完整"结束事件"语义，不能只写单个字段。

---

### ⚠️ 最重要的两个纠正（2026-12-12 末，优先于 §11 的旧结论）

1. **"watchdog 死锁"多数是假象**：probe 的 `--timeout N` 就是 watchdog 闹钟，
   到点打印 "STOP: watchdog timeout"。用 `--timeout 0` 禁用后程序能持续跑。
   之前 §11 里"补丁 watchdog 死锁"的判断需据此重新评估。
2. **`--patches`（BBPATCH2）在本环境的 NAT 执行模式下对游戏代码不生效**：
   日志显示补丁已应用，但 gdb 读执行地址字节未变，探针状态也不变。
   唯一能改执行代码的是 gdb 运行时写内存（不可交付）。
   => 可交付修复必须落在 host 侧 HLE 代码（src/*.c），不是二进制补丁。

## 1. 一句话现状

《初音未来 Project DIVA X HD》(CUSA02908) 的本机验证器 `out/bb-probe` 已经能跑到开场影片：
视频侧在正常解码并在 EOF 后完全 drain（`state40=4, q330=0, eof3da=1`），
但音频通道 `ch0+0x74 == 1` 一直不归零，导致 `movie->state` 停在 `3`，`seqOpening` 不结束、标题不出现。

**这就是当前唯一 P0。**

---

## 2. 目录结构

```
doubao/
├── README.md                     ← 本文件（移交文档）
├── PROMPT.md                     ← 可直接复制给接手 AI 的提示词
├── INVENTORY.md                  ← 上传/未上传文件清单与原因
├── bin/
│   └── bb-probe                  ← 本机验证器（2.6 MB，x86-64）
├── evidence/
│   ├── REPLY-GEMINI-20261211.md  ← Gemini 的完整分析（已 git am 合入）
│   ├── ASK-GEMINI.md             ← 我提给 Gemini 的问题
│   ├── EVIDENCE.md               ← 已证事实（含更正）
│   ├── gemini-analysis.patch     ← Gemini 原始补丁
│   ├── gem_probe.gdb             ← 区分 H1/H2/H4 的三点探针
│   └── logs/                     ← 探针、构建、运行日志原文
├── extras/                       ← /workspace 根目录下的说明与补丁
└── workspace/                    ← 仓库源码/文档镜像（不含大目录）
    ├── src/                      ← HLE 实现（runtime_*.c）
    ├── gpu-shim/                 ← BB_ 统计与开关
    ├── scripts/ tools/ port/ docs/ ds/ HANDOFF/ tests/ ...
    ├── build.sh run.sh README.md LICENSE .gitignore
```

`workspace/` 是仓库关键文件的镜像；仓库本身也在 `main` 分支，可直接克隆。

---

## 3. 已确认事实（不要重复查）

### 3.1 视频侧是好的

```
ALLOC_QUEUE 1 / CREATE_DECODER 1 / DECODE 209 / PICINFO 209 / FLUSH 1
```
约 80 秒、2.7 FPS，每渲染帧一次 Decode + 一次 GetPictureInfo。
Decode guest 返回地址 `0x800449142`。「Decode 从未调用」是旧结论，已推翻。

### 3.2 影片文件读取是好的

`BB_MOVIE_IO=1` 实测：游戏用 `pread` 按 512 KB 顺序读 `/app0/rom/movie/opening.avc`；
`BB_MOVIE_MAX_BYTES=2097152` 让最后一次读取裁成 6144 字节，之后返回 EOF，Decode 随之停止。

### 3.3 Gemini 的更正：正常终态是 4，不是 5

- `movie->state`：`1=Preparing, 2=Ready, 3=Playing, 4=Normal Finished, 5=Error`
- `4` 写在 guest `0x1d06df`；`seqOpening` Phase 1（guest `0x1d0ac0`）在 `seq_state==0xb` 时
  检查 `movie->state != 3` 就走正常淡出、销毁 movie、进 Phase 2 → `seqTitle`。
- 所以不要再等 `state=5`；5 是错误态。

### 3.4 三点探针实测（`evidence/logs/gem_probe_gdb.log`）

```
TICK#5  mstate=2 play=1
VID#1   state40=3 q330=0 eof3da=1
VID#3   st3d0=4 q330=0 eof3da=1
VID#4   state40=4 q330=0 eof3da=1
AUD#1   ch0=0x101cd300a0 st70=0 st74=1
AUD#2   ch0=0x101cd300a0 st70=0 st74=1
AUD#3   ch0=0x101cd300a0 st70=0 st74=1
TICK#9  mstate=3 play=1
```

判读：视频侧已 drain 完毕（`state40=4, q330=0, eof3da=1`），
音频侧 `st74=1` 使 `0x504690(0)` 持续返回真，**确认 H2**。

---

## 4. 当前代码改动

| 文件 | 开关 | 状态 |
|---|---|---|
| `src/runtime_file.c` | `BB_MOVIE_IO=1` | 打印 movie/.avc/.ogg 的 read/pread |
| `src/runtime_file.c` | `BB_MOVIE_MAX_BYTES=n` | 影片文件累计读满 n 字节后 EOF（默认关） |
| `src/runtime_file.c` | `BB_MOVIE_AUDIO_MAX_BYTES=n` | **刚加，尚未端到端验证**：.ogg 累计读满 n 字节后 EOF（默认关） |
| `src/probe.c` | `BB_IMPORT_CALLS=<子串>` | 打印导入索引/GOT/调用点 |
| src/runtime_videodec2.c | `BB_VD2_MAX_FRAMES=n` | n 帧后 Decode 报无图（默认关） |

全部默认关闭，不改变游戏行为。

---

## 5. 下一步（接手后第一件事）

跑一次端到端验证 H2 修复方向：

```sh
mkdir -p /tmp/dou && : > /tmp/dou/pad
cd /workspace/pdxhd-aot
BB_GAME_DIR=/workspace/xhd-run BB_DMEM_MB=12000 TU_DEBUG=sysmem BB_VBLANK_HZ=240 \
BB_IMPORT_STUBS=1 BB_NO_GPU_PATCH=1 \
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
BB_PAD_FILE=/tmp/dou/pad BB_PAD_QUIET=1 DISPLAY=:77 SDL_VIDEODRIVER=x11 \
BB_MOVIE_MAX_BYTES=2097152 BB_MOVIE_AUDIO_MAX_BYTES=2097152 BB_MOVIE_IO=1 \
setsid timeout 600 out/bb-probe /workspace/aot-out/.bbwork/data/boot-linked.bin \
  --content-profile /workspace/aot-out/.bbwork/data/content.bin \
  --app0 /workspace/xhd-run --user /workspace/xhd-run/user --timeout 560 \
  > /tmp/dou/run.log 2>&1 < /dev/null &
```

预期：
- `AUD st74` 从 `1` 变 `0`；
- `movie->state` 从 `3` 变 `4`；
- 日志出现 Phase 2 / seqTitle 的实际 draw，画面脱离全黑。

若音频仍未结束：对 `ch0+0x74`（本次样本 `0x101cd30114`，每次运行地址不同）下 gdb 硬件观察点，
找出谁写 1 / 谁应该写 0，再修 `src/runtime_audio.c` 或 NGS2 桥接（`src/runtime_ngs2.c` / `src/ngs2_bridge.cpp`）。

---

## 6. 工具链与地址换算

```sh
# 构建（GCC 12 有 -Werror 误报，必须 clang）
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh   # 增量约 15 秒

# 显示
pgrep -x Xvfb >/dev/null || (nohup Xvfb :77 -screen 0 1920x1080x24 -nolisten tcp >/tmp/xvfb77.log 2>&1 &)
```

- gdb 断点 = `0x800000000 + guest vaddr`
- `objdump -D -b binary` 的地址和它打印的 call 目标都是**文件偏移** = `guest vaddr + 0x4000`
- 例：`movie_tick` vaddr `0x1d05e0` → gdb `0x8001d05e0` → objdump `0x1d45e0`

---

## 7. 禁止事项

1. 不要改游戏原始文件；必须替换时先备份、实验后还原。
2. 不要用 gdb 改 guest 内存当最终修复；诊断可以，修复必须落到代码、可重复运行。
3. 不要强写 `TaskLogo.state(0xfc)`、`movie->state(+0xc)`、`seqOpening+0xd1` 来“让画面过去”。
4. 不要再说「Decode 未调用」「白屏=渲染坏」「68.8 MB 上传是主因」——都已证伪。
5. 手机沙盒不能执行二进制；不要建议在手机上装工具跑 `bb-probe`。
6. 不确定就写「待确认」，不要用「应该/可能」掩盖。

完整规则见 `workspace/ds/07-踩坑与误判.md` 与 `workspace/ds/08-AI工作协议.md`。
