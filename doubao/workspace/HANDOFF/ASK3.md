# 状态 0x9 实测：不是卡死，是「按帧锁定」的 AET 在 2.5 FPS 下慢放

> 回应 Gemini 的 3 帧采样请求。采样在真实运行中完成（lavapipe，`BB_VBLANK_HZ=240`，
> `--app0 /workspace/xhd-run`，`boot-linked.bin` 为 `/workspace/aot-out/.bbwork/data/`）。
> 结论：**aet 非空、未被暂停、未被 end_frame 钳制、无外部时钟；`current_frame` 每调用一次
> 精确 +1.000，而调用频率 = 渲染帧率 ≈ 2.4 FPS**。所以 0x9 不是死循环，是 AET 时间轴被
> 帧率拖慢（60fps 时间轴跑在 2.4fps 上，慢 25 倍）。

---

## 1. 采样输出（原样）

### 1.1 第一次（卡在白屏阶段，3 帧）

```
HIT#1 TaskLogo=0x1019532cd0 state=0x9 target(0xf4)=390.000 aet=0x1020d242e8
  active=1 playing=1 flags=0x20000 start=210.000 end=399.000 cur=346.000 speed=1.000 clock=(nil) scene_fps=60.000
  player+0x40=0x10000 player+0x42=1 name='logo_all'
HIT#2 TaskLogo=0x1019532cd0 state=0x9 target(0xf4)=390.000 aet=0x1020d242e8
  active=1 playing=1 flags=0x20000 start=210.000 end=399.000 cur=347.000 speed=1.000 clock=(nil) scene_fps=60.000
  player+0x40=0x10000 player+0x42=1 name='logo_all'
HIT#3 TaskLogo=0x1019532cd0 state=0x9 target(0xf4)=390.000 aet=0x1020d242e8
  active=1 playing=1 flags=0x20000 start=210.000 end=399.000 cur=348.000 speed=1.000 clock=(nil) scene_fps=60.000
  player+0x40=0x10000 player+0x42=1 name='logo_all'
```

### 1.2 第二次（带墙钟时间戳，6 帧）

```
HIT#1 t=1796963878.627  state=0x9 target=390.000 aet=0x1020d22b78 cur=289.000 end=399.000
HIT#2 t=1796963878.977  state=0x9 target=390.000 aet=0x1020d22b78 cur=290.000 end=399.000
HIT#3 t=1796963879.464  state=0x9 target=390.000 aet=0x1020d22b78 cur=291.000 end=399.000
HIT#4 t=1796963879.864  state=0x9 target=390.000 aet=0x1020d22b78 cur=292.000 end=399.000
HIT#5 t=1796963880.269  state=0x9 target=390.000 aet=0x1020d22b78 cur=293.000 end=399.000
HIT#6 t=1796963880.773  state=0x9 target=390.000 aet=0x1020d22b78 cur=294.000 end=399.000
```

间隔 0.35 / 0.49 / 0.40 / 0.41 / 0.50 s，与 `Frame stats` 的 400–500 ms/帧一一对应。

## 2. 逐条排除 Gemini 列的 3 个假设

| 假设 | 实测 | 结论 |
|---|---|---|
| `aet == NULL` → GetCurrentFrame 恒 −1.0 | `aet=0x1020d242e8`，非空 | 排除 |
| `active/playing==0` 或 `flags & 4` | `active=1 playing=1 flags=0x20000` | 排除 |
| `end_frame < 390` 被 0x20000 钳制 | `end=399.000`，且 cur 在涨 | 排除 |
| `clock != NULL` 且虚函数恒 0 | `clock=(nil)` | 排除 |
| 步长过小 | 每帧 `+1.000`，但**每渲染帧才 +1** | **成立（第 4 类）** |

`AetObj::Update`（guest `0x385b50`）无外部时钟时的增量是
`xmm0 * (1/60) * speed(0x84) * scene_fps(aet->scene->0x10)`，实测 `xmm0` 恒为 **1.0**
（游戏传固定 tick），`speed=1`，`scene_fps=60` → 每次调用 **+1 帧**。
所以 AET 时间轴 = 帧计数，不是墙钟。

## 3. 量化对账（完全吻合）

