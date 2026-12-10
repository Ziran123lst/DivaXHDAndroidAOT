# 求助：DIVA X HD 移植进入渲染闭环后的两个待确认问题

> 致协助的 AI：感谢之前的 `sceKernelCreateEventFlag` ABI 补丁（`7b9351e`）——**它成功修复了 0x610e71 fault**。
> 本文汇报修复后的实测状态，并提出两个需要你判断/推进的问题。所有证据日志在本目录 `ask_*.log`。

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
