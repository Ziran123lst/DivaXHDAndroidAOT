# 越过 logo 之后：seqOpening 卡在「影片永远在播」，以及 68.8 MB/帧的上传瓶颈

> 承接 `ASK3.md`（状态 0x9 不是卡死，是 AET 按帧推进）。本轮把序列推进到 0xa 之后，
> 定位到两个新的、互相独立的阻塞点。所有数据来自真实运行（lavapipe，1920×1080）。

---

## 1. 帧率瓶颈：每帧上传 68.8 MB 图像（已量化）

`BB_IMAGE_SYNC_LOG=1` + `BB_FRAME_STATS=1`：

```
Image refreshes (5 s, 1 images): 0x10c421f100 1920x1120 fmt 97 tile 8: 16x 1101 MB flags 0x44
Image sync: GPU write 0x10c421f100+0x41a0000 over image 0x10c421f100 1920x1120 fmt 97 flags 0xc0
Stall: 400.7 ms frame; GPU thread on CPU 1.6 ms; 68.8 MB image uploads, 0.0 MB buffer uploads
       27 draws, 7 dispatches; GPU thread user 1.4 ms, kernel 0.3 ms
```

- 图像 `0x10c421f100`：**1920×1120、fmt 97 = `R16G16B16A16_SFLOAT`、4 层**（`0x41a0000` = 68.8 MB = 4 × 17.2 MB）。
- 每帧被 compute 全量写一遍（68.8 MB 落到 guest 内存），随后又整图上回传到 Vulkan（68.8 MB）。
- **GPU 线程每帧只花 1.3–1.6 ms，400 ms 全花在这次上传**；`blocked: host copies 96–99%`。
- 连带数据：`guest waited for the previous frame 1.0x 288 ms/frame`，`Frame stats: 2.4–3.2 FPS`。

结论：**logo 序列 399 帧 @ 2.5 FPS = 160 s**（实测 t=45 s 出 SEGA、t=105–165 s 纯白、t≈195 s 转黑，完全对得上）。
`ASK.md` 里记的「清屏 compute 未走 fast_clear」就是这张图；现有 fast-clear 快路径
（`vk_rasterizer.cpp:2148`，`cs 0x900ef98d`）只接受 **单层** 且 hash 固定，覆盖不到它
（`img.info.resources.layers == 1` 这一条就会把它挡掉）。

## 2. 新的卡点：seqOpening 的影片永远「在播」

转黑后 `sceVideodec2CreateDecoder -> 1920x1088` 成功，但：

```
gdb -p <pid> -ex 'b *vd2_decode'      -> 30 s 内 0 次命中
```

即 **`sceVideodec2Decode` 从来没有被调用过**，播放器停在 prepare 之后、第一帧之前。

### 2.1 状态机（guest `0x1d0750` = seqOpening::Update）

`this+0xb0` 是子对象，状态在 `sub+0x10`：

| 状态 | 行为 |
|---|---|
| 0 | 置 `this+0xd0=1`，切 0xa |
| 0xa | 构造 Movie（`new(0x28)`，读 `rom/movie/opening.avc` @ guest `0x1d0925` 引用），切 **0x14** |
| 0x14 | 每帧轮询：`movie==NULL` → 0x1e；`this+0xd1!=0` → 收尾；`movie->state(0xc)==1` → **直接 return（在播）**；`==5` → 收尾；否则 0x1e |
| 0x1e/0x1f | `vtbl[2](this,1/2)`，序列结束 |

实测采样：

```
TaskLogo rdi=0x1019532cd0 state=0x7 -> force 0xa
seqOpening rdi=0x1019526b60 state=0x0  movie=(nil)
seqOpening rdi=0x1019526b60 state=0x14 movie=0x101929e490 movie_state=0x1
```

`movie_state` 恒为 **1**（playing），所以 0x14 分支每帧 return，序列永远不结束。
把 `this+0xd1` 置 1（收尾标志）后，seqOpening::Update 立即不再被调用（序列确实结束了），
画面 白 → 黑，随后**再次停住**（日志停在 280 行，无新分配、无新线程、无 Decode 调用）。

### 2.2 与影片文件无关

把 `rom/movie/opening.avc` 换成 **0 字节** 再跑，行为完全一样（CreateDecoder 成功、
Decode 仍 0 次、仍然黑屏）。所以卡点在 prepare 之后、喂包之前，**不是文件读取/长度问题**。
（实验后已把原文件还原，162 MB。）

### 2.3 结论

`libSceVideodec2` 的 HLE 只做到「CreateDecoder 返回成功」，播放器线程随后等待的
某个东西（解码器就绪事件 / compute queue 完成信号 / 输出帧回调）没有被 HLE 触发。
下一步应在这条线程上抓 guest 栈：**SIGUSR2 的 `thread_dump` 只打出了 2 帧就停**（转储不完整），
需要改用「在 guest 0x5xxxxx 范围扫 RIP」或给 `thread_dump` 加超时。

## 3. 本轮代码改动（已提交）

1. `src/runtime_videodec2.c`：新增 `BB_VD2_MAX_FRAMES=<n>`——超过 n 帧后 `Decode` 返回
   `is_valid=0`（等价于真实流结束）。**当前无效**：播放器根本走不到 Decode，此开关留作
   解码打通后的「跳过片头」手段。
2. `src/probe.c:546`：`snprintf(line, ..., "%s", text)` 改成 `%.440s`——本机 GCC 12 的
   `-Werror=format-truncation` 会直接编译失败（`text[1024]` → `line[512]`）。
   注意：`build.sh` 对 `src/*.c` 用 `-Werror`，本机需要 `CC=/tmp/cc-nowerror bash build.sh`
   才能过（另有 `runtime_atlas.c:209` 的 `-Werror=maybe-uninitialized` 误报，未改）。

## 4. 建议的下一步（按收益排序）

1. **修 68.8 MB/帧上传**：把 fast-clear 快路径扩展到多层（`layers>1` 时 `layerCount=layers`），
   或对「整图被 GPU 覆写」的 refresh 直接跳过上传。FPS 2.5 → 10~20，logo 从 160 s 降到 20~40 s，
   后续所有调试都会快一个数量级。
2. **补 videodec2 的「就绪」信号**：让播放器进到 Decode 循环；之后 `BB_VD2_MAX_FRAMES=2`
   即可 1 秒跳过片头，直接进 seqTitle。
3. 若只要截图：可以在 seqOpening 的 0x14 状态把 `this+0xd1` 置 1（已验证可行），
   但之后的 seqTitle 仍然黑屏，说明标题序列还有自己的等待点。
