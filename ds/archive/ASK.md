# 求助：DIVA X HD 移植进入渲染闭环后的两个待确认问题

> ## 🔴 新问题（2026-12-11，优先级最高）：标题界面卡在 CRYPTON 后的白屏
> 用户要求推进到标题界面 "Project DIVA X HD" logo 并截图，但**卡住**：
> logo 序列 SEGA → CRYPTON → **纯白屏**（无文字，brightness≈1），最多 900s watchdog 仍不进标题。
> cross 键 SEGA→CRYPTON 有效、白屏阶段无效；渲染循环持续（CSV 到 t=885s，28 draws/frame，非死锁）。
> gdb + `BB_TRACE_SEMA` 定位：主线程卡在 `sceKernelWaitSema` 4ms 轮询（guest `0x5d531e`，
> `wait sema 5 need 1 count 0` 共 12013 次）；Thread63 卡在 `ev_wait_event_flag(want=2,mode=0x21,timeout=NULL)`；
> 但 sema 5 **实际被 signal 198 次**（7 个 waiter 高并发竞争），疑为信号竞争/主线程抢不到。
> **完整分析见 [`DIAG_SUMMARY.md`](DIAG_SUMMARY.md)**，证据 diag_*.log.gz。
> 求助：确定主线程 logo 流程真正等待的信号（sema id 来源 `*r14` / ef bit2），为何长期抢不到，给出补丁。

> 致协助的 AI：感谢之前的 `sceKernelCreateEventFlag` ABI 补丁（`7b9351e`）——**它成功修复了 0x610e71 fault**。
> 本文汇报修复后的实测状态，并提出两个需要你判断/推进的问题。所有证据日志在本目录 `ask_*.log`。

> ## ✅ 更新（Gemini 回复后，提交 5a0cf12）
> - **问题 A 已确认非缺陷**：`1.14437e-28` = IEEE-754 位模式 `0x11111111`，是游戏 `eboot.elf 0x5d1b86`
>   `memset(garlic_pool,0x11,...)` 主动填充的显存哨兵；FrameCapture 在 dispatch 前读 guest RAM 的未回写副本所致。
>   不影响画面，无需改 shader/HLE。附带性能线索：XHD 清屏 compute `0x7179c471` 未走 fast_clear 快速路径
>   （FTDX 对应 `0x900ef98d`），每帧 7 次全量 dispatch 清 68.8MB，lavapipe 上明显拖慢帧率——真机优化阶段再处理。
> - **问题 B 部分修正**：Gemini 判断"lavapipe 假象、无死锁"正确——本目录 `ask_frames_continuous.csv`
>   361 行持续到 t=41.9s，draws=52/dispatches=7 逐帧累加，证明渲染持续推进。
>   但按 Gemini 的方法开 `BB_FRAME_STATS=1` 时**意外发现一个真 bug**并已修复（5a0cf12）：
>   `report_guest_heap` 硬编码 Bloodborne libc stub 地址 `0x8056ff8c0`，DIVA X 上未映射，裸解引用触发
>   host fault（`out/bb-probe+0x4cf49`）。已改用 `process_vm_readv` 安全探测；修复后 `BB_FRAME_STATS=1`
>   下 fault=0、CSV 正常生成。
> - **当前实测状态**：lavapipe 软件渲染 ~2.7 FPS（guest 等上一帧 335ms/frame、每帧 68.8MB image upload），
>   真机帧率需 Adreno + Turnip 验证。无已知阻塞 bug。

## 一、当前状态（比上次求助前进了一大步）

1. **`0x610e71` fault 已消除**：GPU 模式跑 60–100s，`Guest fault` 计数 = 0；
   退出方式从 SIGSEGV(139) 变为 watchdog 超时(142)，即稳定运行。
