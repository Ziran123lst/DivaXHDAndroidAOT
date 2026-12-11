# 初音未来：歌姬计划 Future Tone DX（PS4 → Android ARM64 AOT）全流程移植、音频修复与性能优化技术手册

> 本文档完整记录 `DivaFTAndroidAOT`（`CUSA08053`）从最初跑通启动、修复 3D 渲染与存档、根治 PS4 音频爆音与高延迟，到实现 **100% 原生 ARM64 执行、100% 保留原生 2048×2048 阴影画质、1080p 连续 1,800 帧稳 60.0 FPS（0 次周期卡顿）** 的全链路工程实践。

---

## 1. 项目全景与核心架构

### 1.1 为什么是「100% 原生 ARM64 AOT」

与传统模拟器的动态二进制翻译（JIT）不同，本项目采用 **静态提前重编译（AOT）+ 原生 HLE 运行时 + 原生 Vulkan 后端** 架构：

1. **零 JIT / 零运行时指令翻译**：PS4 游戏主程序 `eboot.bin`（x86-64）已离线静态重编译为原生 ARM64 共享库 `libbbaot.so`，运行期由 CPU 直接原生执行 ARM64 机器码。
2. **原生 PS4 系统库替代（HLE）**：内核线程、信号量、文件系统、存档、音频（`libSceNgs2` / `libSceAudioOut`）、视频（`libSceAvPlayer`）、截图与内容搜索（`libSceContentExport` / `libSceContentSearch`）全部在 `libbbprobe.so` 中以原生 C/C++ 实现。
3. **原生 Vulkan GPU 后端**：基于 `shadPS4` 视频核心改造的 `libbbgpu.so`，直接将 PS4 GCN PM4 命令流翻译为 Vulkan 命令，通过内置开源驱动 **Mesa Turnip（`libvulkan_freedreno.so`）** 驱动高通 Adreno GPU。

### 1.2 系统分层架构图

```mermaid
flowchart TD
    A["Android 启动器 (MainActivit2 / DisplayActivity / AudioBridge / SaveDialogBridge)"]
    B["libbbprobe.so (PS4 HLE 运行时: 内核 / 文件 / 存档 / NGS2 音频 / FFmpeg 视频 / JPEG 导出)"]
    C["libbbcpu.so (AOT 调度器 + host_call_arm64.S 跳板 + 缺失分支回退)"]
    D["libbbaot.so (静态重编译后的 PS4 eboot.bin ARM64 原生代码)"]
    E["libbbgpu.so (shadPS4 Vulkan 渲染后端: PM4 解析 / DrawPrep / DrawPipe / 着色器缓存)"]
    F["Mesa Turnip Vulkan 驱动 (libvulkan_freedreno.so, TU_DEBUG=sysmem)"]
    G["Android HardwareBuffer (AHB) 3-Buffer Swapchain + AudioTrack 低延迟输出"]

    A --> B
    B --> C
    C <--> D
    B --> E
    E --> F
    F --> G
    B --> G
```

### 1.3 参考测试环境

- **SoC / CPU**：高通骁龙 8 核 ARMv8.1-A+（支持 LSE 原子指令）：3×小核 (`cpu0-2`, 1.90 GHz) + 4×大核 (`cpu3-6`, 2.61 GHz) + 1×超大核 (`cpu7`, 2.80 GHz)
- **GPU / 驱动**：Adreno 735 + 内置 Mesa Turnip 26.3 (`libvulkan_freedreno.so`)
- **编译工具链**：Android Bionic 原生 `clang/clang++` + `CMake/Ninja`，全栈 `-O3 -march=armv8.1-a -fomit-frame-pointer`

---

## 2. 第一阶段：核心功能打通与渲染/崩溃修复（v1 ～ v19）

### 2.1 3D 渲染黑块修复：HTILE 元数据误拦截（v12）

- **现象**：开启快速清屏优化后，片头正常，但进入 3D 渲染画面出现大量黑块。
- **根因**：`gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp` 中的 `fast_clear_cs`（`pgm_hash == 0x900ef98d`）拦截了所有匹配的 Compute 清屏任务，错误地把**深度缓冲 HTILE 元数据清除**当成了普通颜色清除，导致深度缓冲元数据损坏，3D 深度测试大面积失效。
- **修复**：在 `fast_clear_cs` 入口增加 `!texture_cache.IsMeta(dst_addr)` 保护，仅允许单层、非 MSAA 的 2D 颜色目标走 `vkCmdClearColorImage`，确保深度 HTILE 元数据正常流向 `IsComputeMetaClear -> ClearMeta`。

