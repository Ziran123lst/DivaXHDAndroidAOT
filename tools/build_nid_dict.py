#!/usr/bin/env python3
"""
build_nid_dict.py — 从 shadPS4 源码提取 NID -> 函数名 字典

shadPS4 用 `lib.Export<&sceXxx>("NID字符串")` 注册每个 HLE 函数。
本脚本扫描 src/core/libraries/ 下所有 .cpp/.h，提取映射，
输出 TSV: nid<TAB>function_name<TAB>source_file

用法：
    python3 build_nid_dict.py <shadps4_root> --out nid_dict.tsv
    python3 build_nid_dict.py <shadps4_root> --resolve imports.tsv --out resolved.tsv
"""
import os, re, sys

EXPORT_RE = re.compile(
    r'Export<\s*&\s*([A-Za-z_][A-Za-z0-9_:]*)\s*>\s*\(\s*"([A-Za-z0-9+/-]{11})"\s*\)'
)


def build(root):
    mapping = {}  # nid -> (func, file)
    for dirpath, _, files in os.walk(root):
        for fn in files:
            if not fn.endswith((".cpp", ".h", ".cc")):
                continue
            path = os.path.join(dirpath, fn)
            try:
                text = open(path, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            for m in EXPORT_RE.finditer(text):
                func, nid = m.group(1), m.group(2)
                # 函数名取最后一段（去掉命名空间）
                short = func.rsplit("::", 1)[-1]
                if nid not in mapping or len(short) < len(mapping[nid][0]):
                    mapping[nid] = (short, os.path.relpath(path, root))
    return mapping


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    root = sys.argv[1]
    mapping = build(root)
    print(f"提取 NID 映射: {len(mapping)} 条", file=sys.stderr)

    out = None
    if "--out" in sys.argv:
        out = sys.argv[sys.argv.index("--out") + 1]

    if "--resolve" in sys.argv:
        imp = sys.argv[sys.argv.index("--resolve") + 1]
        rows = []
        for line in open(imp, encoding="utf-8"):
            if line.startswith("#") or not line.strip():
                continue
            p = line.rstrip("\n").split("\t")
            nid = p[0]
            lib = p[1] if len(p) > 1 else ""
            func, src = mapping.get(nid, ("(未解析)", ""))
            rows.append((nid, lib, func, src))
        resolved = sum(1 for r in rows if r[2] != "(未解析)")
        print(f"解析导入 {len(rows)} 条 -> 命中 {resolved} / 未解析 {len(rows)-resolved}", file=sys.stderr)
        lines = ["# nid\tlib\tfunction\tsource"]
        for nid, lib, func, src in rows:
            lines.append("\t".join([nid, lib, func, src]))
        text = "\n".join(lines) + "\n"
    else:
        lines = ["# nid\tfunction\tsource"]
        for nid, (func, src) in sorted(mapping.items()):
            lines.append("\t".join([nid, func, src]))
        text = "\n".join(lines) + "\n"

    if out:
        open(out, "w", encoding="utf-8").write(text)
        print(f"写出 -> {out}", file=sys.stderr)
    else:
        print(text[:3000])


if __name__ == "__main__":
    main()
