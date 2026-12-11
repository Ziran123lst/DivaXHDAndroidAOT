# DS 接手包 — DIVA X HD (CUSA02908) 移植

> 这是给**新接手的 AI / 工程师**的完整上手包，目标：读完这个目录，不用回溯任何聊天记录，
> 就能在这台机器上构建、运行、调试、继续推进本项目。
>
> 最后更新：2026-12-11 · 对应提交 `1290882`（诊断开关已提交，见 [05](05-当前状态与卡点.md)）

---

## 60 秒速览

| 问题 | 答案 |
|---|---|
| 这是什么项目 | 《初音未来 -Project DIVA- X HD》(PS4 CUSA02908) → Android/ARM64 的 AOT + HLE 原生移植 |
| 现在能跑到哪 | 引擎能真实渲染出 **SEGA logo → CRYPTON → 白底**，随后进入开场影片，但**影片一帧都没解码** |
| 卡在哪 | ① 影片 HLE 只出黑帧、按帧推进 + lavapipe 2.4–3.2 FPS → 看起来停在全黑（**Decode 实际每帧都在调用**）；② 之后的 `seqTitle` 尚未验证 |
| 最终目标 | 真机（Adreno + Turnip）跑起来；本机只是 x86-64 验证引擎，**不能**代表真机画面/帧率 |
| 最重要的规则 | **先测量再改代码；不要为了让画面往前走而硬改 guest 状态**（已经踩过 3 次坑，见 [07](07-踩坑与误判.md)） |

---

## 先读这三份（30 分钟）

1. **[01-项目背景.md](01-项目背景.md)** — 项目是什么、两条执行路径、已完成到什么程度。
2. **[05-当前状态与卡点.md](05-当前状态与卡点.md)** — 现在具体卡在哪、哪些假设已经被排除。
3. **[03-运行与复现.md](03-运行与复现.md)** — 逐字可用的启动/截图命令，先让画面跑起来。

然后按需读：

| 文件 | 什么时候读 |
|---|---|
| [02-环境与构建.md](02-环境与构建.md) | 要改 C/C++ 代码、重新构建时 |
| [04-调试手册.md](04-调试手册.md) | 要 attach gdb、反汇编、采样 guest 状态时 |
| [06-逆向笔记.md](06-逆向笔记.md) | 要理解 TaskLogo / AET / seqOpening / videodec2 / 图像上传的实现细节 |
| [07-踩坑与误判.md](07-踩坑与误判.md) | **动任何补丁之前必读**，避免重复已经证伪的结论 |
| [08-AI工作协议.md](08-AI工作协议.md) | 接手第一天读一遍，按里面的流程工作 |
| [09-速查表.md](09-速查表.md) | 查地址、路径、环境变量、日志关键字 |
| [ASK-GEMINI.md](ASK-GEMINI.md) | **向外部 AI 求助的任务书**：EOF 后 drain 卡点的假设与最小实验 |
| [archive/](archive/) | 需要看历史求助原文与证据索引时 |

---

## 最短复现路径

```bash
# 0) 显示（本机无头，必须）
pgrep -x Xvfb >/dev/null || (nohup Xvfb :77 -screen 0 1920x1080x24 -nolisten tcp >/tmp/xvfb77.log 2>&1 &)

# 1) 构建（用 clang-18；GCC 会因 -Werror 误报失败，见 02）
cd /workspace/pdxhd-aot
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh

# 2) 跑（GPU 模式，lavapipe 软件 Vulkan）
mkdir -p /tmp/run && : > /tmp/run/pad
BB_GAME_DIR=/workspace/xhd-run BB_DMEM_MB=12000 TU_DEBUG=sysmem BB_VBLANK_HZ=240 \
BB_IMPORT_STUBS=1 BB_NO_GPU_PATCH=1 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
BB_PAD_FILE=/tmp/run/pad BB_PAD_QUIET=1 DISPLAY=:77 SDL_VIDEODRIVER=x11 \
setsid timeout 900 out/bb-probe /workspace/aot-out/.bbwork/data/boot-linked.bin \
  --content-profile /workspace/aot-out/.bbwork/data/content.bin \
  --app0 /workspace/xhd-run --user /workspace/xhd-run/user --timeout 800 \
  > /tmp/run/run.log 2>&1 < /dev/null &

# 3) 看画面（约 45 s 出 SEGA，105–165 s 白底，195 s 后转黑进影片）
DISPLAY=:77 import -window root /tmp/run/shot.png
```

按键：`echo cross > /tmp/run/pad; sleep 1; : > /tmp/run/pad`（SEGA → CRYPTON 有效，白屏阶段无效）。

---

## 目录内容

```
ds/
├── README.md                  ← 你在这里
├── 01-项目背景.md              游戏信息、目标、技术路线、里程碑、边界
├── 02-环境与构建.md            依赖、构建命令、已知编译坑、产物位置
├── 03-运行与复现.md            逐字命令：GPU/CPU-only、截图、按键、日志判读
├── 04-调试手册.md              gdb 配方、地址换算、反汇编、采样模板、环境变量
├── 05-当前状态与卡点.md        最新事实、已排除假设、下一步优先级
├── 06-逆向笔记.md              TaskLogo/AET/seqOpening/videodec2/图像上传 的逆向细节
├── 07-踩坑与误判.md            已经走过的弯路（避免重复）
├── 08-AI工作协议.md            验证流程、提交规范、禁止事项、汇报格式
├── 09-速查表.md                路径/地址/环境变量/文件/术语 速查
├── 10-接手提示词.md            可直接复制给新 AI 的完整任务书
├── archive/                   历史交接原文（ASK3、ASK4、DIAG_SUMMARY、KEY_FILES）
└── assets/                    关键截图（SEGA logo、NOW LOADING、白屏现场）
```

---

## 一句话交接

> 渲染链路已经通了（真实帧、真实 shader、真实 draw），现在的问题不是「画不出来」，
> 而是「游戏逻辑停在开场影片的 prepare 之后」——`libSceVideodec2` 的 HLE 只实现了
> `CreateDecoder` 返回成功，播放器等待的「解码器就绪 / 首帧输出」信号从未发生。
> 先把这件事查清，再谈标题界面和真机。

---

## 给新 AI 的第一条提示词（可直接复制）

> 下面是精简版；**完整任务书见 [10-接手提示词.md](10-接手提示词.md)**（含环境、已证伪结论、
> P0 调查步骤、汇报格式、完成标准），建议直接发那一份。

```
你接手一个 PS4 游戏移植项目：《初音未来 -Project DIVA- X HD》(CUSA02908) 的
AOT/HLE 原生移植，仓库在 /workspace/pdxhd-aot。

请先完整阅读 ds/ 目录（从 ds/README.md 开始），特别是：
- ds/01-项目背景.md
- ds/05-当前状态与卡点.md
- ds/07-踩坑与误判.md
- ds/08-AI工作协议.md

当前卡点：开场影片在正常解码但只出黑帧、2.7 FPS 下片长被拉长 20 倍（`Decode` 每帧各一次，已更正）；
movie->state 恒为 1(playing)，序列永不结束；之后 seqTitle 仍黑屏。

要求：
1. 先用 ds/03 的命令复现，确认你能看到 SEGA logo 和随后的白底/黑屏时间线。
2. 任何结论必须有日志/采样/截图证据，写进 HANDOFF/ 并在 ds/05 更新。
3. 不要硬改 guest 状态来「让画面过去」——ds/07 记录了这样做的后果。
4. 改动前先说明假设、验证方法、预期结果；一次只改一个变量。
```
