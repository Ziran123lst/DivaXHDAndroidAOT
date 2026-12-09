# DIVA X HLE 实现清单

导入总数 **646** ｜ 已识别名称 **565（87.5%）** ｜ 已绑定 HLE **606 项**（非 bundled 缺口 0）

> 本清单的"已绑定"表示 NID 有实现入口，不等于功能等价。完整语义等级与剩余工作见
> [`移植报告.md`](移植报告.md)。

## 已绑定并完成本机测试的 HLE（606 项）

| 模块 | 绑定 | 语义等级 | 测试 |
|---|---:|---|---:|
| `hle_posix_divax.cpp` | 23 | 真 | 18 项 |
| `hle_rtc_sysmodule_divax.cpp` | 10 | 真 | 20 项 |
| `hle_pad_userservice_divax.cpp` | 10 | 真 | 41 项 |
| `hle_videoout_system_divax.cpp` | 26 | 半（无 GPU 后端） | 89 项 |
| `hle_fios_divax.cpp` | 22 | 真（POSIX 后端） | 67 项 |
| `hle_kernel_divax.cpp` | 49 | 真 | 74 项 |
| `hle_libc_divax.cpp` | 112 | 真 | 77 项 |
| `hle_gnm_divax.cpp` | 100 | 半（63 真 + 记录型） | 65 项 |
| `hle_storage_divax.cpp` | 42 | 真/降级 | 108 项（platform 合计） |
| `hle_np_divax.cpp` | 50 | 降级（离线分支） | 同上 |
| `hle_audio_divax.cpp` | 26 | 半（输出静音） | 同上 |
| `hle_codec_divax.cpp` | 27 | 半（头解析真） | 同上 |
| `hle_ui_divax.cpp` | 20 | 降级（对话框取消） | 同上 |
| `hle_vr_divax.cpp` | 47 | 降级（设备未连接） | 同上 |
| `hle_unknown_divax.cpp` | 42 | 记录型占位 | 同上 |
| `hle_eboot_gap_divax.cpp` | 34 | 记录型占位 | 契约遗漏的 eboot 导入（含 sceGnmSetCsShader 等 3 个绘制函数） |
| `divax_host_trap.cpp` | — | AOT 调用边界 | 49 项 |

- `divax_host_trap.cpp` 不是 HLE 函数，而是**调用边界**：把 AOT guest 的寄存器/栈/XMM 编组成
  HLE 调用并弹返回地址。没有它，上面 606 个绑定在 AOT 运行时里都调不到。
- `hle_unknown_divax.cpp` 的 42 项不是"实现"，是返回 0 并统计调用次数的记录型占位，
  用来在运行期抓真实调用点再逆向。
- 契约里 40 条 `bundled` 由随附 `libc.prx` / `libSceFios2.prx` 提供，不需要写 HLE。

下面按**名称来源**统计，不代表已实现或可直接复用。

| 来源 | 数量 | 说明 |
|---|---:|---|
| 参考工程契约记录 | 359 | ⚠️ 其中仅 123 个真有 reg() 实现，其余只是 NID→名字记录 |
| shadPS4 有函数名 | 206 | 仅统计名称来源，部分已有本机绑定 |
| 未知 | 81 | 需查更多 NID 字典或逆向 |

> **重要：bundled PRX 可覆盖大批「未知」NID。** 游戏自带 `sce_module/libc.prx`（903–973 KB）
> 和 `libSceFios2.prx`（428–433 KB），均为可加载 SELF。参考工程对 libc/Fios2 采用的正是
> **bundled 策略**（contract.tsv 中 234 条 source=），运行时直接加载随附 PRX、无需写 HLE。
> 因此下表中 `libc` 26 个、`libSceFios2` 13 个、「未知」项**大概率走 bundled 即可解决**
> （libSceFios2 的 22 个参考工程项现已全部由 `hle_fios_divax.cpp` 实现，13 个 bundled 项不需要写），
> 真正需要新写 HLE 的「未知」主要在无随附 PRX 的库（kernel 11、Hmd 5、PlayGo 4 等）。

## 按库统计

