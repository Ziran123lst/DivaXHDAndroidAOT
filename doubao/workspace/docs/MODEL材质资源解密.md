# DIVA X 模型/材质资源解密与索引

## 1. 结论

模型/材质资源（`.osd`=MOSD 模型、`.a3da`=A3DA 属性/动画）与 shader **使用同一套加密链**：

```
FARC 条目
  → AES-128-ECB 解密（key = ASCII "project_diva.bin"）
  → GZip 解压
  → 明文：MOSD（模型，含 object/材质/shader 引用）或 A3DA（属性/动画）
```

实测 **8,208 个模型条目 100% 解密成功（0 失败）**，产物 magic 全部为 `MOSD`/`A3DA`。
这与此前 shader 解密用的密钥/算法完全一致——**同一把钥匙打开了整个资源容器**。

## 2. 数据

| 项 | 数量 |
|---|---:|
| data 目录 farc 总数 | 7,399 |
| 可解析 farc（含 FARC 条目） | 7,245 |
| 模型条目（.osd + .a3da） | 8,208 |
| ├ MOSD（模型） | 2,120 |
| └ A3DA（属性/动画） | 6,088 |
| 解密成功 | 8,208 / 8,208（100%） |
| 失败 / 坏 magic | 0 / 0 |
| distinct 模型侧 shader 名 | 3,600 |
| distinct 材质名（MZ_*） | 1,153 |

## 3. 工具与产物

`tools/model_material_extract.py` 遍历全部 farc，解密 `.osd`/`.a3da`，提取 object 名、
材质名（`MZ_*`）、模型侧 shader 名（`SX*`），生成：

| 文件 | 粒度 | 列 |
|---|---|---|
| `data/model/model_index.tsv` | 每个模型条目一行（8,208） | farc, entry, kind, objects, materials, shaders, plain_len |
| `data/model/shader_usage.tsv` | 每个模型侧 shader 名一行（3,600） | shader_name, model_count, models |

复现与查询：

```bash
python3 tools/model_material_extract.py --verify        # 生成并统计校验
python3 tools/model_material_extract.py --list SX010Z_phong1   # 查某 shader 用在哪些模型
```

## 4. 校验结果（--verify ALL PASS）

| 校验 | 结果 |
|---|---|
| 全部模型条目解密成功 | fail=0 |
| 产物 magic 均为 MOSD/A3DA | bad=0 |
| 解密成功数 = 模型条目数 | 8,208 / 8,208 |
| MOSD+A3DA 覆盖全部解密条目 | 8,208 |
| 提取到大量 distinct shader 名 | 3,600 |
| 提取到材质名 | 1,153 |

## 5. 与 shader 程序索引的关系（重要边界）

模型侧 shader 名与 `shader_ps4.farc` 的 program family 是**两套命名体系**：

| 来源 | 命名样例 | 含义 |
|---|---|---|
| 模型 `.osd`（本文） | `SX010Z_phong1`、`SX002IZ_body_CH_CHARA` | 材质 shader 标识（美术侧命名） |
| `shader_ps4.farc`（[`SHADER程序索引.md`](SHADER程序索引.md)） | `obj_pbr`、`obj_toon_pbr`、`chara_toon` | GCN 编译产物的程序族（引擎侧命名） |

二者对应关系需要额外对照表（材质 shader 名 → 编译程序族），**本工具不臆造该映射**。
本文提供的是材质端**数据获取与反向索引**（某 shader 名被哪些模型使用），
与程序索引（程序族 → hash → SPIR-V）分别覆盖两端；中间的"名称对照表"是下一步。

## 6. 价值

- 证明模型/材质资源**本机可完整解密**，与 shader 共用同一把钥匙，资源获取不再是障碍。
- 建立"模型 → object / 材质 / shader 名"索引与反向"shader 名 → 使用它的模型"索引，
  为材质渲染（知道每个模型用哪些 shader）提供数据基础。
- 例：`SX002IZ_body_CH_CHARA` 被 144 个模型共用，`SX010Z_phong1` 被 35 个模型共用——
  典型的多对多复用，正是索引要解决的问题。