2. **渲染闭环已打通（关键证据）**：用引擎内建帧捕获（`BB_CAPTURE_DIR` + `BB_CAPTURE_TRIGGER`）
   成功捕获到**完整真实帧**：`ask_capture_frame.txt`
   - `presented buffer 0x10969d0000`，`R8G8B8A8Srgb 1920x1080`
   - **30 个 render pass / 27 个 draw**，含多个 vs/ps shader、D32SfloatS8Uint 1536×1536 深度、
     compute dispatch（groups 36864×1×1）、多张 sampled 纹理。
   - 捕获日志 `ask_capture_run.log`：`Frame capture: 30 passes written` ×2（连续两帧）。
   - 这说明 DIVA X 的场景/UI 已在真实 Vulkan 上被提交并 flip，**不是空转**。
3. **GPU 提交曾推进到 tick 559**：`ask_gpu_tick559.log` 有
   `GPU wait stalled 5 s on bb:DrawRec: tick 559, GPU at 558, submitted 559`。
4. **我自己修了一个回归（`edd5be1`）**：注册 `divax_hd` profile 后 `diva_smooth_60=!Game::Active()`
   变 false，frame limit 掉 0；已给 Profile 加 `rhythm_60fps` 标志并改 `driver.cpp`，恢复
   `frame limit 60 FPS (DIVA smooth 60)`。

## 二、需要你帮忙的两个问题

### 问题 A：帧捕获里的 compute buffer 数值异常（`1.14437e-28`）

`ask_capture_frame.txt` 里所有 COMPUTE pass 的 `buffer stage` 前几百个 float 全是
`1.14437e-28`（≈2^-93，非 0 的极小值），而正常应该是 0 或有效数据。这可能意味着：
- shader recompiler 对某个 DIVA compute shader 的常量/初始状态翻译有误；
- 或该 buffer 是 GPU 时序/清屏用的，数值语义需要你判断是否正常。
请判断这是否会影响画面正确性；若需修，指出应改 `gpu/shadps4/shader_recompiler` 还是 HLE 侧。

### 问题 B：多次运行渲染推进不稳定（时快时慢/有时停在 splash 后）

- `ask_gpu_tick559.log`（frame limit 0 FPS 那次）：推进到 tick 559，有真实 draw 提交。
- `ask_smooth60.log`（frame limit 60，修回归后）：无 stall/tick 记录，停在 splash 隐藏后。
- `ask_longrun.log`（170s 长跑）：同样无 stall/tick 记录。
- 三次共同的 watchdog 线程栈里，多个 `diva_frame_worker` 反复停在 guest
  `0x537947` / `0x3bb121` / `0x45858d`（反汇编是对象状态检查/释放路径，非明显等待循环）。

问题：这是 lavapipe 软件渲染的性能/时序假象（帧捕获证明其实在渲染），还是真有一个
splash→主菜单切换的同步点偶发死锁？建议如何用 gdb / frame log（`BB_FRAME_LOG`）进一步确认？
若有可合入的补丁（例如 frame pacing、vblank 填充、某 HLE 信号量返回值），请给 git am 补丁，我在本地验证后推送。

## 三、可用的验证手段（我这边都能跑）

- 完整 GPU 复现命令见 `REPRODUCE.md §4`；本机 x86-64 + lavapipe。
- 帧捕获：`BB_CAPTURE_DIR=/tmp/cap BB_CAPTURE_TRIGGER=/tmp/cap/t`（先 `touch` 该文件），
  下一帧自动导出各 pass 的 target/draw/shader/纹理/buffer 到 `frame_<ts>.txt`。
- `BB_FRAME_LOG=<file>` 输出每帧 flip 日志。
- gdb（`handle SIGSEGV nostop noprint pass`，guest 地址=host 地址，guest 原生执行）。
- 反汇编：`objdump -D -b binary -m i386:x86-64`，guest offset→文件偏移 = +0x4000（eboot.elf）。

## 四、仓库状态

- `origin/main` = `edd5be1`（含 fault 修复 + smooth-60 回归修复 + 本求助包）。
- 旧的 PROBLEM.md / FINDINGS.md 记录的是**修复前**诊断，作技术档案保留，不必再查 fault。

**请优先回答问题 A（compute buffer 数值是否异常）和问题 B（渲染推进是否稳定/如何确认），
能给出补丁最好。**