| 库 | 总数 | 参考工程 | shadPS4 | 未知 |
|---|---:|---:|---:|---:|
| libc | 139 | 112 | 1 | 26 |
| libSceGnmDriver | 106 | 94 | 12 | 0 |
| libkernel | 60 | 28 | 21 | 11 |
| libSceFios2 | 35 | 22 | 0 | 13 |
| libScePosix | 26 | 3 | 20 | 3 |
| libSceNpTus | 23 | 0 | 22 | 1 |
| libSceHmd | 21 | 0 | 16 | 5 |
| libSceVideoOut | 16 | 7 | 9 | 0 |
| libSceAudio3d | 13 | 0 | 12 | 1 |
| libSceNpManager | 13 | 5 | 5 | 3 |
| libSceVrTracker | 12 | 0 | 12 | 0 |
| libSceNgs2 | 11 | 7 | 4 | 0 |
| libSceCamera | 10 | 0 | 9 | 1 |
| libScePlayGo | 10 | 0 | 6 | 4 |
| libSceSaveData | 10 | 8 | 1 | 1 |
| libSceVideodec2 | 10 | 0 | 10 | 0 |
| libSceUsbStorage | 9 | 0 | 7 | 2 |
| libSceRtc | 8 | 5 | 2 | 1 |
| libSceNpTrophy | 7 | 7 | 0 | 0 |
| libSceHmdSetupDialog | 6 | 0 | 6 | 0 |
| libScePad | 6 | 6 | 0 | 0 |
| libSceAppContent | 5 | 5 | 0 | 0 |
| libSceContentExport | 5 | 5 | 0 | 0 |
| libSceContentSearch | 5 | 5 | 0 | 0 |
| libSceImeDialog | 5 | 5 | 0 | 0 |
| libSceJpegDec | 5 | 5 | 0 | 0 |
| libSceMove | 5 | 0 | 4 | 1 |
| libSceMsgDialog | 5 | 5 | 0 | 0 |
| libScePngDec | 5 | 0 | 4 | 1 |
| libSceSaveDataDialog | 5 | 5 | 0 | 0 |
| libSceIme | 4 | 1 | 2 | 1 |
| libSceJpegEnc | 4 | 4 | 0 | 0 |
| libSceMouse | 4 | 1 | 1 | 2 |
| libSceNetCtl | 4 | 0 | 4 | 0 |
| libScePngEnc | 4 | 0 | 4 | 0 |
| libSceScreenShot | 4 | 4 | 0 | 0 |
| libSceSigninDialog | 4 | 0 | 4 | 0 |
| libSceSystemService | 4 | 3 | 1 | 0 |
| libSceUserService | 4 | 3 | 1 | 0 |
| libSceAudioIn | 3 | 0 | 3 | 0 |
| libSceNet | 3 | 0 | 1 | 2 |
| libSceSysmodule | 3 | 3 | 0 | 0 |
| libSceHttp | 2 | 0 | 1 | 1 |
| libSceSsl | 2 | 0 | 1 | 1 |
| libSceCommonDialog | 1 | 1 | 0 | 0 |

## shadPS4 识别的导入（名称来源清单）

本节按来源列出，包括上面已经绑定的条目，不作为待办表。

