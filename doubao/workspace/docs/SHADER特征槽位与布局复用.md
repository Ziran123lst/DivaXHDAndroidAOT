# SHADER 特征槽位与 pipeline layout 复用

本文回答两个对移植直接生效的问题：

1. `family.variant.stage` 里的 `variant` 到底是什么？
2. 11,454 个 SPIR-V 是否真的需要 11,454 套 Vulkan pipeline layout？

结论是：**variant 是混合基数特征向量**，且**每族一个描述符超集布局即可覆盖该族全部排列**，布局数量从 11,565 降到 116。

---

## 1. 结论摘要

| 发现 | 数据 | 对移植的意义 |
|---|---|---|
| `variant` 是混合基数特征向量，非序号 | 58 族，最长 13 槽 | 程序名可还原成"特性开关组合"，是可计算的选择键 |
| 排列空间 70,571，实发 22,773 个变体 | 覆盖率 32.3%，40 族 100% | 未实发的组合不需要支持，排列数有确定上界 |
| 225 个槽位中 170 个改变代码、47 个混合、**8 个完全不改变代码** | 见 `slot_effects.tsv` | 8 个槽位可退化为 uniform，不增加 pipeline |
| 族内资源布局是族级超集的子集 | **116/116 组成立** | 每族 1 个 descriptor set layout，**99.7x 压缩** |
| 片元阶段 IO 签名族内恒定 | **58/58 族恒定**（in=32, out=1） | 片元输出签名可按族硬编码 |
| eboot 程序名表与 manifest 完全一致 | **23,383 / 23,383 双向零差** | shader 集合完整性有权威外部验证 |

---

## 2. variant 是混合基数特征向量

最初假设 variant 是"序号"，但发现单槽邻居会产生相同 sha，且覆盖率超过 100%，排除序号与二进制位掩码两种解释。真实结构是**每位一个特性、每位有独立基数**：

```text
obj_toon_pbr.0000000000000.fp   ← 13 槽全 0
obj_toon_pbr.0000000000010.fp   ← 第 12 槽取 1
obj_toon_pbr.0000000000011.fp   ← 第 12 槽取 1、第 13 槽取 1
obj_toon_pbr.0000000000012.fp   ← 第 12 槽取 1、第 13 槽取 2
```

`chara_alpha_only` 的 16 个变体是完整直积，可直接看出基数结构：

```text
000 001 002 003   010 011 012 013   100 101 102 103   110 111 112 113
```

即 3 槽、基数 `[2,2,4]` = 16 种组合，全部实发。

各槽基数由观测值反推（`max+1`），主要族的槽位定义：

| family | 槽数 | 基数向量 | 理论排列 | 实发变体 | 覆盖率 |
|---|---:|---|---:|---:|---:|
| `obj_toon_pbr` | 13 | 2,2,2,2,2,5,2,2,3,2,2,2,3 | 46,080 | 11,628 | 25.2% |
| `obj_pbr` | 12 | 2,2,2,2,2,3,3,2,3,2,2,2 | 13,824 | 4,104 | 29.7% |
| `pp_tone_map` | 9 | 2,3,4,2,2,3,2,2,2 | 2,304 | 2,304 | 100% |
| `gaussian_filter` | 5 | 8,3,3,4,4 | 1,152 | 1,152 | 100% |
| `obj_fres_pbr` | 10 | 2,2,2,2,3,2,3,2,2,2 | 2,304 | 684 | 29.7% |
| `effect_particle` | 5 | 6,4,2,4,2 | 384 | 384 | 100% |

全部 58 族的完整表见 `data/shader/permutation_space.tsv`。

**注意**：覆盖率低的族（如 `obj_toon_pbr` 25.2%）说明发行版只编译了实际用到的特性组合，未实发的组合在运行时**不应被请求**——这给了一个可校验的运行时不变量。

---

## 3. 名字冗余度

同一个 shader 会被多个特性组合复用，说明部分槽位不参与代码生成：

| family | 程序名数 | 不同 sha 数 | 冗余 |
|---|---:|---:|---:|
| `obj_toon_pbr` | 11,664 | 1,728 | 6.75x |
| `effect_particle_depth_only` | 30 | 7 | 4.29x |
| `effect_particle` | 432 | 148 | 2.92x |
| `simple` | 5 | 2 | 2.50x |

---

## 4. 槽位效应：哪些特性真的改变代码

方法：对每个 `(family, stage, slot)`，取最多 64 个基线变体，把该槽位 +1 得到邻居变体，比较两者 sha。sha 相同即编译产物字节相同。

