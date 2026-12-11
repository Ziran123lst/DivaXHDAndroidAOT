# 未绑定 NID 审计报告（CUSA02908 eboot）

> 审计日期：2026-12-09　｜　口径：真实 eboot 导入表 ∩ 未被 HLE wire 绑定的 NID

## 结论先行

**29 个未绑定 NID 全部由游戏随附的 bundled PRX 提供——18 个来自 `libc.prx`，11 个来自
`libSceFios2.prx`。没有一个需要新写 HLE 函数，它们也不是"真正缺失的函数"。**

这与 [`移植进度.md`](移植进度.md) 早前的 bundled 策略预判一致：游戏自带
`sce_module/libc.prx` + `libSceFios2.prx`（均为可加载 SELF），这两个库的私有 NID
走 PRX 加载即可解析，无需占用 HLE 桩位。

因此 HLE 侧的覆盖是完备的：

```
契约 646 = bundled 40 + 需绑定 606
需绑定 606 = 契约内 572 + eboot gap 34   → 全部已绑定
未绑定 29 = bundled PRX 私有 NID         → 加载 PRX 解决，非 HLE 缺口
```

## 审计口径与方法

此前"63 个未绑定"是早期数字（未补 gap、未区分 bundled）。本次用实际运行时装配重新测得：

1. `DivaxLoader` 解析真实 `eboot.bin`（861 个导入符号 / 461 个唯一 NID）。
2. `DivaxBootstrap`（从 `LoadResult` 构造）为所有"导入表 ∩ wire 已绑定"的 NID 分配桩。
3. 遍历导入表，`StubAddress(nid)==0` 即为真正未绑定 NID → **29 个**（已绑定 432）。
4. 用 `tools/audit_libmap.py` 还原 libcode→库名，并提取两个 bundled PRX 的导出 NID 交叉比对。

关键数据表：

| 项 | 值 |
|---|---:|
| eboot 导入符号数 | 781 |
| 唯一导入 NID 数 | 461 |
| 已绑定（wire 有实现，含 34 gap） | 432 |
| **未绑定** | **29** |
| 其中 libcode `o` = `libc` | 18（全在 `libc.prx` 导出） |
| 其中 libcode `C` = `libSceFios2` | 11（全在 `libSceFios2.prx` 导出） |
| 在 bundled PRX 导出中 | **29 / 29** |
| 在 shadPS4 NID 字典中 | 0 / 29（均为 PRX 私有 NID，字典不收录） |

## 29 个 NID 完整清单

modcode 均为单字符编码；`o/o` = libc/libc，`C/D` = libSceFios2/（模块键）。（NID 无公开符号名，
字典与契约均未命中。）

### libc.prx 提供（18 个，libcode `o`）

```
EH-x713A99c  DuW5ZqZv-70  ob5xAW4ln-0  tcVi5SivF7Q  c41UEHVtiEA
9yDWMxEFdJU  CkY0AVa-frg  VUzjXknPPBs  zvl6nrvd0sE  b-xTWRgI1qw
6ei1eQn2WIc  mnufPlYbnN0  nlaojL9hDtA  m5wN+SwZOR4  fiOgmWkP+Xc
uVRcM2yFdP4  Lyx2DzUL7Lc  iU0z6SdUNbI
```

### libSceFios2.prx 提供（11 个，libcode `C`）

```
bfgo2Otmqz0  X+7rIfY97Ps  6jTNxzXckKU  YlKCkfJL+Y8  q8CfetImdIY
w13Ojm7ON9o  FdjoqFQOlt0  OY8v8WDzn3s  2wvqS7Odb6M  vtHd00f0O50
U6Qhv-QWXTc
```

## 为什么这不是缺口

- **每个 NID 只占 1 个 GOT 槽**，且都是合法的 11 字符 base64 变体，解析链路正常。
- **全部命中 PRX 导出表**：`libc.prx` 有 2,165 个导出、`libSceFios2.prx` 有 170 个导出，
  29 个 NID 无一例外落在其中。运行时只要先加载这两个 PRX、把其导出挂到 eboot 的导入
  GOT 槽（guest→guest 直连），这 29 个调用即可回到真实 PRX 代码。
- **与 34 个 eboot gap 的区别**：gap 是"契约遗漏但有 HLE 绑定"的 NID，已用记录型桩补齐；
  这 29 个是"连 gap 都没有、但 PRX 提供"的 NID，属于 bundled 范畴，本就不该由 HLE 处理。

## 关于"变量/数据符号"的分支

早前假设剩余 NID 可能是数据符号（如 gap 中的 `g_stack_chk_guard`）。本次 29 个 NID 均为
PRX 私有且字典未收录，无法从公开符号名判断函数/变量；但这**不影响结论**——无论函数还是
数据，只要 PRX 导出表里有对应 NID，运行时按导出地址填充 GOT 槽即可，同样无需 HLE。
`g_stack_chk_guard`（libcode `n`=libkernel）已在 34 个 gap 中作为记录型桩处理，不在这 29 个之列。

## 已实现：bundled PRX 加载与接线（2026-12-09）

上述建议已全部落地到运行时代码，`divax_guest_runtime.cpp` 新增：

| 方法 | 作用 |
|---|---|
| `LoadModule(prx_path)` | 加载 PRX → 恒等映射 + RELATIVE 重定位 → 构建导出表 → 接 PRX 自身导入到 HLE |
| `ResolveImport(nid)` | 分派：`HLE 桩 > bundled PRX 导出 > 0` |
| `LinkImports(image)` | 按 `ResolveImport` 回填所有 GOT 槽，返回 hle/bundled/unresolved 统计 |
| `UnresolvedImportCount()` | 统计主映像仍无法解析的导入 NID 数 |

接线流程：`Load(eboot)` → `LoadModule(libc.prx)` → `LoadModule(libSceFios2.prx)` →
`LinkImports(image())`。实测结果：

- 加载前 `UnresolvedImportCount()==29`；加载两个 PRX 后 **==0**。
- 29 个 NID 全部解析为 PRX 导出地址（18 libc + 11 Fios2），且都不是 HLE 桩。
- `LinkImports` 统计：`bundled=29`、`unresolved=0`、`out_of_bounds=0`；逐 GOT 槽核对
  `image[reloc_target] == ResolveImport(nid) + addend`。

`test_divax_guest_runtime.cpp` 新增 `TestBundledPrxLinking`（132 项断言）；连同原有测试，
新测试文件共 170 项断言。默认构建 17 套、ASan+UBSan 17 套均全绿。

> 注：这是**接线层面**的闭环——GOT 槽指向真实 PRX 导出地址而非 0。PRX 内部指令的实际
> 执行仍由 AOT 产物负责，本运行时的受控最小 CPU 不负责解释 PRX 海量代码。

## 复现

```bash
make -C port/runtime                       # 生成 build/libdivaxhle.a
bash tools/audit_unbound.sh                # 29 个未绑定 NID（TSV）
python3 tools/audit_libmap.py \
  /workspace/ext/base/CUSA02908/eboot.bin  # libcode/modcode → 库名
python3 tools/audit_libmap.py \
  /workspace/ext/base/CUSA02908/eboot.bin \
  --prx sce_module/libc.prx sce_module/libSceFios2.prx   # PRX 导出 NID
```