### libSceNpTus (22)
- `sceNpTusAbortRequest` — NID `2eq1bMwgZYo`
- `sceNpTusAddAndGetVariable` — NID `cRVmNrJDbG8`
- `sceNpTusAddAndGetVariableVUser` — NID `ukr6FBSrkJw`
- `sceNpTusCreateNpTitleCtx` — NID `BIkMmUfNKWM`
- `sceNpTusCreateRequest` — NID `3bh2aBvvmvM`
- `sceNpTusDeleteMultiSlotData` — NID `0DT5bP6YzBo`
- `sceNpTusDeleteMultiSlotDataVUser` — NID `xutwCvsydkk`
- `sceNpTusDeleteMultiSlotVariable` — NID `mYhbiRtkE1Y`
- `sceNpTusDeleteMultiSlotVariableVUser` — NID `o02Mtf8G6V0`
- `sceNpTusDeleteNpTitleCtx` — NID `H3uq7x0sZOI`
- `sceNpTusDeleteRequest` — NID `CcIH40dYS88`
- `sceNpTusGetData` — NID `XOzszO4ONWU`
- `sceNpTusGetDataVUser` — NID `GQHCksS7aLs`
- `sceNpTusGetMultiSlotDataStatus` — NID `pgcNwFHoOL4`
- `sceNpTusGetMultiSlotDataStatusVUser` — NID `NGCeFUl5ckM`
- `sceNpTusGetMultiSlotVariable` — NID `F+eQlfcka98`
- `sceNpTusGetMultiSlotVariableVUser` — NID `uFxVYJEkcmc`
- `sceNpTusSetData` — NID `4NrufkNCkiE`
- `sceNpTusSetDataVUser` — NID `+RhzSuuXwxo`
- `sceNpTusSetMultiSlotVariable` — NID `c6aYoa47YgI`
- `sceNpTusSetMultiSlotVariableVUser` — NID `1Cz0hTJFyh4`
- `sceNpTusTryAndSetVariable` — NID `ukC55HsotJ4`

### libkernel (21)
- `TlsGetAddr` — NID `vNe1w4diLCs`
- `posix_pthread_equal` — NID `3PtV6p3QNX4`
- `posix_pthread_exit` — NID `3kg7rT0NQIs`
- `sceKernelClose` — NID `UK2Tl2DWUns`
- `sceKernelCreateEventFlag` — NID `BpFoboUJoZU`
- `sceKernelCreateSema` — NID `188x57JYp0g`
- `sceKernelDeleteEqueue` — NID `jpFjmgAC5AE`
- `sceKernelDeleteEventFlag` — NID `8mql9OcQnd4`
- `sceKernelDeleteSema` — NID `R1Jvn8bSCW8`
- `sceKernelGetProcessTimeCounter` — NID `fgxnMeTNUtY`
- `sceKernelGetdents` — NID `j2AIqSqJP0w`
- `sceKernelLoadStartModule` — NID `wzvqT4UqKX8`
- `sceKernelOpen` — NID `1G3lF1Gg1k8`
- `sceKernelRead` — NID `Cg4srZ6TKbU`
- `sceKernelSetEventFlag` — NID `IOnSvHzqu6A`
- `sceKernelSignalSema` — NID `4czppHBiriw`
- `sceKernelStat` — NID `eV9wAD2riIA`
- `sceKernelStopUnloadModule` — NID `QKd0qM58Qes`
- `sceKernelWaitEventFlag` — NID `JTvBflhYazQ`
- `sceKernelWaitSema` — NID `Zxa0VhQVTsk`
- `sceKernelWrite` — NID `4wSze92BhLI`

### libScePosix (20)
- `posix_munmap` — NID `UqDGjXA5yUM`
- `posix_nanosleep` — NID `yS8U2TGCe1A`
- `posix_open` — NID `wuCroIGjt2g`
- `posix_pthread_attr_destroy` — NID `zHchY8ft5pk`
- `posix_pthread_attr_setguardsize` — NID `JKyG3SWyA10`
- `posix_pthread_attr_setschedparam` — NID `euKRgm0Vn2M`
- `posix_pthread_attr_setstacksize` — NID `2Q0z6rnBrTE`
- `posix_pthread_cond_broadcast` — NID `mkx2fVhNMsg`
- `posix_pthread_cond_destroy` — NID `RXXqi4CtF8w`
- `posix_pthread_cond_signal` — NID `2MOy+rUfuhQ`
- `posix_pthread_cond_timedwait` — NID `27bAgiJmOh0`
- `posix_pthread_cond_wait` — NID `Op8TBGY5KHg`
- `posix_pthread_detach` — NID `+U1R4WtXvoc`
- `posix_pthread_equal` — NID `7Xl257M4VNI`
- `posix_pthread_join` — NID `h9CcP3J0oVM`
- `posix_pthread_mutex_destroy` — NID `ltCfaGr2JGE`
- `posix_pthread_mutex_lock` — NID `7H0iTOciTLo`
- `posix_pthread_mutex_unlock` — NID `2Z+PpY6CaJg`
- `posix_pthread_self` — NID `EotR8a3ASf4`
- `posix_pthread_yield` — NID `B5GmVDKwpn0`

