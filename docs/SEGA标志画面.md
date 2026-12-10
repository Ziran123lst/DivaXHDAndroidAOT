# SEGA 标志画面：真实游戏资源 → 真实 shader → 真实 Vulkan

本文记录移植链首次显示**游戏真实画面**：从零售 CUSA02908 资源里解出开场的
`Presented by SEGA` 标志，用真实游戏片元 shader 在真实 Vulkan 上渲染出 1280×720
的 splash 画面。这把此前"真实 shader + 合成纹理"的首帧渲染，推进到**真实资源 + 真实 shader**。

产物：`data/frame_render/sega_logo_render.png`

!["Presented by SEGA" 开场画面](../data/frame_render/sega_logo_render.png)

---

## 1. 结论

| 项 | 结果 |
|---|---|
| 画面内容 | `Presented by SEGA`（游戏开场 splash） |
| 资源来源 | **真实零售资源** `spr_adv_cmn.farc`（非合成、非外部素材） |
| 定位方式 | sprite 名 `SPR_ADV_CMN_LOGO_SEGA` → tex[7] → UV 裁切 |
| 片元 shader | **真实游戏 shader** `sprite.1000.fp`（sha `058a04d6f2d2ef2e`） |
| 驱动 | lavapipe（llvmpipe，Vulkan 1.4.318） |
| 分辨率 | 1280 × 720 |
| 像素覆盖 | 921,600 / 921,600（100%） |
| 主色 | 白 `#ffffff` 81.8%、SEGA 蓝 `#0042a0` 10.3%、黑字 `#000000` 2.7% |
| 一键复现 | `bash tools/frame_render/build_and_run_sega.sh` |

---

## 2. 资源定位：SEGA logo 藏在哪里

先厘清一个歧义：文档里此前出现的 "logo" 全是 HLE 函数名（`sceSystemServiceHideSplashScreen`
等），不是资源；文件名含 `logo`/`sega` 的 farc 也多是压缩数据里的偶然字节。

真正的定位靠**遍历全部 farc 内部条目名 + 解密后的贴图/sprite 名**：

1. 全库 7,399 个 farc、69,247 个内部条目，后缀分布里 `.osd/.txd/.spi/.spr` 是 2D 贴图/sprite。
2. 解密全部 `.txi/.osi/.spi` 的名字串，正则扫 `SEGA|LOGO|TITLE`，命中：
   - `spr_adv_cmn.farc` → `SPR_ADV_CMN_LOGO_SEGA`、`...LOGO_CRYPTON`、`...LOGO_DIVA_*`
   - `spr_staff_roll.farc` → `SPR_STAFF_ROLL_SEGALOGO`（制作人员表，非开场）
3. 开场 splash 用 `spr_adv_cmn`（adv = adventure/开场），锁定 `SPR_ADV_CMN_LOGO_SEGA`。

---

## 3. 解密链（复用 shader/model 的同一套）

FARC 条目是 **AES-128-ECB（key = ASCII `project_diva.bin`）→ GZip** 加密的：

```
spr_adv_cmn.farc/spr_adv_cmn.spr  (881 KB 加密)
   └─ AES-ECB 解密 → GZip 解压 → SPRC SpriteSet (18.2 MB 明文)
        └─ 内嵌 TextureSet：49 张贴图
             └─ tex[7] SPRTEX_ADV_CMN_MERGE_NOCOMP_1 (2048×1024 RGBA8)
```

SpriteSet 的结构解析用 `tools/sprite_probe`（C# / MikuMikuLibrary 解析层）。
**关键点**：MikuMikuLibrary 的贴图解码器是 Windows Native DLL（`TextureDecoderCore`），
Linux 上不可用；但 sprite 结构解析（名字、贴图索引、UV 矩形）不触碰 Native，
因此探针在 Linux 可跑，只用它导出字节，UV 裁切与合成交给 Python。

探针输出（本例）：

```
SPR[64] SPR_ADV_CMN_LOGO_SEGA  tex=7
        uv=(0.4092,0.3652)-(0.7334,0.7012)  size=(664x344)
TEX[7]  SPRTEX_ADV_CMN_MERGE_NOCOMP_1  2048x1024 RGBA8
```