### 2.2 存档系统修复与内置 UI 实现（v15）

- **现象**：
  1. 无法写入存档，每次重进游戏都被当作全新存档；
  2. 打完一首歌准备保存时直接闪退；
  3. 点击圆圈键进入存档界面时闪退，修复闪退后又丢失存档对话框 UI。
- **根因与修复**：
  1. **存档读写与目录持久化（`src/runtime_savedata.c`）**：补齐 `libSceSaveData` 挂载、目录创建、读写与同步提交协议，确保存档落盘至应用私有/共享持久化目录，重进游戏可正确加载。
  2. **曲后 `+0x118465` 闪退修复（`cpu/guest_cpu_aot.cpp`）**：补齐 AOT 静态重编译遗漏的存档回调分支，彻底解决结算存档崩溃。
  3. **应用内覆盖层存档 UI（`divaft-port/aot/launcher/SaveDialogBridge.java`）**：将容易在 SurfaceView/全屏切换时引发窗口令牌崩溃的独立 `Dialog` 替换为应用窗口内的 `FrameLayout` 覆盖层 UI，并实现同步 `dismissNow()`，完整恢复存档确认/新建/覆盖交互界面。

### 2.3 视频播放卡顿修复（v17）

- **现象**：播放 2D PV/片头视频时音频流畅，但视频画面一卡一卡。
- **根因**：`libSceAvPlayer` 软解 H.264 为单线程，且解码后存在高开销像素格式转换。
- **修复（`src/runtime_services.c` / FFmpeg 解码路径）**：启用 FFmpeg 多线程帧解码（`thread_count`）并实现直接 `YUV420P → NV12` 零多余拷贝转换，彻底消除视频掉帧卡顿。

### 2.4 PV 鉴赏截图导出 & 自定义加载界面背景（v17 ～ v19）

- **现象与需求**：
  1. PV 鉴赏模式按 `△` 键截图后，最初导出的图片为纯黑；
  2. 支持指定外部目录，将自定义截图展示在 PV/节奏游戏加载界面。
- **修复**：
  1. **纯黑截图修复（v18，`src/runtime_jpeg.c` + `gpu/`）**：原本读取的回读缓冲未包含最新呈现帧，改为通过 **Live Vulkan Frame Capture** 直接抓取当前提交到 Swapchain 的真实画面帧并编码为标准 JPEG 自动导出到 `/storage/emulated/0/Pictures/DIVA`。
  2. **自定义加载图目录（v19，`src/runtime_content.c` / `src/runtime_jpeg.c`）**：完整实现 `libSceContentSearch` 与外部截图目录扫描，支持在启动器 UI 中自定义路径并持久化到 `diva-paths.ini`。

### 2.5 游戏中 `OPTIONS → 音量调节` 闪退修复（v22.1）

- **现象**：游戏过程中按下 `OPTIONS` 键，选择进入「音量调节」时立刻闪退。
- **日志定位**：`STOP: AOT: native code is missing an entry at +0x128cce`。
- **根因与修复（`cpu/guest_cpu_aot.cpp`）**：反汇编 `eboot.bin` 确认该处为音量设置开关跳转表的 3 个未重编译分支：`+0x128cce` (case 6)、`+0x128cfa` (case 7)、`+0x128d12` (case 8)。在 `cpu/guest_cpu_aot.cpp` 实现带 8 字节指令签名校验的 `DivaPauseVolumeFallback`，彻底根治音量菜单闪退。

---

## 3. 第二阶段：音频系统全链路修复（v11 / v14 / v20）

DIVA 作为高精度音乐节奏游戏，音频系统的**音质、音量平衡、无爆音与超低延迟**直接决定可玩性。我们按根因分四步完成了从「无声/满幅白噪/500 ms 延迟」到「无损低延迟」的改造：