### libSceHmd (16)
- `sceHmdClose` — NID `6biw1XHTSqQ`
- `sceHmdGetDeviceInformation` — NID `thDt9upZlp8`
- `sceHmdGetFieldOfView` — NID `NPQwYFqi0bs`
- `sceHmdOpen` — NID `d2g5Ij7EUzo`
- `sceHmdReprojectionFinalize` — NID `ZrV5YIqD09I`
- `sceHmdReprojectionInitialize` — NID `OuygGEWkins`
- `sceHmdReprojectionQueryGarlicBuffAlign` — NID `TkcANcGM0s8`
- `sceHmdReprojectionQueryGarlicBuffSize` — NID `z0KtN1vqF2E`
- `sceHmdReprojectionQueryOnionBuffSize` — NID `kLUAkN6a1e8`
- `sceHmdReprojectionSetDisplayBuffers` — NID `E+dPfjeQLHI`
- `sceHmdReprojectionSetOutputMinColor` — NID `LjdLRysHU6Y`
- `sceHmdReprojectionStart` — NID `dntZTJ7meIU`
- `sceHmdReprojectionStartWideNear` — NID `3JyuejcNhC0`
- `sceHmdReprojectionStartWithOverlay` — NID `kcldQ7zLYQQ`
- `sceHmdReprojectionStop` — NID `vzMEkwBQciM`
- `sceHmdReprojectionUnsetDisplayBuffers` — NID `iGNNpDDjcwo`

### libSceAudio3d (12)
- `sceAudio3dAudioOutClose` — NID `pZlOm1aF3aA`
- `sceAudio3dAudioOutOpen` — NID `ucEsi62soTo`
- `sceAudio3dAudioOutOutput` — NID `7NYEzJ9SJbM`
- `sceAudio3dBedWrite` — NID `9tEwE0GV0qo`
- `sceAudio3dInitialize` — NID `UmCvjSmuZIw`
- `sceAudio3dObjectReserve` — NID `jO2tec4dJ2M`
- `sceAudio3dObjectSetAttributes` — NID `4uyHN9q4ZeU`
- `sceAudio3dPortAdvance` — NID `lw0qrdSjZt8`
- `sceAudio3dPortClose` — NID `OyVqOeVNtSk`
- `sceAudio3dPortOpen` — NID `XeDDK0xJWQA`
- `sceAudio3dPortPush` — NID `VEVhZ9qd4ZY`
- `sceAudio3dTerminate` — NID `WW1TS2iz5yc`

### libSceGnmDriver (12)
- `sceGnmDrawIndexIndirectMulti` — NID `5q95ravnueg`
- `sceGnmDrawIndirectMulti` — NID `f5QQLp9rzGk`
- `sceGnmDrawInitToDefaultContextState` — NID `8lH54sfjfmU`
- `sceGnmValidateDisableDiagnostics` — NID `SXw4dZEkgpA`
- `sceGnmValidateDispatchCommandBuffers` — NID `qGP74T5OWJc`
- `sceGnmValidateDrawCommandBuffers` — NID `hsZPf1lON7E`
- `sceGnmValidateGetDiagnosticInfo` — NID `RX7XCNSaL6I`
- `sceGnmValidateGetDiagnostics` — NID `5SHGNwLXBV4`
- `sceGnmValidateGetVersion` — NID `HzMN7ANqYEc`
- `sceGnmValidateOnSubmitEnabled` — NID `rTIV11nMQuM`
- `sceGnmValidateResetState` — NID `MBMa6EFu4Ko`
- `sceGnmValidationRegisterMemoryCheckCallback` — NID `Q7t4VEYLafI`

