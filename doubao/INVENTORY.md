# 上传清单与排除说明

## 1. 已上传（在 `doubao/` 内）

| 路径 | 体积（约） | 说明 |
|---|---:|---|
| `doubao/README.md` | 7 KB | 移交文档（现状、命令、禁止事项） |
| `doubao/PROMPT.md` | 11 KB | 可直接复制的移交提示词 |
| `doubao/INVENTORY.md` | 本文件 | 本清单 |
| `doubao/bin/bb-probe` | 2.6 MB | 本机验证器（x86-64 构建产物） |
| `doubao/evidence/` | 250 KB | Gemini 报告、求助任务书、已证事实、原始补丁、探针脚本 |
| `doubao/evidence/logs/` | 120 KB | 三点探针输出、运行日志、构建日志 |
| `doubao/extras/` | 600 KB | `/workspace` 根目录的优化指南与两个 patch |
| `doubao/workspace/src/` | 1 MB | 全部 HLE 源码（`runtime_*.c`） |
| `doubao/workspace/gpu-shim/` | 20 KB | `BB_` 统计与开关定义 |
| `doubao/workspace/scripts/` | 116 KB | 构建/准备/补丁脚本 |
| `doubao/workspace/tools/` | 4 MB | 逆向与调试工具 |
| `doubao/workspace/port/` | 14 MB | runtime 绑定层 |
| `doubao/workspace/docs/` | 2.5 MB | 项目文档与参考归档 |
| `doubao/workspace/ds/` | 416 KB | 前一轮接手包（含 10 篇文档、archive、assets） |
| `doubao/workspace/HANDOFF/` | 1 MB | 历史交接文档、截图、诊断日志 |
| `doubao/workspace/tests/` | 676 KB | 测试文件 |
| `doubao/workspace/{cpu,launcher,packaging,shader_build}/` | < 1 MB | 辅助目录 |
| `doubao/workspace/{build.sh,run.sh,README.md,LICENSE,.gitignore}` | 40 KB | 顶层脚本与说明 |

合计约 **28 MB**，均未包含游戏本体或游戏派生代码。

---

## 2. 明确未上传的东西

| 路径 | 体积 | 原因 |
|---|---:|---|
| `/workspace/xhd-run/` | 9.1 GB | **游戏本体**（`rom/` 8.4 GB + `patch/` 646 MB），版权内容 |
| `/workspace/ext/`、`/workspace/downloads/` | 各 6–9 GB | 游戏 dump / 下载缓存，版权内容 |
| `/workspace/aot-out/.bbwork/eboot.elf`、`boot-linked.bin` | 61 MB / 14 MB | 由游戏 eboot 解出/重编译，含游戏代码，**不是我的工作产物** |
| `out/gpu/libbbgpu.so` | 103 MB | 构建产物，超 GitHub 100 MB 单文件上限；源码在仓库里可重建 |
| `out/` 其余部分 | 334 MB | 编译中间产物 |
| `data/` | 509 MB | 运行期数据/截图缓存，含游戏派生内容 |
| `build/`、`third_party/` | 22 MB / 272 MB | 构建中间产物与第三方库，可重新拉取/构建 |
| 其他顶层目录（`divaft-full/`、`aot-tools/`、`shadps4/` 等） | 数 GB | 非本任务产物，且多为第三方源码/游戏数据 |

---

## 3. 如果接手方确实需要运行环境

用仓库里的 `ds/repro/pack.sh` 生成离线包：

```sh
sh ds/repro/pack.sh /tmp/bbpack
# 产物 /tmp/bbpack.tar.zst，含 bin/、data/、game/、ds/、MANIFEST.txt
```

- 默认不含 `rom/`，约 120 MB；
- `WITH_ROM=1` 才含游戏本体（约 9 GB），只能在你自己控制的机器之间传，不要公开。

---

## 4. 为什么 `doubao/workspace/` 是镜像而不是软链接

GitHub 不跟踪符号链接指向的仓库外内容；为了让接手 AI 下载后能直接读到全部关键文件，
这里把源码/文档复制了一份。仓库 `main` 分支本身仍是权威版本。
