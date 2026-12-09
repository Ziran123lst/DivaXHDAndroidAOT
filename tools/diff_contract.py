#!/usr/bin/env python3
"""
diff_contract.py — 把目标游戏的导入清单与参考工程的 HLE 契约做差集

参考工程（divaft-aot / CUSA08053）已经实现了 643 个 HLE 函数，覆盖
libc / libSceGnmDriver / libkernel / libSceFios2 / libSceNgs2 等库。
换一款游戏时，凡是 NID 相同的函数可以直接复用，其余需要新实现或先打 stub。

输入（target）：TSV，每行 `nid<TAB>lib<TAB>name`，name 可为空。
    可由 tools/scan_eboot_imports.py 从解密后的 eboot 生成。
输入（reference）：divaft-aot 的 runtime/data/contract.tsv（同格式）。

用法：
    python3 diff_contract.py target_imports.tsv ref_contract.tsv [--out report.md]

输出：
    - 总体复用率
    - 按库统计：复用 / 需新实现
    - 需要新实现的 NID 清单（按库分组，可直接当 TODO 列表）
"""
import sys, os
from collections import defaultdict


def load(path):
    rows = []
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            p = line.split("\t")
            while len(p) < 3:
                p.append("")
            nid, lib, name = p[0].strip(), p[1].strip(), p[2].strip()
            if nid:
                rows.append((nid, lib, name))
    return rows


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    target = load(sys.argv[1])
    ref = load(sys.argv[2])
    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else None

    ref_nid = {nid for nid, _, _ in ref}
    ref_name = {}
    for nid, lib, name in ref:
        if name:
            ref_name[nid] = (lib, name)

    reuse, missing = [], []
    for nid, lib, name in target:
        (reuse if nid in ref_nid else missing).append((nid, lib, name))

    # 按库汇总
    stat = defaultdict(lambda: [0, 0])
    for nid, lib, _ in target:
        stat[lib or "(未知)"][0 if nid in ref_nid else 1] += 1

    lines = []
    p = lines.append
    p("# HLE 契约差集报告\n")
    p(f"- 目标导入总数: **{len(target)}**")
    p(f"- 可直接复用  : **{len(reuse)}** ({len(reuse)/max(len(target),1)*100:.1f}%)")
    p(f"- 需新实现    : **{len(missing)}** ({len(missing)/max(len(target),1)*100:.1f}%)")
    p("")
    p("| 库 | 导入数 | 可复用 | 需新实现 | 复用率 |")
    p("|---|---:|---:|---:|---:|")
    for lib, (r, m) in sorted(stat.items(), key=lambda kv: -(kv[1][0] + kv[1][1])):
        tot = r + m
        p(f"| {lib} | {tot} | {r} | {m} | {r/tot*100:.0f}% |")

    if missing:
        p("\n## 需新实现的函数（按库分组）\n")
        grouped = defaultdict(list)
        for nid, lib, name in missing:
            grouped[lib or "(未知)"].append((nid, name))
        for lib, items in sorted(grouped.items(), key=lambda kv: -len(kv[1])):
            p(f"### {lib}  ({len(items)})")
            for nid, name in items:
                p(f"- `{nid}` {name or '(NID 未解析，需查字典)'}")
            p("")

    text = "\n".join(lines)
    print(text)
    if out:
        with open(out, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"\n已写出: {out}")


if __name__ == "__main__":
    main()
