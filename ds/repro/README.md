# 复现包：能传什么、不能传什么

> 目的：让另一台机器（或另一个 AI）能独立跑出同样的现象、同样的日志。
> 结论先说：**脚本和证据能上 GitHub，运行所需的游戏数据不能。**

## 1. 为什么不能「全部上传」

| 东西 | 体积 | 能不能进仓库 | 原因 |
|---|---|---|---|
| `ds/repro/`（脚本、文档） | < 100 KB | ✅ 已上传 | 纯文本 |
| `out/bb-probe` | 2.6 MB | ⚠️ 不建议 | 构建产物，`build.sh` 15 秒可重建 |
| `out/gpu/libbbgpu.so` | 103 MB | ❌ | 构建产物，且 `.gitignore` 已排除 `*.so`；GitHub 单文件 100 MB 上限 |
| `data/boot-linked.bin` | 14 MB | ❌ | 由游戏 eboot 重编译得到，含游戏代码 |
| `xhd-run/`（游戏本体） | **9.1 GB** | ❌ | 版权内容（`rom/` 8.4 GB + `patch/` 646 MB） |

所以「让 Gemini 克隆仓库就能跑」不成立。它要么拿到离线包，要么只能做静态分析。

## 2. 三条可行路径

### A. 离线包（推荐，机器对机器）
```sh
sh ds/repro/pack.sh /tmp/bbpack          # 不含 rom，约 120 MB
WITH_ROM=1 sh ds/repro/pack.sh /tmp/bbpack  # 含 rom，约 9 GB
```
产物 `/tmp/bbpack.tar.zst` 里带 `bin/`（bb-probe + libbbgpu.so）、`data/`、`game/`、`ds/`、`MANIFEST.txt`（含 sha256）。
对方解包后 `sh ds/repro/run.sh` 即可，路径用环境变量覆盖（见 `run.sh` 头部注释）。

> 游戏数据只在你自己控制的机器之间传，别公开。

### B. 只给证据（适合让远程 AI 做分析）
把 `ds/repro/logs/` 和 `ds/06-逆向笔记.md`、`ds/repro/EVIDENCE.md` 给它。
它能读到：日志原文、反汇编地址、结构体偏移、已排除假设。
它不能做：跑游戏、改代码验证、看画面。

### C. 给它一台能跑的环境
要求：x86-64 Linux、8 GB 内存、`lavapipe`（`mesa-vulkan-drivers`）、`Xvfb`、`clang-18`、`gdb`，以及 9.1 GB 游戏数据。
有这台机器才谈得上「远程跑实验」。

## 3. 本机一条命令复现

```sh
# 1) 显示
pgrep -x Xvfb >/dev/null || (nohup Xvfb :77 -screen 0 1920x1080x24 -nolisten tcp >/tmp/xvfb77.log 2>&1 &)

# 2) 构建（GCC 12 会因 -Werror 误报失败，用 clang）
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh

# 3) 跑
sh ds/repro/run.sh

# 4) 看画面（约 205 秒后进入影片阶段，之后全黑）
DISPLAY=:77 import -window root /tmp/shot.png
```

## 4. 目录内容

```
ds/repro/
├── run.sh                     参数化启动（路径全部走环境变量）
├── pack.sh                    打离线包（可选含 rom）
├── EVIDENCE.md                当前已证事实 + 未决问题（给远程 AI 读）
├── logs/                      关键日志摘录（不含游戏内容）
└── gdb/
    ├── a_capture_movie.gdb    抓 seqOpening 的 movie 指针与状态
    ├── b_watch_movie.gdb      对 movie+0xc 下硬件观察点 + 统计 videodec2 入口
    ├── c_skip_logo_fast.gdb   仅加速用：快进 logo AET 时间轴
    └── d_vd2_trace.gdb        追踪 videodec2 各入口，打印 CreateDecoder 的 guest 返回地址
```

## 5. 用 gdb 脚本的注意事项

- 断点地址 = `0x800000000 + guest vaddr`；`objdump -b binary` 打印的是**文件偏移**，`文件偏移 = vaddr + 0x4000`。
- `gdb -batch` 被 `timeout` 杀掉时进程会停在断点处，脚本结束后必须 `kill -CONT <pid>`。
- 硬件观察点用 `watch *(int*)(addr)`；命中后打 `$pc` 和 `bt`，不要停太久（guest 线程会被一起冻住）。