### libSceVrTracker (12)
- `sceVrTrackerGetPlayAreaWarningInfo` — NID `zvyKP0Z3UvU`
- `sceVrTrackerGetResult` — NID `76OBvrrQXUc`
- `sceVrTrackerGetTime` — NID `XoeWzXlrnMw`
- `sceVrTrackerGpuSubmit` — NID `TVegDMLaBB8`
- `sceVrTrackerGpuWaitAndCpuProcess` — NID `ARhgpXvwoR0`
- `sceVrTrackerInit` — NID `QkRl7pART9M`
- `sceVrTrackerQueryMemory` — NID `K7yhYrsIBPc`
- `sceVrTrackerRecalibrate` — NID `EUCaQtXXYNI`
- `sceVrTrackerRegisterDevice` — NID `sIh8GwcevaQ`
- `sceVrTrackerSetDurationUntilStatusNotTracking` — NID `qBjnR0HtMYI`
- `sceVrTrackerTerm` — NID `IBv4P3q1pQ0`
- `sceVrTrackerUnregisterDevice` — NID `Q8skQqEwn5c`

### libSceVideodec2 (10)
- `sceVideodec2AllocateComputeQueue` — NID `eD+X2SmxUt4`
- `sceVideodec2CreateDecoder` — NID `CNNRoRYd8XI`
- `sceVideodec2Decode` — NID `852F5+q6+iM`
- `sceVideodec2DeleteDecoder` — NID `jwImxXRGSKA`
- `sceVideodec2Flush` — NID `l1hXwscLuCY`
- `sceVideodec2GetPictureInfo` — NID `NtXRa3dRzU0`
- `sceVideodec2QueryComputeMemoryInfo` — NID `RnDibcGCPKw`
- `sceVideodec2QueryDecoderMemoryInfo` — NID `qqMCwlULR+E`
- `sceVideodec2ReleaseComputeQueue` — NID `UvtA3FAiF4Y`
- `sceVideodec2Reset` — NID `wJXikG6QFN8`

### libSceCamera (9)
- `sceCameraClose` — NID `OMS9LlcrvBo`
- `sceCameraGetFrameData` — NID `mxgMmR+1Kr0`
- `sceCameraIsAttached` — NID `p6n3Npi3YY4`
- `sceCameraIsValidFrameData` — NID `U3BVwQl2R5Q`
- `sceCameraOpen` — NID `BHn83xrF92E`
- `sceCameraSetConfig` — NID `VQ+5kAqsE2Q`
- `sceCameraSetVideoSync` — NID `wpeyFwJ+UEI`
- `sceCameraStart` — NID `9EpRYMy7rHU`
- `sceCameraStop` — NID `2G2C0nmd++M`

### libSceVideoOut (9)
- `sceVideoOutClose` — NID `uquVH4-Du78`
- `sceVideoOutAddVblankEvent` — NID `Xru92wHJRmg`
- `sceVideoOutConfigureOutputMode_` — NID `N1bEoJ4SRw4`
- `sceVideoOutDeleteVblankEvent` — NID `oNOQn3knW6s`
- `sceVideoOutGetResolutionStatus` — NID `6kPnj51T62Y`
- `sceVideoOutIsFlipPending` — NID `zgXifHT9ErY`
- `sceVideoOutModeSetAny_` — NID `pjkDsgxli6c`
- `sceVideoOutSubmitFlip` — NID `U46NwOiJpys`
- `sceVideoOutUnregisterBuffers` — NID `N5KDtkIjjJ4`

### libSceUsbStorage (7)
- `sceUsbStorageGetDeviceList` — NID `mryrNITeYvI`
- `sceUsbStorageInit` — NID `BDDZwF5kuTc`
- `sceUsbStorageIsExist` — NID `tO8DvyElInw`
- `sceUsbStorageRegisterCallback` — NID `vFkdkzJgSpw`
- `sceUsbStorageRequestMap` — NID `IDYJZSeBgDs`
- `sceUsbStorageRequestUnmap` — NID `fl3roYs7F9U`
- `sceUsbStorageTerm` — NID `Wp8zHTocS5E`

### libSceHmdSetupDialog (6)
- `sceHmdSetupDialogClose` — NID `nmHzU4Gh0xs`
- `sceHmdSetupDialogGetResult` — NID `6lVRHMV5LY0`
- `sceHmdSetupDialogInitialize` — NID `NB1Y2kA2jCY`
- `sceHmdSetupDialogOpen` — NID `NNgiV4T+akU`
- `sceHmdSetupDialogTerminate` — NID `+z4OJmFreZc`
- `sceHmdSetupDialogUpdateStatus` — NID `Ud7j3+RDIBg`