| 问题阶段 | 表现现象 | 根本原因 | 关键修复与代码位置 |
|---|---|---|---|
| **1. 无声** | 早期版本只有静音桩 | `libSceNgs2` 仅 45 行空桩 | 完整移植 `shadPS4` 的 `libSceNgs2`（`src/ngs2/*`） |
| **2. `.farc` 爆音** | 播放 `button.farc`/`se.farc` 音效时发出刺耳满幅白噪声 | PS4 使用 `wf=0x1c` 索尼 128 滤波器 4-tap 浮点 HE-VAG；且游戏传入 `dataSize=7x`、`numSamples=2x`，解码器越界把后续 C++ 堆内存当音频解码 | 实现 `kHevagCoefs[128][4]` 浮点预测解码；精确识别 VAG 硬件结束标志（`flag=0x01/0x05` 与 `00 07 77...` 哨兵帧）及循环标记（`0x04/0x06 -> 0x03` + `SamplerExitLoop`） |
| **3. 延迟高达 ~500 ms** | 按键声比画面晚半拍，节奏游戏无法游玩 | `runtime_audio.c` 启动时存在无节流死循环线程，将 64 KiB Linux 管道预塞满静音（固定积压 ~341 ms）；Java 端未启用低延迟模式 | 移除预塞静音线程，改为 `sceAudioOutOutput(s)` 事件驱动直推混音 + `O_NONBLOCK` 实时管道；`AudioBridge.java` 启用 `PERFORMANCE_MODE_LOW_LATENCY` + `THREAD_PRIORITY_URGENT_AUDIO` |
| **4. Slide 音效过大** | 节奏游戏中滑条（Slide）音效震耳欲聋，盖过 BGM | `MasteringVoice::Mix` 在输入通道×输出通道与矩阵尺寸不完全一致时（如单声道 SFX 下发 `1×2` 或 `2×2` 衰减矩阵），直接丢弃矩阵并以 100% 满增益混入 | 修复 `src/ngs2/ngs2_mastering.cpp` 矩阵路由逻辑，按矩阵实际维度应用衰减系数；单声道→立体声默认应用 `-3 dB`（`0.70710678f`）等功率声像 |
| **5. 音乐偶发小爆音** | 播放过程中偶尔出现轻微「噼啪」杂音 | ① 音量阶跃跳变产生高频脉冲；② BGM+SFX 叠加峰值削波；③ 4 KiB 管道（~21 ms）在帧抖动时偶尔欠载 | ① `VoicePort::smoothedVolume` 64-sample 线性增益斜坡；② `ConvertRenderOutput` 与 `fifo_mix_pump` 双端加入 `-1.4 dBFS`（`0.85f`）软削波限幅器；③ Android Audio FIFO 扩容至 **8192 B（~42 ms）**，`sink_put` 上限增至 `4× period` |

---

## 4. 第三阶段：全链路性能优化（从 30 FPS 卡顿到 1080p 连续 1,800 帧稳 60.0 FPS）

> **优化铁律**：自 v16 起严格遵循两条红线——**绝不降低原生 2048×2048 阴影与游戏画质**、**100% 原生 ARM64 执行零翻译**。

### 4.1 历代性能演进实测总表（*Weekender Girl* 3D PV）

| 版本 | 分辨率 / 阴影 | 实测帧率 | 帧时间中位数 / 最慢帧 | 关键性能指标突破 |
|---|---|---|---|---|
| **v10–v12** | 720p / 缩放阴影 | 30–45 FPS（频繁死锁/掉帧） | 不稳定 | 第 ~360 帧异步 EOP 死锁、`VkRecorder` 40.4% 同步停顿 |
| **v13–v14** | 720p / 缩放阴影 | 59.9–60.0 FPS | `16.66 ms` / ~25 ms | 解开 EOP 死锁、直录指令、240 Hz 翻转时钟 |
| **v16** | 1080p / **100% 原生 2048 阴影** | ~52–56 FPS | — | `VkPipelineCache` 持久化，热启动着色器编译提速 **29.5×** |
| **v18–v19** | 1080p / **100% 原生 2048 阴影** | 56.3–57.1 FPS（偶发 83 ms 掉帧） | `17.69 ms` / `83.7 ms` | 全栈 `-O3 -march=armv8.1-a`，但存在 `31.4% GPU ticks` + 13 次核抢占 |
| **v20** | 1080p / **100% 原生 2048 阴影** | 59.4–60.0 FPS | `16.66 ms` / `20.8 ms` | 大核绑核（0 抢占）、关闭 GPU Readbacks（`GPU ticks 0.2%`）、3 线程 DrawPrep（命中率 `94.5%`） |
| **v22** | 1080p / **100% 原生 2048 阴影** | **59.8–60.0 FPS**（GPU 空闲 `14.5%–16.6%`） | `16.66 ms` / 偶发 60 ms | 默认 `TU_DEBUG=sysmem` 绕过 Adreno GMEM 反复 `LOAD+STORE`（比 `gmem` 40.3 FPS 暴涨 **+48%**） |
| **v23** | 1080p / **100% 原生 2048 阴影** | **连续 1,800 帧稳 60.0 FPS** | `16.66 ms` / `20.6–24.7 ms` | 关闭每 10s `smaps_rollup` 扫描，**0 frames over 1.5x median**；`BB_HOT_PAGES=1` + 64M StreamBuffer / 32M ConstantRing |

