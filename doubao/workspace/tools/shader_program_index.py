#!/usr/bin/env python3
"""建立 shader「程序语义 → shader hash → GCN → SPIR-V」索引。

shader_manifest.tsv 的 name 形如 family.variant.stage（fp=fragment, vp=vertex），
本身编码了程序族/变体/阶段语义；但产物是以 sha 命名的全局唯一集合，缺少反向
映射。本工具把两者关联起来，生成可查询索引：

  data/shader/program_index.tsv      每个 manifest 条目一行
  data/shader/program_families.tsv   每个程序族一行汇总

并支持 --query 按 family/variant/stage/sha 查询，--verify 交叉校验覆盖一致性。

用法:
  python3 tools/shader_program_index.py                 # 生成两个索引
  python3 tools/shader_program_index.py --verify        # 生成并校验
  python3 tools/shader_program_index.py --query obj_pbr # 按 family 查询
  python3 tools/shader_program_index.py --query fp --stage fp
  python3 tools/shader_program_index.py --query 6a371d12ccb1 --by sha
"""
import argparse
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SHADER_DIR = os.path.join(ROOT, "data", "shader")

MANIFEST = os.path.join(SHADER_DIR, "shader_manifest.tsv")
GCN_MANIFEST = os.path.join(SHADER_DIR, "gcn_manifest.tsv")
INDEX_OUT = os.path.join(SHADER_DIR, "program_index.tsv")
FAMILIES_OUT = os.path.join(SHADER_DIR, "program_families.tsv")

# manifest detail 列里的 sha=xxxxxxxxxxxx（12 位十六进制）
SHA_RE = re.compile(r"sha=([0-9a-f]+)")
# name: family.variant.stage
STAGE_MAP = {"fp": "fragment", "vp": "vertex"}


def read_tsv(path):
    with open(path, encoding="utf-8") as f:
        header = f.readline().rstrip("\n").split("\t")
        rows = []
        for line in f:
            if not line.strip():
                continue
            parts = line.rstrip("\n").split("\t")
            parts += [""] * (len(header) - len(parts))
            rows.append(dict(zip(header, parts)))
    return header, rows


def parse_name(name):
    parts = name.split(".")
    if len(parts) != 3:
        return None
    family, variant, stage = parts
    if stage not in STAGE_MAP:
        return None
    return family, variant, stage


def load_hash_prefix_map():
    """manifest 的 sha 是 12 位前缀；产物用 16 位完整 hash。
    从 gcn_manifest 建立 12 位前缀 -> 16 位完整 hash 的映射。"""
    _, rows = read_tsv(GCN_MANIFEST)
    prefix_to_full = {}
    ambiguous = set()
    for r in rows:
        full = r["sha"]
        prefix = full[:12]
        if prefix in prefix_to_full and prefix_to_full[prefix] != full:
            ambiguous.add(prefix)
        prefix_to_full[prefix] = full
    return prefix_to_full, ambiguous


def load_entries():
    _, rows = read_tsv(MANIFEST)
    prefix_map, ambiguous = load_hash_prefix_map()
    entries = []
    bad = 0
    for r in rows:
        parsed = parse_name(r["name"])
        m = SHA_RE.search(r.get("detail", ""))
        if not parsed or not m:
            bad += 1
            continue
        family, variant, stage = parsed
        sha12 = m.group(1)
        full = prefix_map.get(sha12)
        if full is None or sha12 in ambiguous:
            bad += 1
            continue
        gcn_stage = STAGE_MAP[stage]
        entries.append({
            "name": r["name"],
            "family": family,
            "variant": variant,
            "stage": stage,
            "sha": full,           # 16 位完整 hash，关联产物
            "sha12": sha12,        # manifest 里的 12 位前缀
            "gcn": f"{full}_{gcn_stage}.gcn.bin",
            "spv": f"{full}_{gcn_stage}.gcn.spv",
        })
    return entries, bad


def spv_exists(entry):
    return os.path.isfile(os.path.join(SHADER_DIR, "spv", entry["spv"]))


def gcn_exists(entry):
    return os.path.isfile(os.path.join(SHADER_DIR, "gcn", entry["gcn"]))


