# DIVA X HD (`CUSA02908`) 预解锁存档说明

本目录提供已实机验证的《初音未来 -Project DIVA- X HD》（`CUSA02908`）成品存档 [`CUSA02908/savedata0/savefile01`](CUSA02908/savedata0/savefile01)。

## 解锁内容（已实机验证）

- **自由模式（Free Play）全 32 首曲目 + 全 4 难度（EASY / NORMAL / HARD / EXTREME）**：含本体 24 首单曲 + 6 首组曲（初始/俏皮/酷炫/艳丽/混沌/终极组曲）+ **2 首 DLC 曲目（`Sharing The World`、`Hand in Hand`，已写入槽位 332 / 341）**，安装 DLC 后直接可见并可游玩。
- **全部地区（全 5 大云区可自由切换与进入）**：同时解锁 `FLAG[21..26]` / `FLAG[29482..29487]` 并将主线进度计数器 `I32[11]`（ID `0x2191cb`）置为 `20100`（跨过地区轮盘 `0x105972` 的 `20000` 阈值），实机已验证 3D 轮盘完整展开 **NEUTRAL / CUTE / COOL / BEAUTY / CHAOS** 全部 5 个地区且均可直接进入选歌；主房间全部 7 项菜单（含礼物、更换样式、确认亲密度、演唱会编辑、照片工作室）同步开放。
- **100% 收集品**：
  - 服装模组收集率：**100%**
  - 饰品取得率：**100%**（含全部头/脸/胸/背饰品）
  - 房间道具取得率：**100%**（全房间样式 + 全礼物且每种预设数量 5 个 + 全舞台）
- **保留任务进度（未解锁地区/事件任务）**：未修改 `quests_unlocked` / `quests_selectable`，仅写入自由模式可见性必需的 32 个曲目基础槽位完成标记（`FLAG[1955 + slot]`）。

## 使用方法

将本目录下的 `savefile01` 覆盖到启动器存档目录（请先自行备份原存档）：

```text
<数据目录>/user/savedata/1/CUSA02908/savedata0/savefile01
```

例如 Android 默认路径：

```text
/storage/emulated/0/Xhdproject/user/savedata/1/CUSA02908/savedata0/savefile01
```

> **提示**：首次载入进入主界面（Home Room）时会连续弹出约 9 个「OK」解锁提示框（非过场动画），首次进入「地區任務」时会弹出一次 6 页八音水晶系统说明；按圆圈键依次确认并在游戏内保存一次后，下次进入将不再弹出。
>
> 如需对自己的存档执行同样解锁，请使用 [`tools/divax_save_unlock.py`](../tools/divax_save_unlock.py)。
