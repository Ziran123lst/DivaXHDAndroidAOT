# 环境、构建与复现（逐字可用）

所有命令在 `/workspace/pdxhd-aot` 下执行。**交接环境可能路径不同**：把 `<REPO>` 替换为本仓库路径，
`<GAME_DIR>` 替换为已解密的正版游戏目录，镜像路径替换为实际 `boot-linked.bin`。

## 1. 依赖

```
- clang-18 / clang++-18（GCC 13 不支持 C++23 deducing this）
- Vulkan headers main（含 vk_video/）+ Vulkan loader、SDL3
- magic_enum 0.9.7（0.10.x 严格 static_assert 会撞 enum 范围）
- xbyak（/usr/local/include/xbyak）
- miniz 需 -fPIC 才能链入 .so
- 8 GiB cgroup 上限 → 关 LTO（BB_LTO=OFF），ninja -j2
```

pkg-config 需能找到 `vulkan` 和 `sdl3`。

## 2. 构建

```bash
cd <REPO>
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh
# 成功标志：Built <REPO>/out/bb-probe
# 产物：out/bb-probe (2.6MB) + out/gpu/libbbgpu.so (107MB)
```

自检：`git submodule update --init`（imgui + LibAtrac9）。引擎构建脚本会自动拉 submodule 并打 FSR-Vulkan 补丁。

## 3. CPU-only 复现（导入/加载闭环，0 fault，作为对照）

```bash
BB_GAME_DIR=<GAME_DIR> BB_DMEM_MB=12000 SDL_VIDEODRIVER=dummy \
  out/bb-probe <path/to/boot-linked.bin> --cpu-only \
  --content-profile <path/to/content.bin> \
  --app0 <GAME_DIR> --user <GAME_DIR>/user --timeout 45
```

预期：镜像加载、2 个链接模块初始化、进入 guest、致命未绑定 NID=0、**0 fault**、watchdog 超时。

## 4. 完整 GPU 模式复现（触发 fault）

```bash
BB_GAME_DIR=<GAME_DIR> BB_DMEM_MB=12000 TU_DEBUG=sysmem BB_VBLANK_HZ=240 \
BB_IMPORT_STUBS=1 BB_NO_GPU_PATCH=1 \
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
timeout 120 xvfb-run -a --server-args="-screen 0 1920x1080x24" \
env SDL_VIDEODRIVER=x11 out/bb-probe <path/to/boot-linked.bin> \
  --content-profile <path/to/content.bin> \
  --app0 <GAME_DIR> --user <GAME_DIR>/user --timeout 75 > fault.log 2>&1
```

关键环境变量（**不要删**）：
- `BB_NO_GPU_PATCH=1`：否则 Bloodborne 专用 game menu patch 写 `0x800f6f340` 越界。
- `BB_DMEM_MB=12000`：直接内存分配（游戏约需 5GB）。
- `TU_DEBUG=sysmem`：lavapipe/Turnip 系统内存路径。
- `BB_VBLANK_HZ=240`：识别 `DIVA smooth 60`（帧上限 60）。

预期日志尾部（真实证据见 `fault_repro.log`）：

```
Runtime: SystemService: splash screen hidden
Guest fault (signal 11) at guest offset 0x610e71, address 0xe84e
  GPR ... rdi=0x2e8 ...
  frame[0] pc=guest+0x610e71 ret=guest+0x4f8f26 ...
  XHDCHAIN tls_idx=0 r12=... table=0x... field78=0x... [field78+0x18]=0
    field78+0x18 = 0
Driver writes: 0 of the last 0
```

## 5. HLE 单元测试（可选，验证 HLE 层无回归）

```bash
make -C port/runtime test    # 16 套 / 1035 断言；需同级 divaft-aot 参考工程
```

## 6. gdb 诊断脚本用法

见 `gdb_watch.cmd` / `gdb_patch.cmd` 头部注释。要点：
- gdb 在 `run` 前不能给 guest 地址下断点（镜像未映射）→ 先在 `ev_create_event_flag` 断点停下再下观察点/断点。
- `handle SIGSEGV nostop noprint pass` 让程序自己的 fault handler 打印诊断。
- guest 地址 = host 虚拟地址（guest 代码在 host x86-64 原生执行，GUEST_CPU_NATIVE）。