### libScePlayGo (6)
- `scePlayGoClose` — NID `Uco1I0dlDi8`
- `scePlayGoGetLocus` — NID `uWIYLFkkwqk`
- `scePlayGoGetToDoList` — NID `Nn7zKwnA5q0`
- `scePlayGoInitialize` — NID `ts6GlZOKRrE`
- `scePlayGoOpen` — NID `M1Gma1ocrGE`
- `scePlayGoSetInstallSpeed` — NID `4AAcTU9R3XM`

### libSceNpManager (5)
- `sceNpCheckNpAvailability` — NID `2rsFmlGWleQ`
- `sceNpCreateRequest` — NID `GpLQDNKICac`
- `sceNpGetOnlineId` — NID `XDncXQIJUSk`
- `sceNpGetParentalControlInfo` — NID `ilwLM4zOmu4`
- `sceNpWaitAsync` — NID `jyi5p9XWUSs`

### libSceMove (4)
- `sceMoveOpen` — NID `HzC60MfjJxU`
- `sceMoveReadStateLatest` — NID `ttU+JOhShl4`
- `sceMoveReadStateRecent` — NID `f2bcpK6kJfg`
- `sceMoveSetVibration` — NID `IFQwtT2CeY0`

### libSceNetCtl (4)
- `sceNetCtlCheckCallback` — NID `iQw3iQPhvUQ`
- `sceNetCtlGetState` — NID `uBPlr0lbuiI`
- `sceNetCtlInit` — NID `gky0+oaNM4k`
- `sceNetCtlTerm` — NID `Z4wwCFiBELQ`

### libSceNgs2 (4)
- `sceNgs2ParseWaveformData` — NID `hyVLT2VlOYk`
- `sceNgs2RackCreateWithAllocator` — NID `U546k6orxQo`
- `sceNgs2RackGetInfo` — NID `M4LYATRhRUE`
- `sceNgs2SystemCreateWithAllocator` — NID `mPYgU4oYpuY`

### libScePngDec (4)
- `scePngDecCreate` — NID `m0uW+8pFyaw`
- `scePngDecDecode` — NID `WC216DD3El4`
- `scePngDecDelete` — NID `QbD+eENEwo8`
- `scePngDecParseHeader` — NID `U6h4e5JRPaQ`

### libScePngEnc (4)
- `scePngEncCreate` — NID `7aGTPfrqT9s`
- `scePngEncDelete` — NID `RUrWdwTWZy8`
- `scePngEncEncode` — NID `xgDjJKpcyHo`
- `scePngEncQueryMemorySize` — NID `9030RnBDoh4`

### libSceSigninDialog (4)
- `sceSigninDialogInitialize` — NID `mlYGfmqE3fQ`
- `sceSigninDialogOpen` — NID `JlpJVoRWv7U`
- `sceSigninDialogTerminate` — NID `LXlmS6PvJdU`
- `sceSigninDialogUpdateStatus` — NID `Bw31liTFT3A`

### libSceAudioIn (3)
- `sceAudioInClose` — NID `Jh6WbHhnI68`
- `sceAudioInInput` — NID `LozEOU8+anM`
- `sceAudioInOpen` — NID `5NE8Sjc7VC8`

### libSceIme (2)
- `sceImeKeyboardGetInfo` — NID `VkqLPArfFdc`
- `sceImeKeyboardOpen` — NID `eaFXjfJv3xs`

### libSceRtc (2)
- `sceRtcConvertLocalTimeToUtc` — NID `8Yr143yEnRo`
- `sceRtcGetTime_t` — NID `BtqmpTRXHgk`

### libSceHttp (1)
- `sceHttpInit` — NID `A9cVMUtEp4Y`

### libSceMouse (1)
- `sceMouseOpen` — NID `RaqxZIf6DvE`

### libSceNet (1)
- `sceNetPoolCreate` — NID `dgJBaeJnGpo`

### libSceSaveData (1)
- `sceSaveDataDelete` — NID `S1GkePI17zQ`