### 4.2 GPU 管线与同步优化详解

1. **解开异步 EOP 标签死锁（v13，`video_out.cpp` / `driver.cpp` / `equeue.cpp`）**
   - 将 `port->flips_in_flight[buf_id]` 的递增从 `sceVideoOutSubmitEopFlip` 提交点移至 `VideoOutDriver::SubmitFlip`（`GfxFlip` 中断入队点），并给 `EqueueInternal::WaitForEvents` 的零超时轮询分支补齐互斥锁，彻底解开 `HonestLabels == false` 下的 `WaitVoLabel` 死锁，释放完整 CPU/GPU 异步并行度。
2. **消除 `VkRecorder` 40.4% 同步停顿（v13，`vk_scheduler.cpp` / `vk_breadcrumbs.cpp`）**
   - DIVA 每帧包含约 29 次 EOP 提交，后台 `VkRecorder` 延迟录制线程会在每次提交末尾阻塞在 `WaitDeferredSignals`。默认改为主线程直录，并关闭 Turnip 上逐 Draw 的 `VK_AMD_buffer_marker` 调试写入。
3. **默认关闭 DIVA 无需的 `Relaxed` GPU Readbacks（v20，`gpu/shim/core/emulator_settings.h`）**
   - `Relaxed` Readbacks 原为《血源诅咒》捏脸（FaceGen）准备，在 DIVA 上会强行插入大量同步等待，导致 `GPU ticks` 占比高达 `31.4%`。对 DIVA 默认禁用后，`GPU ticks` 骤降至 **`0.2%`**，画质零损失。
4. **240 Hz 无锁 Vblank（v13 / v20，`gpu/shim/core/emulator_settings.h`）**
   - 原版启动器传入 `BB_VBLANK_HZ=60` 时，任何单帧超过 `16.67 ms`（哪怕只有 `16.8 ms`）都会被硬性拖入下一个 60 Hz 周期，直接断崖跌至 30 FPS。对 DIVA 自动升级为 **240 Hz Vblank**，既消除半帧断崖，又由游戏自身 60 FPS 逻辑保持顺滑锁 60。

### 4.3 Adreno / Turnip 驱动与着色器优化详解

1. **`TU_DEBUG=sysmem` 即时模式大提速（v22，`gpu/shim/vk_driver_loader.cpp`）**
   - **原理**：Adreno 默认采用分块渲染（GMEM），每个 RenderPass 都需要将 Tile 缓冲在片上 GMEM 与系统 DRAM 之间执行 `LOAD + STORE`。而 DIVA 每帧有 ~20 个中小型 RenderPass（阴影、后处理、Bloom、角色层、UI），频繁 GMEM 换入换出反而成为巨大带宽瓶颈。
   - **实测对比（1080p 原生 *Weekender Girl*）**：
     - `TU_DEBUG=gmem`：`40.3 – 41.4 FPS`
     - `TU_DEBUG=sysmem`（现已设为 Turnip 默认，可通过环境变量覆写）：**`59.8 – 60.0 FPS`**，且 GPU 线程仍有 **`14.5% – 16.6%` 空闲余量**！
2. **持久化 `VkPipelineCache` 与外置着色器缓存（v16 / v21 / v22，`gpu/shadps4/video_core/cache_storage.cpp`）**
   - 将 Turnip 编译后的二进制管线持久化为 `driver.vkcache`，二次启动着色器预热速度提升 **29.5×**。
   - 支持通过 `BB_SHADER_CACHE_DIR` / `diva-paths.ini` / `bbport.ini` 加载外置着色器缓存目录或 `.zip` 压缩包（实测 146 条管线 `16 ms` 内瞬间载入）。
   - 将 `shadPS4:PipelineCacheIO` 磁盘落盘线程设为 `BbThreads::MakeBackground()`（`SCHED_IDLE`），防止写缓存时抢占大核导致掉帧。

