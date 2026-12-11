# 参考工程归档（FTDX / CUSA08053）

本目录归档自 [`DivaFTAndroidAOT`](https://github.com/Ziran123lst/DivaFTAndroidAOT)
（DIVA/FTDX CUSA08053 → Android/ARM64 原生 AOT 移植）——一个**已成功的 DIVA 移植工程**，
作为本项目（DIVA X HD / CUSA02908）的参考模板。

这些文档记录的是 **FTDX 的移植过程、bug 排查、性能调优与引擎内部机制**，
对理解 fork 来的验证引擎（`src/`、`gpu/`、`cpu/`）的来源与设计很有价值，但：

- **只读参考**：文中地址、serial、NID、shader 数量等均属 CUSA08053，
  与 CUSA02908 不同，不可直接套用。
- 本项目自身的结论以 [`../`](../) 下的文档为准，尤其是
  [`../XHD_CUSA02908_PORT_REPORT.md`](../XHD_CUSA02908_PORT_REPORT.md)。

引擎代码（`src/`、`gpu/` 等）已从该参考工程 fork 并针对 CUSA02908 适配，
例如 `src/import_names_cusa02908.inc`、`src/runtime_events.c` 与
`gpu/games/divax_hd.cpp` 均为本项目新增。
