# Shader 程序索引：程序语义 → hash → GCN → SPIR-V

## 1. 问题

此前 shader 产物是**全局唯一集合**：23,383 个加密条目去重为 11,458 个唯一明文 Shdr，
再翻译为 11,454 个 SPIR-V，全部以 SHA-256 前缀命名。但缺少一层映射：

> 游戏里某个材质/程序（如 `obj_pbr` 的某个变体）究竟用哪个 shader？

没有这层映射，渲染时无法按程序语义取用 SPIR-V，只能拿到一堆无语义的 hash 产物。

## 2. 数据来源：名字即语义

`tools/shader_farc_extract.py` 生成的 `data/shader/shader_manifest.tsv` 里，条目名形如：

```
chara.00.fp          family=chara          variant=00           stage=fp
obj_toon_pbr.0000000000000.fp  family=obj_toon_pbr  variant=0000000000000  stage=fp
```

即 **`family.variant.stage`** 三段（`fp`=fragment, `vp`=vertex），共 3 段、58 个 family、
23,383 个条目。名字本身编码了程序语义，这就是索引键。

一个关键细节：manifest 的 `detail` 列写的是 **12 位 sha 前缀**（`sha=ea7e30c75009`），
而产物文件名用 **16 位完整 hash**（`ea7e30c750099986`）。索引工具从
`gcn_manifest.tsv` 建立 `12 位前缀 → 16 位完整 hash` 映射（12 位空间无冲突），
再关联 GCN / SPIR-V 产物。

## 3. 产物

`tools/shader_program_index.py` 生成两个可查询索引（已入库）：

| 文件 | 粒度 | 列 |
|---|---|---|
| `data/shader/program_index.tsv` | 每个 manifest 条目一行（23,383） | name, family, variant, stage, sha12, sha, gcn, spv, spv_status |
| `data/shader/program_families.tsv` | 每个程序族一行（58） | family, entries, variants, fp, vp, unique_sha, spv_ok, spv_missing |

复现与校验：

```bash
python3 tools/shader_program_index.py --verify   # 生成并交叉校验
python3 tools/shader_program_index.py --query obj_pbr          # 按族查
python3 tools/shader_program_index.py --query 6a371d12ccb1 --by sha  # 按 hash 查复用
python3 tools/shader_program_index.py --query vp               # 按阶段查
```

## 4. 校验结果（--verify 全部 OK）

| 校验 | 结果 |
|---|---|
| name 与 sha 全部可解析 | bad=0 |
| 索引条目数 = manifest 条目数 | 23,383 / 23,383 |
| 唯一 sha 数 = 唯一 Shdr 数 | 11,458 / 11,458 |
| 索引引用的 spv 覆盖全部产物 | 11,454 / 11,454 |
| spv 缺失 | 恰为已知 4 个局限 shader（均为 `gaussian_filter` 混合 EXP） |
| 跨 family 的 shader 复用 | 检出 99 个 sha 被多个 family 共享 |
| 索引 (sha,stage) 集合 = gcn_manifest | 11,458 / 11,458 |

## 5. 价值与边界

**已解决**：从"一堆无语义 hash"升级为"按 family/variant/stage 可查到具体 GCN 与 SPIR-V"，
并显式记录一对多复用关系（如 `6a371d12ccb1` 一个 fragment shader 被 16 个
`obj_toon_pbr` 变体共享）。渲染层可据此按程序键取用对应 SPIR-V。

**边界**：这是**程序名侧**的索引；完整的"材质参数 → 程序变体"选择逻辑在模型/材质
资源（游戏 data 目录下另有 7,399 个 `.farc`）里，需要解析材质格式（参考工程
MikuMikuLibrary / PD_Tool 的模型材质代码）才能从材质实例定位到 family/variant。
本索引提供的是该映射的**目标端**（family/variant/stage → shader），材质解析是下一步。

4 个 `gaussian_filter` shader 的 SPIR-V 缺失原因见 [`SHADER解密与提取.md`](SHADER解密与提取.md)
（混合 compressed/uncompressed EXP，离线 RuntimeInfo 局限），索引中 `spv_status=missing` 如实标注。