### 4.4 CPU 调度、内核锁与内存热路径优化详解

1. **全栈 ARMv8.1-A `-O3` 编译（v18–v19）**
   - 对 `libbbgpu.so`、`libbbcpu.so`、`libbbprobe.so` 统一启用 `-O3 -march=armv8.1-a -fomit-frame-pointer`，充分利用 ARMv8.1-A 原生 LSE 原子指令（`ldadd`/`cas`），大幅降低多线程无锁队列与计数器的总线开销。
2. **GPU 核心线程自动绑大核/超大核 + 提权（v20，`gpu/shim/bbport_threads.h`、`liverpool.cpp`、`vk_draw_pipe.h`）**
   - 自动解析 `/sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_max_freq`，将 `shadPS4:GpuCommandProcessor`（`nice -8`）与 `bb:DrawRec`（`nice -6`）锁定在全部大核+超大核（如 `cpu3-7`），并在 Android 动态调整 cpuset 时自动重新绑核。
   - 真机实测：单帧线程抢占从 **13 次（引发 83.7 ms 掉帧）** 降至 **0 次**。
3. **移动端 `DrawPrep` 线程数调优（v20，`vk_draw_prep.cpp`）**
   - 桌面端默认 6 个后台 DrawPrep 线程在 8 核手机上会严重争抢大核与 L2/L3 缓存。精简为 **3 个工作线程** 后，预准备管线命中率由 **`26%` 飙升至 `69% – 94.5%`**。
4. **彻底根除每 10 秒 60–67 ms 定期小卡顿（v23，`gpu/shadps4/core/libraries/videoout/driver.cpp`）**
   - **真机抓包定位**：每间隔 10 秒必现一次 60–67 ms 的规律掉帧。追踪到 Present 线程每 10 秒调用 `PrintMemorySplit()` 读取 `/proc/self/maps` 和 `/proc/self/smaps_rollup`——在 1.5 GB / 3,296 个 VMA 的 Android 进程上，内核读取 `smaps_rollup` 必须持 `mmap_lock` 全量遍历页表，直接冻住呈现线程与所有缺页处理 60+ ms！
   - **修复与实测**：改为仅在显式设置 `BB_MEM_SPLIT=1` 时启用。真机连续 6 个 5 秒统计窗口（**连续 1,800 帧**）全部跑出 **`60.0 FPS`**、最慢帧 **`20.6–24.7 ms`**、`stddev 0.96–1.46 ms`、**`0 frames over 1.5x median`**！
5. **服装切换页面与高动态写入优化（v23，`region_manager.h`、`buffer_cache.cpp`、`vk_constant_ring.h`）**
   - 默认开启 **`BB_HOT_PAGES=1`**（支持 `BB_HOT_PAGES=0` 关闭），将每帧重复写入的动态缓冲页提升为热页，消除服装切换页面高达 **452 次/秒** 的 `mprotect` 跨核 TLB 广播风暴。
   - Android 默认 `StreamBuffer` 从 `32 MiB` 翻倍至 **`64 MiB`**，`ConstantRing` 从 `16 MiB` 翻倍至 **`32 MiB`**，大幅减少高 Draw 场景的环形缓冲回绕等待。

---

## 5. 第四阶段：Android 启动器设计与工程防踩坑指南

### 5.1 无损子类化启动器架构（`MainActivit2 extends MainActivity`）

早期尝试完全重写 `MainActivity` 时发现原版 `MainActivity$PerfOption` 内部集成了分辨率（`BB_INTERNAL_WIDTH`/`HEIGHT`）与 GSR2 缩放配置逻辑，直接替换容易破坏原生分辨率切换。因此 v22.2/v22.3 采用了极其干净的**无损子类化方案**：

- 保留原版 `MainActivity` 字节码一字不动；
- 新增 [`divaft-port/aot/launcher/MainActivit2.java`](../divaft-port/aot/launcher/MainActivit2.java) 继承 `MainActivity`，在 `AndroidManifest.xml` 中以等长 12 字符 UTF-16LE 将入口 `MainActivity` 替换为 `MainActivit2`；
- 覆写 `getPreferences(int mode)` 返回 `getSharedPreferences("MainActivity", mode)`，无缝继承用户已保存的游戏目录与画质设置；
- 在原版界面中动态注入「着色器缓存目录」与「加载界面截图目录」两个选择按钮，并将路径持久化写入独立的 **`diva-paths.ini`**（避免被原版 `MainActivity` 每次启动重写 `bbport.ini` 时清空）。

