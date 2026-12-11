#!/usr/bin/env python3
"""
match_by_name.py — 按「函数名」匹配参考工程已有的 HLE 实现

PS4 NID 全局稳定（同名函数 NID 相同），但 divaft-aot 参考工程为 10 个
posix_pthread_* 自造了 NID。这些函数虽然 NID 不同，实现却可直接复用，
只需在 DIVA X 侧用真实 NID 重新注册。

本工具扫描参考工程 runtime/hle_*.cpp 的 reg("函数名")，与 DIVA X 契约
按函数名求交，输出：
  - 直接复用（NID 相同）
  - 按名复用（NID 不同，需换 NID 注册）
  - 需新实现

用法：
    python3 match_by_name.py data/contract_divax.tsv <divaft-port/runtime> --out docs/按名复用.md
"""
import os, re, sys
from collections import defaultdict


def load_contract(path):
    rows = []
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        p = line.rstrip("\n").split("\t")
        while len(p) < 4:
            p.append("")
        rows.append(p)
    return rows


def scan_registrations(runtime_dir):
    impl = {}  # name -> source file
    for fn in sorted(os.listdir(runtime_dir)):
        if not fn.startswith("hle_") or not fn.endswith(".cpp"):
            continue
        path = os.path.join(runtime_dir, fn)
        s = open(path, encoding="utf-8", errors="replace").read()
        for name in re.findall(r'reg\("([^"]+)"', s):
            impl.setdefault(name, fn)
    return impl


def main():
    if len(sys.argv) < 4:
        raise SystemExit(__doc__)
    contract = load_contract(sys.argv[1])
    runtime = sys.argv[2]
    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else None

    impl = scan_registrations(runtime)
    # 参考工程函数名 -> 其契约 NID
    ref_nid = {}
    ref_path = os.path.join(runtime, "data", "contract.tsv")
    if os.path.exists(ref_path):
        for p in load_contract(ref_path):
            if p[2]:
                ref_nid.setdefault(p[2], p[0])

    direct, byname, missing = [], [], []
    for nid, lib, name, src in contract:
        if not name:
            continue
        if name in impl:
            if ref_nid.get(name) == nid:
                direct.append((nid, lib, name, impl[name]))
            else:
                byname.append((nid, lib, name, impl[name], ref_nid.get(name, "")))
        else:
            missing.append((nid, lib, name, src))

    named = [r for r in contract if r[2]]
    L = []
    p = L.append
    p("# 按函数名复用参考工程 HLE 实现\n")
    p(f"契约中有函数名的导入 **{len(named)}** 条 ｜ 参考工程已实现 **{len(impl)}** 个函数\n")
    p("| 类别 | 数量 | 说明 |")
    p("|---|---:|---|")
    p(f"| 直接复用（NID 相同） | {len(direct)} | 参考工程绑定现成可用 |")
    p(f"| 按名复用（NID 不同） | {len(byname)} | 实现可复用，换 NID 重新注册 |")
    p(f"| 需新实现 | {len(missing)} | 参考工程无此函数 |")
    p("")

    if byname:
        p("## 按名复用（换 NID 即可，优先级最高）\n")
        p("| 函数名 | 库 | DIVA X NID | FTDX NID | 实现位置 |")
        p("|---|---|---|---|---|")
        for nid, lib, name, src, rnid in byname:
            p(f"| `{name}` | {lib} | `{nid}` | `{rnid}` | {src} |")
        p("")

    if missing:
        p("## 需新实现（按库）\n")
        g = defaultdict(list)
        for nid, lib, name, src in missing:
            g[lib].append((name, nid, src))
        for lib, items in sorted(g.items(), key=lambda kv: -len(kv[1])):
            p(f"### {lib} ({len(items)})")
            for name, nid, src in items:
                p(f"- `{name}` — `{nid}` [{src}]")
            p("")

    text = "\n".join(L)
    print(text[:2500])
    if out:
        open(out, "w", encoding="utf-8").write(text)
        print(f"\n写出 -> {out}", file=sys.stderr)


if __name__ == "__main__":
    main()