def build_index(entries):
    with open(INDEX_OUT, "w", encoding="utf-8") as f:
        f.write("name\tfamily\tvariant\tstage\tsha12\tsha\tgcn\tspv\tspv_status\n")
        for e in entries:
            f.write("\t".join([
                e["name"], e["family"], e["variant"], e["stage"], e["sha12"], e["sha"],
                e["gcn"], e["spv"], "ok" if spv_exists(e) else "missing",
            ]) + "\n")

    fam = collections.OrderedDict()
    for e in entries:
        d = fam.setdefault(e["family"], {
            "entries": 0, "variants": set(), "fp": 0, "vp": 0,
            "sha": set(), "spv_ok": 0, "spv_missing": 0,
        })
        d["entries"] += 1
        d["variants"].add(e["variant"])
        d["fp" if e["stage"] == "fp" else "vp"] += 1
        d["sha"].add(e["sha"])
        if spv_exists(e):
            d["spv_ok"] += 1
        else:
            d["spv_missing"] += 1
    with open(FAMILIES_OUT, "w", encoding="utf-8") as f:
        f.write("family\tentries\tvariants\tfp\tvp\tunique_sha\tspv_ok\tspv_missing\n")
        for name, d in fam.items():
            f.write("\t".join(map(str, [
                name, d["entries"], len(d["variants"]), d["fp"], d["vp"],
                len(d["sha"]), d["spv_ok"], d["spv_missing"],
            ])) + "\n")
    return fam


def verify(entries, bad, fam):
    ok = True

    def check(cond, msg):
        nonlocal ok
        print(("  OK  " if cond else " FAIL ") + msg)
        if not cond:
            ok = False

    print("[verify] shader 程序索引交叉校验")
    check(bad == 0, f"name 与 sha 全部可解析（bad={bad}）")
    check(len(entries) == 23383, f"索引条目数 = manifest 条目数（{len(entries)}/23383）")
    uniq = {e["sha"] for e in entries}
    check(len(uniq) == 11458, f"唯一 sha 数 = 唯一 Shdr 数（{len(uniq)}/11458）")

    spv_files = {os.path.basename(p) for p in
                 (os.path.join(SHADER_DIR, "spv", n)
                  for n in os.listdir(os.path.join(SHADER_DIR, "spv")))
                 if p.endswith(".spv")} if os.path.isdir(os.path.join(SHADER_DIR, "spv")) else set()
    indexed_spv = {e["spv"] for e in entries if spv_exists(e)}
    check(len(indexed_spv) == len(spv_files),
          f"索引引用的 spv 覆盖全部产物（{len(indexed_spv)}/{len(spv_files)}）")

    missing = [e for e in entries if not spv_exists(e)]
    check(len(missing) == 4, f"spv 缺失恰为已知 4 个局限 shader（{len(missing)}）")
    for e in missing:
        print(f"        missing: {e['name']} sha={e['sha']}")

    # 跨 family 复用：同一 sha 出现在多个 family
    sha_families = collections.defaultdict(set)
    for e in entries:
        sha_families[e["sha"]].add(e["family"])
    reused = {s: fs for s, fs in sha_families.items() if len(fs) > 1}
    check(len(reused) > 0, f"检出跨 family 的 shader 复用（{len(reused)} 个 sha）")

    _, gcn_rows = read_tsv(GCN_MANIFEST)
    gcn_keys = {(r["sha"], r["stage"]) for r in gcn_rows}
    entry_keys = {(e["sha"], STAGE_MAP[e["stage"]]) for e in entries}
    check(entry_keys == gcn_keys,
          f"索引 (sha,stage) 集合与 gcn_manifest 一致（{len(entry_keys)}/{len(gcn_keys)}）")

    print(f"[verify] {'ALL PASS' if ok else 'FAILED'}")
    return ok


def query(entries, key, by):
    if by == "auto":
        if key in STAGE_MAP or key in ("fragment", "vertex"):
            by = "stage"
        elif len(key) in (12, 16) and re.fullmatch(r"[0-9a-f]+", key):
            by = "sha"
        elif key.isdigit():
            by = "variant"
        else:
            by = "family"
    if by == "sha":
        # 支持 12 位前缀或 16 位完整 hash
        hit = [e for e in entries
               if e["sha"] == key or e["sha12"] == key or e["sha"].startswith(key)]
    else:
        field = {"family": "family", "variant": "variant", "stage": "stage"}[by]
        hit = [e for e in entries if e[field] == key]
    print(f"[query] {by}={key}: {len(hit)} entries")
    print("name\tfamily\tvariant\tstage\tsha\tspv_status")
    for e in hit:
        print("\t".join([e["name"], e["family"], e["variant"], e["stage"], e["sha"],
                         "ok" if spv_exists(e) else "missing"]))
    return 0 if hit else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--verify", action="store_true", help="生成并交叉校验")
    ap.add_argument("--query", metavar="KEY", help="查询索引（配合 --by）")
    ap.add_argument("--by", choices=["auto", "family", "variant", "stage", "sha"],
                    default="auto", help="查询字段（默认 auto 推断）")
    args = ap.parse_args()

    entries, bad = load_entries()
    if args.query is not None:
        return query(entries, args.query, args.by)

    fam = build_index(entries)
    print(f"[index] wrote {INDEX_OUT} ({len(entries)} entries)")
    print(f"[index] wrote {FAMILIES_OUT} ({len(fam)} families)")
    if args.verify:
        return 0 if verify(entries, bad, fam) else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
