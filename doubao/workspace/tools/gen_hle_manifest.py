#!/usr/bin/env python3
"""
gen_hle_manifest.py — 生成完整的 HLE 实现清单

合并三个来源：
  1. 目标游戏导入清单（nid + 库名）
  2. 参考工程契约（divaft-aot / CUSA08053）
  3. shadPS4 NID 字典（4303 条）

为每个导入标注：真实函数名、实现来源、是否在参考工程中已实现。
输出 markdown 报告，作为 P4 HLE 实现的 TODO 清单。

用法：
    python3 gen_hle_manifest.py imports.tsv ref_contract.tsv nid_dict.tsv --out manifest.md
"""
import sys
from collections import defaultdict


def load_tsv(path, mincols=2):
    rows = []
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        p = line.rstrip("\n").split("\t")
        while len(p) < mincols:
            p.append("")
        rows.append(p)
    return rows


def main():
    if len(sys.argv) < 5:
        raise SystemExit(__doc__)
    imports = load_tsv(sys.argv[1], 2)
    ref = load_tsv(sys.argv[2], 3)
    nid = load_tsv(sys.argv[3], 2)

    ref_map = {p[0]: (p[1], p[2]) for p in ref}
    nid_map = {p[0]: p[1] for p in nid}

    # 归类
    entries = []
    for p in imports:
        n, lib = p[0], p[1]
        if n in ref_map:
            func = ref_map[n][1] or nid_map.get(n, "")
            src = "参考工程"
        elif n in nid_map:
            func = nid_map[n]
            src = "shadPS4"
        else:
            func = ""
            src = "未知"
        entries.append((n, lib, func, src))

    # 统计
    by_src = defaultdict(int)
    by_lib = defaultdict(lambda: defaultdict(int))
    for n, lib, func, src in entries:
        by_src[src] += 1
        by_lib[lib][src] += 1

    L = []
    p = L.append
    p("# DIVA X HLE 实现清单\n")
    p(f"导入总数 **{len(entries)}** ｜ 来源合并覆盖率 "
      f"**{(by_src['参考工程']+by_src['shadPS4'])/len(entries)*100:.1f}%\n")

    p("| 来源 | 数量 | 说明 |")
    p("|---|---:|---|")
    p(f"| 参考工程已实现 | {by_src['参考工程']} | NID 在 FTDX 契约中，HLE 代码可直接复用 |")
    p(f"| shadPS4 有函数名 | {by_src['shadPS4']} | 仅知函数名，需新写 HLE（或用 shadPS4 实现移植） |")
    p(f"| 未知 | {by_src['未知']} | 需查更多 NID 字典或逆向 |")
    p("")

    p("## 按库统计\n")
    p("| 库 | 总数 | 参考工程 | shadPS4 | 未知 |")
    p("|---|---:|---:|---:|---:|")
    for lib, d in sorted(by_lib.items(), key=lambda kv: -sum(kv[1].values())):
        tot = sum(d.values())
        p(f"| {lib} | {tot} | {d['参考工程']} | {d['shadPS4']} | {d['未知']} |")
    p("")

    p("## 待实现函数（shadPS4 已知函数名，参考工程无）\n")
    p("这些函数 shadPS4 已有名字与语义，优先移植其实现。\n")
    grouped = defaultdict(list)
    for n, lib, func, src in entries:
        if src == "shadPS4":
            grouped[lib].append((func, n))
    for lib, items in sorted(grouped.items(), key=lambda kv: -len(kv[1])):
        p(f"### {lib} ({len(items)})")
        for func, n in sorted(items):
            p(f"- `{func}` — NID `{n}`")
        p("")

    p("## 完全未知（需查字典 / 逆向）\n")
    grouped2 = defaultdict(list)
    for n, lib, func, src in entries:
        if src == "未知":
            grouped2[lib].append(n)
    for lib, ns in sorted(grouped2.items(), key=lambda kv: -len(kv[1])):
        p(f"### {lib} ({len(ns)})")
        for n in ns:
            p(f"- `{n}`")
        p("")

    text = "\n".join(L)
    print(text[:2000])
    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else None
    if out:
        open(out, "w", encoding="utf-8").write(text)
        print(f"\n写出 -> {out}", file=sys.stderr)


if __name__ == "__main__":
    main()