### libSceSsl (1)
- `sceSslInit` — NID `hdpVEUDFW3s`

### libSceSystemService (1)
- `sceSystemServiceReceiveEvent` — NID `656LMQSrg6U`

### libSceUserService (1)
- `sceUserServiceGetEvent` — NID `yH17Q6NWtVg`

### libc (1)
- `internal_exp2` — NID `dnaeGXbjP6E`

## 完全未知（需查字典 / 逆向）

### libc (26)
- `EH-x713A99c`
- `DuW5ZqZv-70`
- `ob5xAW4ln-0`
- `tcVi5SivF7Q`
- `c41UEHVtiEA`
- `VUzjXknPPBs`
- `9yDWMxEFdJU`
- `CkY0AVa-frg`
- `-QgqOT5u2Vk`
- `zvl6nrvd0sE`
- `b-xTWRgI1qw`
- `6ei1eQn2WIc`
- `mnufPlYbnN0`
- `pDFe-IgbTPg`
- `u0XOsuOmOzc`
- `nlaojL9hDtA`
- `m5wN+SwZOR4`
- `q0F6yS-rCms`
- `kHg45qPC6f0`
- `kDZvoVssCgQ`
- `-kU6bB4M-+k`
- `oVkZ8W8-Q8A`
- `fiOgmWkP+Xc`
- `Lyx2DzUL7Lc`
- `iU0z6SdUNbI`
- `uVRcM2yFdP4`

### libSceFios2 (13)

这 13 个 NID 由随附 `libSceFios2.prx` 提供（bundled），不需要写 HLE；列在此处仅作完整性记录。
- `6jTNxzXckKU`
- `YlKCkfJL+Y8`
- `X+7rIfY97Ps`
- `bfgo2Otmqz0`
- `q8CfetImdIY`
- `FdjoqFQOlt0`
- `w13Ojm7ON9o`
- `n5TUlwdhGSA`
- `vtHd00f0O50`
- `bDupEgbQ6Fk`
- `OY8v8WDzn3s`
- `2wvqS7Odb6M`
- `U6Qhv-QWXTc`

### libkernel (11)
- `kBwCPsYX-m4`
- `-Wreprtu0Qs`
- `El+cQ20DynU`
- `eXbUSpEaTsA`
- `DzES9hQF4f4`
- `4+h9EzwKF4I`
- `smWEktiyyG0`
- `F8bUHwAG284`
- `g+PZd2hiacg`
- `kDh-NfxgMtE`
- `oib76F-12fk`

### libSceHmd (5)
- `BWY-qKM5hxE`
- `s-J66ar9g50`
- `IWybWbR-xvA`
- `z-RMILqP6tE`
- `mKa8scOc4-k`

### libScePlayGo (4)
- `v6EZ-YWRdMs`
- `-RJWNMK3fC8`
- `-Q1-u1a7p0g`
- `MPe0EeBGM-E`

### libSceNpManager (3)
- `p-o74CnoNzY`
- `GFhVUpRmbHE`
- `bMG3cVmUmuk`

### libScePosix (3)
- `K-jXhbt2gn4`
- `wtkt-teR1so`
- `OxhIB8LB-PQ`

### libSceMouse (2)
- `cAnT0Rw-IwU`
- `x8qnXqh-tiM`

### libSceNet (2)
- `K7RlrTkI-mw`
- `cTGkc6-TBlI`

### libSceUsbStorage (2)
- `-GvBqz54ssU`
- `+Ib-MHNUf80`

### libSceAudio3d (1)
- `1HXxo-+1qCw`

### libSceCamera (1)
- `WZpxnSAM-ds`

### libSceHttp (1)
- `Ik-KpLTlf7Q`

### libSceIme (1)
- `-4GCfYdNF1s`

### libSceMove (1)
- `j1ITE-EoJmE`

### libSceNpTus (1)
- `-SUR+UoLS6c`

### libScePngDec (1)
- `-6srIGbLTIU`

### libSceRtc (1)
- `M1TvFst-jrM`

### libSceSaveData (1)
- `85zul--eGXs`

### libSceSsl (1)
- `0K1yQ6Lv-Yc`
