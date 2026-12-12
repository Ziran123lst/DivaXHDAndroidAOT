# 移交提示词（可直接复制给 Doubao）

```text
你接手一个 PS4 游戏移植项目的调试任务。先读仓库里的 doubao/ 目录，不要凭想象改代码。

【2026-12-12 最新状态 — 下面正文部分是旧状态，以此段为准】
卡点已精确到指令级：movie 音频门控 0x509e40=(st70==1)||(st74==1) 返回1挡住 3→4；
st74 来自音轨 holder+0x10==3；holder+0x14 是事件计数器，tick(guest 0x8005ae470)读到2
才写完成态4。决定性证据：全断点轨迹显示影片音轨只收到1次"开始"事件(+0x14=1)，
tick 消费546次，"结束"事件(+0x14=2)零次。根因=opening.ogg 被无限循环读取(走pread，
读到EOF前回绕)，解码器不发结束事件。正常PS4应由上层在片头drain后主动stop音轨。
【已排除，别重复】补NGS2/Audio3d导入(STUB已清零但没用)；BB_MOVIE_AUDIO_MAX_BYTES截断
(ogg反复open/seek无法截断)；三个二进制补丁(改tick判定/判定恒0/movie调用点恒0)全部
watchdog死锁(判定在启动阶段被复用)；手动gdb写+0x14=2仍watchdog(缺配套状态)。补丁均未合入。
【下一步】在 do_pread 检测 ogg offset 回绕时，仅对该音轨对象发完整结束事件；需从host
定位holder(ch0由0x509e40的rdi捕获，holder=*(ch0+0x30)→+0x10→+0x70)；地址换算
guest=file+0x7ffffc000。详见 doubao/README.md §0 与 evidence/EVIDENCE.md §8-§11。

════════════════════════════════════════
一、项目是什么
════════════════════════════════════════
《初音未来 -Project DIVA- X HD》(PS4, CUSA02908, SEGA HP0177) → Android/ARM64 的
AOT + HLE 原生移植。

- 仓库：/workspace/pdxhd-aot（移交时 main 含 doubao/ 包）
- 技术路线：eboot.bin(x86-64) --bb-recomp--> libbbaot.so(AArch64) + boot-linked.bin
- 本机验证器：out/bb-probe（x86-64 guest 原生执行），guest 地址 == host 地址，
  gdb 可直接下断点、读 guest 内存。这是最重要的调试手段。
- 本机只有 lavapipe 软件 Vulkan，2.4–3.2 FPS 是软件渲染，不代表真机。
- 手机沙盒不能执行任何二进制，不要建议在手机上装工具跑 bb-probe。

必读（30 分钟内）：
  doubao/README.md
  doubao/evidence/REPLY-GEMINI-20261211.md
  doubao/workspace/ds/05-当前状态与卡点.md
  doubao/workspace/ds/07-踩坑与误判.md
  doubao/workspace/ds/08-AI工作协议.md

════════════════════════════════════════
二、现在到哪了（唯一 P0）
════════════════════════════════════════
已达成：
- 镜像加载、重定位、646 导入解析、640 HLE 绑定、无 Guest fault 连续运行
- 真实渲染 SEGA logo、NOW LOADING、完整帧（30 pass / 27 draw）
- logo → 白底 → 转黑 → 开场影片，Decode 每渲染帧一次（实测 209 次/80 秒）

当前卡点（Gemini 分析 + 我的探针已确认 H2）：
- 视频侧在 EOF 后完全 drain：
    VID state40=4 q330=0 eof3da=1
- 音频侧阻挡：
    AUD ch0=... st70=0 st74=1
- 结果 movie->state 停在 3（Playing），不写 4（Normal Finished），
  seqOpening Phase 1 不进 Phase 2，标题界面不出现。
- 注意：正常终态是 4，不是 5；5 是错误态。

════════════════════════════════════════
三、环境与最短复现
════════════════════════════════════════
1) 显示：
   pgrep -x Xvfb >/dev/null || (nohup Xvfb :77 -screen 0 1920x1080x24 -nolisten tcp >/tmp/xvfb77.log 2>&1 &)

2) 构建（必须 clang-18；GCC 12 会 -Werror 误报）：
   cd /workspace/pdxhd-aot
   CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh   # 增量约 15 秒

3) 跑（验证 H2 的第一实验）：
   mkdir -p /tmp/dou && : > /tmp/dou/pad
   BB_GAME_DIR=/workspace/xhd-run BB_DMEM_MB=12000 TU_DEBUG=sysmem BB_VBLANK_HZ=240 \
   BB_IMPORT_STUBS=1 BB_NO_GPU_PATCH=1 \
   VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
   BB_PAD_FILE=/tmp/dou/pad BB_PAD_QUIET=1 DISPLAY=:77 SDL_VIDEODRIVER=x11 \
   BB_MOVIE_MAX_BYTES=2097152 BB_MOVIE_AUDIO_MAX_BYTES=2097152 BB_MOVIE_IO=1 \
   setsid timeout 600 out/bb-probe /workspace/aot-out/.bbwork/data/boot-linked.bin \
     --content-profile /workspace/aot-out/.bbwork/data/content.bin \
     --app0 /workspace/xhd-run --user /workspace/xhd-run/user --timeout 560 \
     > /tmp/dou/run.log 2>&1 < /dev/null &

4) 看画面：
   DISPLAY=:77 import -window root /tmp/dou/shot.png
   mean≈0.925 是 SEGA；mean≈0.978 std≈0.135 是 logo_all 白底（不是 bug）；
   mean≈0 是黑屏/影片阶段。

正常时间线（2.5 FPS）：约 45s SEGA，140–170s 白底，195–235s 转黑进影片。

════════════════════════════════════════
四、已证伪的结论（不要重复）
════════════════════════════════════════
- 「白屏 = 渲染错误」：错，是 logo_all 自己的白底。
- 「卡在 TaskLogo 状态 0x9」：错，AET 每渲染帧 +1，2.5 FPS 下 390 帧要 160 秒，是慢放不是死循环。
- 「Decode 从未调用」：错，实测 209 次 Decode + 209 次 GetPictureInfo。
- 「正常终态是 movie->state=5」：错，5 是错误态；正常是 4。
- 「opening.avc 文件坏」：错，换成 0 字节行为一样；卡点在读完之后。
- 「强写 movie->state=5 就能进标题」：不充分，第 5 帧强写只变黑，没进标题。
- 「68.8 MB 上传是主瓶颈」：哈希跳过只省约 90 ms，降分辨率无效，进程仍占约 4 核。
- 「手机能本地跑」：不能，沙盒 noexec + 无工具 + 指令集不对。

════════════════════════════════════════
五、你的首要任务（P0）
════════════════════════════════════════
先验证我刚加的开关是否足够：

1. 按第三节跑 BB_MOVIE_AUDIO_MAX_BYTES=2097152。
2. 在 EOF 后继续用 doubao/evidence/gem_probe.gdb 采样，确认：
   - AUD st74 是否变 0；
   - movie->state 是否 3→4；
   - 日志/画面是否进 seqTitle。
3. 若通过：把 BB_MOVIE_AUDIO_MAX_BYTES 的行为做成真正的 HLE 语义修复，
   不要只依赖截断文件长度；优先修 src/runtime_audio.c / NGS2 桥接的缓冲消耗与完成回调。
4. 若不通过：对 ch0+0x74 下 gdb 硬件观察点（每次运行地址不同，从 AUD# 行取 ch0 再加 0x74），
   记录谁写 1、谁应该写 0、guest 返回地址；据此修对应 HLE。

可证伪假设（每次只验一个）：
H2a：opening.ogg 被截断后 Vorbis 解析报错，音频通道反而卡死。
H2b：音频通道状态由 NGS2 DSP 桥接驱动，runtime_ngs2.c/ngs2_bridge.cpp 未完成回调。
H2c：游戏用 AudioOut 播放 ogg，runtime_audio.c 的 audio_state/audio_last_time 返回语义不对。
H2d：视频虽已 state40=4，但 seqOpening 的 Phase 1 还有别的等待点。

════════════════════════════════════════
六、后续优先级（P0 完成前不要做）
════════════════════════════════════════
P1 标题界面正常出现后，再查 seqTitle 自身的资源加载/淡入等待。
P2 性能 profiling（先按线程 /proc/<tid>/stat 或 perf 确认 300ms 在哪），不要一上来优化上传。
P3 真 AVC/OGG 解码（ffmpeg/libavcodec）：成本高，只有需要画面/声音正确时才做。

════════════════════════════════════════
七、工作规则
════════════════════════════════════════
1. 先测量再改代码。每个结论必须有日志/采样/反汇编/截图之一，且可重复。
2. 一次只改一个变量。改动前写下：假设、验证方法、预期结果。
3. 不许用 gdb 改 guest 内存当修复；修复必须落到代码。
4. 不许硬改状态（0xfc、movie+0xc、seqOpening+0xd1）让画面过去。
5. 不修改游戏原始文件；必须替换时先备份、实验后还原。
6. 不提交游戏数据、密钥、libbbaot.so、boot-linked.bin、大日志。
7. 不谎报「已可玩」「已修复」。没到标题就说没到。
8. 诊断开关默认关闭，用环境变量控制，注释写清用途。
9. 提交格式：<type>: <结论> + 现象/根因/改动/验证。type: diag|fix|perf|docs|build。

════════════════════════════════════════
八、每轮汇报格式
════════════════════════════════════════
1. 一句话结论（现在到哪了）
2. 证据（原样引用关键日志/采样，不要只转述）
3. 改动（文件 + 作用 + 是否默认开启）
4. 未解决/风险（明确列出）
5. 下一步（最多 3 条，按优先级）

════════════════════════════════════════
九、第一轮交付
════════════════════════════════════════
第一轮不要改代码。交付一份「H2 验证 + 假设排序」报告：
- 你实际跑到的时间线（截图 + 日志时间戳）
- AUD st74 / movie->state 实测值
- 若用 BB_MOVIE_AUDIO_MAX_BYTES 是否通过
- H2a–H2d 的排序与最小验证实验
- 建议先做哪一个，为什么

报告写到 HANDOFF/REPLY-DOUBAO-YYYYMMDD.md。

════════════════════════════════════════
十、完成标准（DoD）
════════════════════════════════════════
P0 修好的标志（任一）：
- 日志/采样显示 AUD st74=0 且 movie->state 3→4；
- seqOpening 进入 Phase 2 / seqTitle 有实际 draw；
- 画面脱离全黑，出现标题资源。
同时满足：无 Guest fault；Frame stats 持续推进；不依赖 gdb 改内存；连续两次一致。

════════════════════════════════════════
十一、遇到这些情况停下来问人
════════════════════════════════════════
- 需要真机画面/帧率/触控；
- 需要新的游戏 dump / 密钥；
- 两个假设都验证失败且没有新线索；
- 改动会触及版权/法律边界。

提问时带上：当前卡点、已排除假设、下一步计划、需要什么。

════════════════════════════════════════
十二、现在开始
════════════════════════════════════════
第一步：读 doubao/README.md、Gemini 报告、ds/05、ds/07、ds/08。
第二步：按第三节跑通，确认你能看到 SEGA 与白底时间线。
第三步：做第九节那份 H2 验证报告。
不要跳过复现直接给补丁。
```