判定结果（`data/shader/slot_effects.tsv`，225 条）：

| 判定 | 条数 | 含义 |
|---|---:|---|
| `code-changing` | 170 | 翻转必产生新 shader，运行时必须选对排列 |
| `mixed` | 47 | 是否产生新 shader 取决于其他槽位取值（特性间依赖） |
| `code-invariant` | 8 | **翻转不改变编译产物** |

8 个代码不变槽位：

| family | stage | slot | 基数 | 测试对数 |
|---|---|---:|---:|---:|
| `obj_toon_pbr` | fp | 3 | 2 | 32 |
| `obj_toon_pbr` | fp | 9 | 2 | 32 |
| `obj_toon_pbr` | fp | 12 | 3 | 64 |
| `effect_particle` | vp | 1 | 4 | 36 |
| `simple_query` | fp | 3 | 3 | 16 |
| `temporal_blend` | vp | 0 | 8 | 7 |
| `simple` | vp | 0 | 2 | 2 |
| `simple` | vp | 1 | 2 | 2 |

这些槽位只影响 uniform/常量，运行时可用同一 pipeline + 不同 uniform 表达，无需新增 pipeline。

`mixed` 槽位集中在 `obj_toon_pbr`、`obj_c`、`effect_particle`、`gaussian_filter`、`fixed_func`、`reflection_fuzz`、`shadow_edge_fuzz` 等族，说明这些族内部存在特性依赖（某特性只在另一特性开启时才生成代码），排布 pipeline key 时必须按原始槽位向量匹配，不能用"逐槽独立"的简化模型。

---

## 5. pipeline layout 复用

方法：反汇编 SPIR-V，从 `OpVariable` 取 storage class、从 `OpDecorate` 取 `Binding`，得到资源布局签名；对同组样本取并集作为超集，逐个校验包含关系。

结果（`data/shader/pipeline_layout.tsv`，116 个 `(family, stage)` 组）：

| 项 | 结果 |
|---|---|
| 组数 | 116 |
| 覆盖 shader | 11,565 |
| **超集性质成立** | **116 / 116** |
| 片元阶段 IO 签名恒定 | 58 / 58 |
| 顶点阶段 IO 签名恒定 | 35 / 58 |
| 布局压缩比 | **99.7x**（11,565 → 116） |

binding 需求最高的族：

| family.stage | 最大 binding |
|---|---:|
| `obj_pbr.fp` | 34 |
| `obj_refr_pbr.fp` | 28 |
| `obj_fres_pbr.fp` | 24 |
| `obj_toon_pbr.fp` | 20 |
| `obj_n.fp` | 18 |

**落地含义**：可以按族预建 116 套 `VkDescriptorSetLayout`（取该族超集 binding 数），所有排列共用；片元输出签名按族固定为 1 个输出、32 个输入。顶点阶段的输入布局在 23 个族内有变化，需按 `(family, stage, io_signature)` 细分。

---

## 6. eboot 交叉校验

`eboot.bin` 内以 NUL 分隔连续存放了完整的 shader 程序名表。与 `shader_manifest.tsv` 比对：

| 项 | 数量 |
|---|---:|
| eboot 程序名 | 23,383 |
| manifest 程序名 | 23,383 |
| 交集 | 23,383 |
| eboot 独有 | 0 |
| manifest 独有 | 0 |

这独立证明：**farc 里提取的 shader 集合就是引擎期望的完整集合**，无缺失、无冗余。

---

## 7. 复现

```bash
# 排列空间 + 槽位效应 + eboot 交叉校验
python3 tools/shader_permutation.py --verify

# pipeline layout 超集验证
python3 tools/shader_layout_probe.py --verify
```

两个脚本均为只读分析，输出 `ALL PASS` 即校验通过。

---

## 8. 边界

- **槽位语义未命名**：本文只给出"翻转是否改变代码"的可观测结论，不臆造"slot 3 = 法线贴图开关"这类命名。真正的语义需要把材质参数表（模型侧 `SX*` 材质的 uniform 布局）与槽位对应，属下一步。
- **`mixed` 槽位未做依赖分析**：只标记为混合，未求出"槽位 A 依赖槽位 B 取何值"。若要做完整的 pipeline key 归一化，需要逐对求解。
- **抽样而非全量**：槽位效应每槽最多 64 个基线，布局每族最多 20 个样本。结论是统计性的，个别罕见组合可能有例外。
- **顶点阶段 IO 非恒定**：23 个族的顶点输入签名随排列变化，接入时需按实际 IO 签名建 pipeline，不能只按族建一套。
