# 存档系统、SaveDataDialog 与曲后自动存档闪退修复总结（v15.0）

本文档记录 `CUSA08053`（Project DIVA Future Tone DX）在 Android 移植中存档系统的全部根因定位、修复方案与真机验证结果。

---

## 问题现象

1. **重进游戏永远是新存档**：即使磁盘已有 `SAVEDATA00`，重启后无法读取旧存档；空目录首次新建存档也会失败。
2. **打完歌自动存档时游戏闪退**：结算画面执行自动存档后进程立即退出（`exit code 22`）。
3. **进入存档弹窗界面时崩溃**：v15 初版打包 `SaveDialogBridge` 时因桩类错误导致弹窗打开即闪退。

---

## 根因分析与修复方案

### 1. 读档永远失败：`save_get_result` 清空调用方输出指针
- **根因**：`src/runtime_services.c` 中的 `save_get_result(SdlgResult *r)` 先执行了 `memset(r, 0, sizeof(*r))`，直接将游戏传入的 `r->dirName` 和 `r->param` 缓冲区指针清为 `NULL`，随后 `if (r->dirName)` 条件失效，游戏拿到空字符串 `""`。游戏误判为新建存档，调用 `sceSaveDataMount2(dir="", mode=0x6)`，而父目录已存在导致返回 `0x809f0007 (ERR_EXISTS)`。
- **修复**：参照 shadPS4 `SaveDialogResult::CopyTo`，保留调用方传入的 `r->dirName` 与 `r->param` 指针，仅向其指向的缓冲区写入选定槽位名（32 B）及对应的 `param.bin`（1328 B）。

### 2. 空目录新建存档失败：`newItem` 必须返回空 `dirName`
- **根因**：按 PS4 SDK 与 shadPS4 `savedatadialog_ui.cpp` 规范，玩家选择“新建存档（`newItem`）”时，`GetResult` 必须返回空字符串 `dirName = ""`，游戏才会自行分配 `SAVEDATA00` 并以 `mode=0x6 (RDWR | CREATE)` 挂载。此前返回 `"SAVEDATA00"` 导致游戏误判为覆盖已有存档，传入无 `CREATE` 标志的 `mode=0x2`，返回 `0x809f0008 (ERR_NOT_FOUND)`。
- **修复**：`NEW` 选择及无界面模式下的 `newItem` 统一返回 `dirName = ""`；读档模式（`disp == 2`）在无任何槽位时自动返回 `USER_CANCELED`。

### 3. 补齐缺失的 `libSceSaveData` 导出与 `exists` 判定
- **修复**（`src/runtime_savedata.c`）：
  - 实现 DIVA 导入的 `sceSaveDataUmountWithBackup`、`sceSaveDataCheckBackupData`（返回 `ERR_NOT_FOUND` 而非 stub 的 `0`）、`sceSaveDataRestoreBackupData`、`sceSaveDataTransferringMount`。
  - `mount()` 改为检查 `<slot>.sce_sys/param.bin`（兼容非空槽位目录）判定槽位是否存在，避免把空目录或父目录误判为已有存档。

### 4. 打完歌自动存档闪退：`libbbaot.so` 缺失 `+0x118465` 等 3 个跳转表分支
- **根因**：打完歌自动存档写入 `sys.dat` / `pl.dat` 并调用 `sceSaveDataUmountWithBackup -> 0x0` 后，游戏进入曲后存档确认 UI 状态机函数 `+0x1182e0` 的跳转表分支 `case 7 (+0x118465)`。`libbbaot.so`（57,134 units）遗漏了该函数的 3 个跳转表目标：`case 2 (+0x118357)`、`case 3 (+0x118542)`、`case 7 (+0x118465)`，触发 `STOP: AOT: native code is missing an entry at +0x118465` 并以 `exit code 22` 退出。
- **修复**（`cpu/guest_cpu_aot.cpp`）：在 `Slow()` 分发路径中新增 `DivaSaveSwitchFallback()`（通过 `+0x118465` 处 8 字节签名精确校验，仅对 CUSA08053 生效），完整还原这 3 个分支的所有寄存器、调用、浮点参数与尾调用语义。

### 5. `SaveDialogBridge` 弹窗 UI 与 DEX 兼容修复
- **修复**（`divaft-port/aot/launcher/SaveDialogBridge.java`）：
  - 仅在 `disp == 1`（保存）时渲染“新建存档”按钮，避免在 `disp == 2`（读取）或 `disp == 3`（删除）时误触。
  - 将 `new ScrollView.LayoutParams(...)` 改为 `new FrameLayout.LayoutParams(...)`，并在最小 Android 桩类中正确建立 `ScrollView extends FrameLayout` 继承关系，彻底消除 `NoClassDefFoundError: android/widget/ScrollView$LayoutParams`。

---

## 真机验证结果（Android `/storage/emulated/0` FUSE）

- **新建存档**：`Mount2(dir='SAVEDATA00', mode=0x6)` 成功写出 `sys.dat`（937,192 B）、`pl.dat`（195,768 B）、`param.bin`（1,328 B）、`icon0.png`（43,167 B）。
- **重启读档**：成功挂载 `SAVEDATA00 (mode=0x1)` 并读取全部存档数据，保留上次跳过教程与游戏进度。
- **曲后自动存档**：完成结算写入 `sys.dat` / `pl.dat` + `UmountWithBackup -> 0x0`，顺利通过 `+0x118465` 无闪退，返回选歌界面并正常进入下一首歌，`sys.dat` SHA-256 实时更新。
- **DEX 类/方法校验**：对比 `v14` 与 `v15` `classes.dex`，无任何不存在的 Android Framework 类或方法引用。
