# assets · 关键截图

这些截图由引擎在 Xvfb（1920×1080）上真实运行产生，不是离线渲染。

| 文件 | 内容 | 判读 |
|---|---|---|
| `sega_logo_gray.png` | 开场 "Presented by SEGA"（灰底） | `mean≈0.92, std≈0.22` |
| `now_loading.png` | "NOW LOADING" UI（青绿方块字） | 资源加载阶段 |
| `logo_all_white.png` | CRYPTON 之后的纯白画面 | `mean≈0.978, std≈0.135`，是 `logo_all` 的白底，**不是渲染错误** |

复现方法见 [../03-运行与复现.md](../03-运行与复现.md) 的 §3。

> 截图会随分辨率/窗口大小变化；判读时以「内容 + 亮度区间」为准，不要死记像素值。
