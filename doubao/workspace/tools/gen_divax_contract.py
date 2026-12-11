#!/usr/bin/env python3
"""
gen_divax_contract.py — 生成 DIVA X 专用 HLE 契约（对接参考工程 HleWire::LoadContract）

输出格式与 divaft-aot 的 contract.tsv 完全一致：
    nid<TAB>lib<TAB>name<TAB>source

source 取值（供实现决策）：
    hle       —— 参考工程已有实现，直接复用
    shadps4   —— shadPS4 有函数名与实现可参考，需移植
    bundled   —— 游戏自带 PRX（libc/Fios2），运行时直接加载
    unknown   —— 尚无函数名，需查字典/逆向

用法：
    python3 gen_divax_contract.py imports.tsv ref_contract.tsv nid_dict.tsv --out contract_divax.tsv
"""
import sys

BUNDLED_LIBS = {"libc", "libSceFios2"}


def load(path, mincols=2):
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
    imports = load(sys.argv[1], 2)
    ref = {p[0]: p for p in load(sys.argv[2], 3)}
    nid = {p[0]: p for p in load(sys.argv[3], 2)}

    lines = [
        "# DIVA X HLE contract: nid\tlib\tname\tsource",
        "# generated from CUSA02908 eboot import analysis + ref contract + shadPS4 NID dict",
    ]
    counts = {}
    for p in imports:
        n, lib = p[0], p[1]
        if n in ref:
            name = ref[n][2] or (nid.get(n, ["", ""])[1] if n in nid else "")
            src = "hle"
        elif n in nid:
            name = nid[n][1]
            src = "bundled" if lib in BUNDLED_LIBS else "shadps4"
        else:
            name = ""
            src = "bundled" if lib in BUNDLED_LIBS else "unknown"
        counts[src] = counts.get(src, 0) + 1
        lines.append("\t".join([n, lib, name, src]))

    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else None
    text = "\n".join(lines) + "\n"
    if out:
        open(out, "w", encoding="utf-8").write(text)
        print(f"写出 {len(imports)} 条 -> {out}", file=sys.stderr)
    else:
        print(text[:1500])
    print("source 分布: " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())), file=sys.stderr)


if __name__ == "__main__":
    main()