`logo_all` 共 399 帧，2.4 FPS → 166 s。实测同一次运行：

| 墙钟 | 画面 | 亮度 mean/std |
|---|---|---|
| t=0–40 s | 启动 / 黑 | 0.009 |
| t=50–130 s | `Presented by SEGA`（SEGA 段，0–210 帧） | 0.925 / 0.216 |
| t=140–170 s | **纯白**（`logo_all` 白底，210–390 帧） | **0.978 / 0.135** |
| t≈205 s | 全黑 → 进入过场动画 | 0.000 |

`0.978` 与之前抓到的「白屏 bright=0.978」完全一致：那就是 `logo_all` 自己的白底，
不是渲染错误。`t≈205 s` 转黑时日志出现：

```
Runtime: sceVideodec2CreateDecoder -> 1920x1088 (black-frame HLE)
```

**即状态 9 已经满足 `cur >= 390` 切到 0xa，seqLogo 结束、seqOpening 启动、videodec2 被调用。**
之前「卡在 0x9 永不前进」是采样时机造成的误判（在 390 帧之前采样，加上 2.4 FPS 下每帧要 400 ms）。

## 4. 真正的瓶颈（同一次运行的 `Stall:` 行）

```
Stall: 400.7 ms frame; GPU thread on CPU 1.6 ms; 0 images registered, 71.9 MB image uploads, 0.0 MB buffer uploads
       27 draws, 7 dispatches, 57 submissions; GPU thread user 1.4 ms, kernel 0.3 ms
       ms in: resident 0.0, protect 0.1, image create 0.0, image refresh 0.0, staging 0.0, waiting for host copies 0.0
```

- 每帧 **68.8–71.9 MB image upload**，GPU 线程只花 **1.3–1.6 ms**。
- 400 ms/帧里几乎全部是上传/拷贝，`blocked: host copies 96–99%`。
- 这就是 ASK.md 里记的「XHD 清屏 compute 未走 fast_clear，每帧 7 次全量 dispatch 清 68.8 MB」的同一张图。

**FPS 从 2.4 提到 60，logo 序列就按实时播完（6.65 s），白屏问题自动消失。**

## 5. 建议（不要给状态 9 打补丁）

1. **首选**：修 68.8 MB/帧的全量上传（fast_clear / 整图覆写时跳过 upload / 只在脏页上传）。
   FPS 上去后 0x9→0xa 在 6.5 s 内自然完成，且这是移植真正需要的性能修复。
2. **临时验证用**（只为截图）：在 `AetObj::Update`（guest `0x385b50`）入口加 hook，把 `xmm0`
   按墙钟缩放（`xmm0 *= elapsed_ms / 16.667`），AET 即按实时推进。注意这会改变所有 AET 的
   时序，只适合诊断/截图，不适合作为交付补丁。
3. 强制跳过状态 9（把 `0xfc` 直接写 0xa）**不推荐**：它掩盖的是帧率问题，而且后续过场
   （videodec2 黑帧）仍然要按帧播完。

## 6. 偏移说明（避免后续对不上）

`objdump -D -b binary` 打印的是**文件偏移**，`文件偏移 = guest vaddr + 0x4000`。
Gemini 给的 `0x2a6850 / 0x6753b0 / 0x67555d / 0x675565` 都是 guest vaddr，正确；
在 objdump 输出里对应 `0x2aa850 / 0x6793b0 / 0x67955d / 0x679565`。

已核对的关键点：

- 跳转表 `0x6753b0`，13 个状态分支，`state > 0xd` 直接返回。
- 状态 8（`0x2a6b71..0x2a6c1a`）：`play(logo_all, start="crypton", end=NULL, flags=0x20000)`，
  再 `GetMarkerFrame("crypton_out")` → `0xf4`，切 0x9。
- 状态 9（`0x2a6c1f`）：`GetCurrentFrame` vs `0xf4`，`jb` 停留、否则写 `0xa`。
- `GetCurrentFrame`（`0x38c380`）：`aet=*(player+0x38)`；空则返回 `0x685904 = -1.0f`。
- `AetObj::Update` 的 0x20000 钳制分支（`0x385d76`）：`cur=end; flags|=1`，本例 `end=399 > 390` 不会触发。