### 5.2 关键工程防踩坑清单（必读）

1. **严禁漏链 `host_call_arm64.o`（曾导致 v22.1/v22.2 黑屏 0 帧）**
   - 编译 `libbbcpu.so` 时**必须同时链接** `guest_cpu_aot.o`、`guest_cpu_native.o` 和 `host_call_arm64.o`。漏链会导致运行时报 `cannot locate symbol "bbcpu_host_call"`，游戏启动即黑屏。
   - [`scripts/android/build_native_arm64.sh`](../scripts/android/build_native_arm64.sh) 已内置 `nm -D libbbcpu.so | grep " T bbcpu_host_call"` 自动校验。
2. **严禁对 `libbbprobe.so` 使用 `--allow-shlib-undefined`**
   - 必须严格链接，把任何缺失符号拦截在编译期而不是留到手机运行时闪退。
3. **Android APK `.so` 无压缩存储与 4 字节对齐**
   - 打包 APK 时所有 `lib/arm64-v8a/*.so` 必须以 `-0`（无压缩）写入，执行 `zipalign -f -p 4`，并使用 `apksigner` 生成 v2 + v3 签名。

### 5.3 一键构建与自动化基准测试

所有原生引擎构建、离线 Java 桩编译（52 个轻量级 Android SDK 编译桩，无需下载 500 MB Android SDK）、DEX 合并、APK 签名与 1080p 3D PV 自动化基准脚本均已集成到 [`scripts/android/`](../scripts/android/)：

```bash
# 一键完成：libbbgpu.so + libbbcpu.so + libbbprobe.so + MainActivit2 DEX + 签名 APK
BASE_APK=releases/DIVA-Launcher-v19-CustomLoadScreen-FullO3.apk \
DEPS_PREFIX=/path/to/bionic_deps/prefix \
OUT_APK=releases/DIVA-Launcher-custom.apk \
bash scripts/android/build_all.sh

# 自动化 1080p 3D PV 性能回归测试（支持附加 BB_WAIT_TRACE=1 BB_SECTIONS=1 等诊断参数）
GAME_DIR=/path/to/CUSA08053 \
LIBS_DIR=out/android-arm64/libs \
ASSETS_DIR=/path/to/unpacked_apk_assets \
bash scripts/android/bench_pv_1080p.sh perf_test 80
```

---

## 6. 下一步高负载攻坚方向（如《骸骨乐团》`pv_255` 320+ Draws/Frame）

从真机游玩《骸骨乐团》（`pv_255`，单帧高达 **320–328 draws/frame**，接近 *Weekender Girl* 的 2 倍）采集的 `diva-boot.log` 中，已明确识别出下一阶段冲刺满 60 FPS 的三大核心瓶颈：

1. **`DrawPipe` Stage A/B 串行阻塞（`OnSubmit:2448` 等待 `68%–73%`）**：
   - 328 draws/frame 下 `stage B`（`bb:DrawRec`）单核负载高达 `74%–78%`，导致 `Rasterizer::OnSubmit()` 的 `DrainDrawPipe()` 长时间阻塞 `stage A`。可通过 `BB_SECTIONS=1` 精确定位 `DrawRecord` 内最耗时的子阶段并裁剪每 Draw 的 Vulkan 状态/描述符开销。
2. **高 Draw 场景 `DrawPreparation` 命中率骤降（仅 `8.6%`：`7,251` 命中 / `76,717` 未命中）**：
   - `not ready 0, unavailable 0, checksum 0, stale 0` 说明大量 Draw 甚至未被扫描器提前准备，导致主线程同步执行 `GetGraphicsPipeline` 与资源绑定。
3. **TextureCache 内存预算误驱逐（`1700 / 1695 MiB`）**：
   - 设备 GPU Heap 高达 `8,481 MiB`，但 512 MiB 的 `BDA Page Table Buffer` 被计入 1,695 MiB 纹理缓存预算，导致每 5 秒触发一次 `memory pressure` 驱逐（最高 187 张纹理/5s），引发重复上传与 `GPU ticks` 飙升（`36%–43%`）。
