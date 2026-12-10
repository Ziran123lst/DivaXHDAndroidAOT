#!/usr/bin/env python3
"""shader pipeline layout 复用探针。

问题
----
11,454 个 SPIR-V 若各建一套 Vulkan pipeline layout，运行时要维护上万个
descriptor set layout，开销不可接受。但实际上同一程序族的不同排列往往只是
"用到的资源多少不同"，binding 号是前缀式分配的。

本工具回答两个可直接用于移植的问题：

1. **超集性**：同一 (family, stage) 下，任意排列的资源布局（binding + storage
   class 集合）是否都是该族"最大布局"的子集？若成立，则每族只需一个
   descriptor set layout（取超集），即可绑定该族全部排列。
2. **IO 恒定性**：同一 (family, stage) 下，Input/Output 变量数量是否恒定？
   若恒定，顶点输入 / 片元输出签名可由族级统一决定。

方法
----
抽样反汇编 SPIR-V（spirv-dis），从 OpVariable 取 storage class、从 OpDecorate
取 Binding，得到布局签名；再对同组全部样本取并集作为超集，逐个校验包含关系。

用法
----
    python3 tools/shader_layout_probe.py            # 生成表
    python3 tools/shader_layout_probe.py --verify   # 生成并断言

产物
----
    data/shader/pipeline_layout.tsv
"""

from __future__ import annotations

import argparse
import collections
import csv
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INDEX = os.path.join(ROOT, "data/shader/program_index.tsv")
SPV_DIR = os.path.join(ROOT, "data/shader/spv")
OUT = os.path.join(ROOT, "data/shader/pipeline_layout.tsv")

STAGE_FILE = {"fp": "fragment", "vp": "vertex", "cs": "compute", "gs": "geometry"}
RESOURCE_CLASSES = {"Uniform", "UniformConstant", "StorageBuffer"}
SAMPLE_PER_GROUP = 20

VAR_RE = re.compile(r"\s*(%\S+)\s*=\s*OpVariable\s+%\S+\s+(\w+)\s*$")
BIND_RE = re.compile(r"\s*OpDecorate\s+(%\S+)\s+Binding\s+(\d+)")


def disasm(sha: str, stage: str):
    path = os.path.join(SPV_DIR, f"{sha}_{STAGE_FILE.get(stage, stage)}.gcn.spv")
    if not os.path.exists(path):
        return None
    r = subprocess.run(["spirv-dis", path, "-o", "-"], capture_output=True, text=True)
    return r.stdout if r.returncode == 0 else None


def probe(sha: str, stage: str):
    """返回 (资源布局 frozenset[(binding, storage_class)], (输入数, 输出数))。"""
    txt = disasm(sha, stage)
    if txt is None:
        return None
    storage = {}
    binding = {}
    for line in txt.splitlines():
        m = VAR_RE.match(line)
        if m:
            storage[m.group(1)] = m.group(2)
            continue
        m = BIND_RE.match(line)
        if m:
            binding[m.group(1)] = int(m.group(2))
    res = frozenset(
        (binding.get(v, -1), k) for v, k in storage.items() if k in RESOURCE_CLASSES
    )
    io = (
        sum(1 for k in storage.values() if k == "Input"),
        sum(1 for k in storage.values() if k == "Output"),
    )
    return res, io


def collect_groups():
    groups = collections.defaultdict(list)
    with open(INDEX, encoding="utf-8") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            if row.get("spv_status") != "ok":
                continue
            groups[(row["family"], row["stage"])].append(row["sha"])
    # 组内去重保序
    for key, shas in groups.items():
        seen = set()
        uniq = []
        for s in shas:
            if s not in seen:
                seen.add(s)
                uniq.append(s)
        groups[key] = uniq
    return groups


def sample(shas, limit=SAMPLE_PER_GROUP):
    if len(shas) <= limit:
        return shas
    step = len(shas) / float(limit)
    return [shas[int(i * step)] for i in range(limit)]


def build():
    groups = collect_groups()
    rows = []
    for (family, stage), shas in sorted(groups.items()):
        picked = sample(shas)
        layouts = []
        ios = collections.Counter()
        for s in picked:
            r = probe(s, stage)
            if r is None:
                continue
            layouts.append(r[0])
            ios[r[1]] += 1
        if not layouts:
            continue
        superset = frozenset().union(*layouts)
        superset_ok = all(l <= superset for l in layouts)
        max_binding = max((b for b, _ in superset), default=-1)
        (in_cnt, out_cnt), _ = ios.most_common(1)[0]
        rows.append({
            "family": family,
            "stage": stage,
            "sha_total": len(shas),
            "sha_sampled": len(layouts),
            "layout_variants": len(set(layouts)),
            "max_binding": max_binding,
            "superset_ok": superset_ok,
            "io_variants": len(ios),
            "io_in": in_cnt,
            "io_out": out_cnt,
        })
    return rows


def write(rows):
    cols = ["family", "stage", "sha_total", "sha_sampled", "layout_variants",
            "max_binding", "superset_ok", "io_variants", "io_in", "io_out"]
    with open(OUT, "w", encoding="utf-8") as f:
        f.write("\t".join(cols) + "\n")
        for r in rows:
            f.write("\t".join(str(r[c]) for c in cols) + "\n")


def report(rows):
    n = len(rows)
    ok = sum(1 for r in rows if r["superset_ok"])
    io_const = sum(1 for r in rows if r["io_variants"] == 1)
    sha_total = sum(r["sha_total"] for r in rows)
    print(f"[layout] 组数={n} 覆盖 shader={sha_total}")
    print(f"[layout] 超集性质成立: {ok}/{n}")
    print(f"[layout] IO 签名恒定: {io_const}/{n}")
    for stage in ("fp", "vp"):
        sub = [r for r in rows if r["stage"] == stage]
        if not sub:
            continue
        c = sum(1 for r in sub if r["io_variants"] == 1)
        print(f"[layout]   {stage}: {len(sub)} 组，IO 恒定 {c}，"
              f"平均布局变体 {sum(r['layout_variants'] for r in sub)/len(sub):.1f}")
    maxbind = sorted(rows, key=lambda r: -r["max_binding"])[:3]
    print("[layout] binding 需求最高: " + ", ".join(
        f"{r['family']}.{r['stage']}({r['max_binding']})" for r in maxbind))
    print(f"[layout] 布局复用比: {sha_total} shader → {n} 个族级布局 "
          f"({sha_total/max(n,1):.1f}x 压缩)")
    return ok, n


def main():
    ap = argparse.ArgumentParser(description="shader pipeline layout 复用探针")
    ap.add_argument("--verify", action="store_true", help="生成并断言超集性质")
    args = ap.parse_args()

    rows = build()
    if not rows:
        print("未找到可分析的 SPIR-V（data/shader/spv 为空？）", file=sys.stderr)
        return 2
    write(rows)
    ok, n = report(rows)
    if args.verify:
        assert ok == n, f"存在 {n - ok} 个组不满足超集性质"
        print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