---

## 4. UV 裁切与朝向（一个必须踩的坑）

按 UV 从 2048×1024 图集裁出 664×344 区域，但**贴图是垂直翻转存储的**
（DirectX / PS4 纹理坐标惯例，原点在左下）：

```python
u0, v0, u1, v1 = 0.4092, 0.3652, 0.7334, 0.7012
x0, x1 = int(u0*2048), int(u1*2048)
y0, y1 = int((1-v1)*1024), int((1-v0)*1024)  # v 翻转
logo = atlas[y0:y1, x0:x1][::-1]              # 再 flipud → 正立
```

若不翻转，得到的是上下颠倒的 SEGA 标志；若不裁 UV 直接用整张图集，则混入相邻 sprite。
两种错误都在探查时用 `ViewImage` 肉眼核对过，最终定稿为"v 翻转 + flipud"。

---

## 5. 白底合成与真实 shader 渲染

游戏里这个 sprite 是显示在**白色 splash 背景**上的（上半"Presented by"是黑字、
下半 SEGA 是 `#0042a0` 蓝，配白底才对）。因此：

1. `sega_logo_extract.py` 把透明 logo 合成到 1280×720 白底居中 → `sega_logo_splash.ppm`。
2. 把它作为 `--input` 纹理，用**真实游戏片元 shader** `sprite.1000.fp` 渲染：
   - shader 从 shader_ps4.farc → AES/GZip → Shdr → GCN → SPIR-V，全程未修改；
   - descriptor layout 从 SPIR-V 的 `OpDecorate` 自动推导（sampled-image + sampler）；
   - 走 `VulkanCommandDispatcher` → 真实 `vkCmdBindPipeline / vkCmdPushConstants / vkCmdDraw`。
3. 结果 `sega_logo_render.ppm` → PNG。

渲染日志的逐色占比（白 81.8% / SEGA 蓝 10.3% / 黑字 2.7%）与输入图案一致，
说明真实 sprite shader 是"纹理 × 顶点色"的采样直通，画面未被着色器改写。

---

## 6. 真实与脚手架的分界

| 环节 | 来源 | 说明 |
|---|---|---|
| 资源（logo 图案） | **真实** | 零售 spr_adv_cmn.farc 解密 + UV 裁切，未重绘 |
| 片元 shader | **真实** | sprite.1000.fp，GCN→SPIR-V，未修改 |
| 顶点 shader | 脚手架 | 合成全屏矩形（真实 sprite 顶点依赖 GNM user data，离线无数据） |
| 背景合成 | 复原 | 白底（依据 sprite 配色推定，与游戏 splash 一致） |
| 渲染后端 | 真实 Vulkan | lavapipe 软件 ICD；真机为 Adreno/Turnip |
| 绘制命令 | 结构化 | VulkanCommandBuffer → vkCmd*（上一里程碑已接 GNM PM4 发射） |

**未夸大之处**：这是"游戏开场画面"的真实资源与真实 shader，但显示时机与动画序列
（何时淡入、停留多久）仍由 guest 代码控制，本机离线渲染只复现了单帧静态画面。

---

## 7. 文件与复现

| 文件 | 作用 |
|---|---|
| `tools/sprite_probe/Program.cs` | C# SpriteSet 解析/贴图字节导出（Linux 可跑） |
| `tools/sega_logo_extract.py` | 解密 + UV 裁切 + 白底合成 |
| `tools/frame_render/build_and_run_sega.sh` | 一键：解密→导出→真实 shader 渲染→PNG |
| `data/frame_render/sega_logo_alpha.png` | 透明底 logo（sprite 原始裁切） |
| `data/frame_render/sega_logo_splash.png` | 白底合成（渲染输入） |
| `data/frame_render/sega_logo_render.png` | **真实 shader 渲染输出（最终画面）** |

```bash
bash tools/frame_render/build_and_run_sega.sh
# 输出: data/frame_render/sega_logo_render.png + SEGA_LOGO_DONE
```
