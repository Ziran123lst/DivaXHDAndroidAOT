#!/usr/bin/env python3
"""shader 特征槽位解码与效应分析。

背景
----
shader_ps4.farc 里的程序名形如 ``family.variant.stage``，其中 variant 是一串
定长十进制数字。本工具验证并利用这样一个事实：**variant 不是序号，而是一个
混合基数特征向量**——第 i 位数字代表第 i 个特性开关的取值，不同位可以有不同
基数（0..1、0..2、0..4 等）。

由此可以把"23,383 个不透明名字"还原成"58 个程序族 × 若干特征槽位"的结构，
并进一步回答一个对移植非常关键的问题：**翻转某个槽位，编译产物是否真的改变？**

- 代码改变 → 该特性确实参与代码生成，运行时必须选对排列（不同 pipeline）。
- 代码不变 → 该特性只影响 uniform/常量，运行时可合并为同一 pipeline，
  用 uniform 表达，从而显著减少 pipeline 数量。
- 混合     → 该槽位是否生效取决于其他槽位（特性间存在依赖）。

用法
----
    python3 tools/shader_permutation.py --space        # 生成排列空间表
    python3 tools/shader_permutation.py --slot-effects # 生成槽位效应表
    python3 tools/shader_permutation.py --eboot-check  # 与 eboot 程序名表交叉校验
    python3 tools/shader_permutation.py --verify       # 全部并断言

产物
----
    data/shader/permutation_space.tsv
    data/shader/slot_effects.tsv
"""

from __future__ import annotations

import argparse
import collections
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MANIFEST = os.path.join(ROOT, "data/shader/shader_manifest.tsv")
SPACE_OUT = os.path.join(ROOT, "data/shader/permutation_space.tsv")
EFFECT_OUT = os.path.join(ROOT, "data/shader/slot_effects.tsv")
EBOOT = "/workspace/ext/base/CUSA02908/eboot.bin"

SHA_RE = re.compile(r"sha=([0-9a-f]+)")
NAME_RE = re.compile(r"^([a-z][a-z0-9_]*?)\.([0-9]*)\.(fp|vp|cs|gs)$")
# eboot 里程序名以 NUL 结尾连续存放
EBOOT_RE = re.compile(rb"[a-z][a-z0-9_]{2,40}\.[0-9]{0,13}\.(?:fp|vp|cs|gs)\x00")

STAGE_NAME = {"fp": "fragment", "vp": "vertex", "cs": "compute", "gs": "geometry"}

# 单槽效应分析的采样上限：每个 (family, stage, slot) 最多测这么多基线，
# 足以稳定区分"恒不变/恒改变/混合"，又不至于把全量 23,383 条都翻一遍。
MAX_BASES = 64


def parse_name(name: str):
    m = NAME_RE.match(name)
    if not m:
        return None
    return m.group(1), m.group(2), m.group(3)


def load_manifest():
    """返回 entries: list of dict(name, family, variant, stage, sha12)。"""
    entries = []
    bad = 0
    with open(MANIFEST, encoding="utf-8") as f:
        header = f.readline()
        assert header.startswith("name"), "manifest 表头异常"
        for line in f:
            parts = line.rstrip("\n").split("\t")
            if len(parts) < 5:
                bad += 1
                continue
            parsed = parse_name(parts[0])
            m = SHA_RE.search(parts[4])
            if not parsed or not m:
                bad += 1
                continue
            family, variant, stage = parsed
            entries.append({
                "name": parts[0],
                "family": family,
                "variant": variant,
                "stage": stage,
                "sha12": m.group(1),
            })
    return entries, bad


def group_by_family(entries):
    """family -> stage -> set(variant)。"""
    fam = collections.defaultdict(lambda: collections.defaultdict(set))
    for e in entries:
        fam[e["family"]][e["stage"]].add(e["variant"])
    return fam


def slot_radix(variants):
    """由观测到的取值推断每个槽位的基数（max+1）。"""
    if not variants:
        return []
    width = len(next(iter(variants)))
    radix = [0] * width
    for v in variants:
        for i, ch in enumerate(v):
            d = int(ch)
            if d + 1 > radix[i]:
                radix[i] = d + 1
    return radix


def build_space(fam, entries=None):
    """生成每族的排列空间统计。"""
    # family -> stage -> set(sha12)，用于量化"名字多、代码少"的冗余度
    sha_by_fam = collections.defaultdict(set)
    names_by_fam = collections.Counter()
    if entries:
        for e in entries:
            sha_by_fam[e["family"]].add(e["sha12"])
            names_by_fam[e["family"]] += 1
    rows = []
    for family in sorted(fam):
        stages = fam[family]
        # 同一族各 stage 的槽位定义应一致，取并集推断基数
        all_variants = set()
        for s in stages.values():
            all_variants |= s
        radix = slot_radix(all_variants)
        space = 1
        for r in radix:
            space *= max(r, 1)
        rows.append({
            "family": family,
            "slots": len(radix),
            "radix": radix,
            "space": space,
            "shipped": len(all_variants),
            "coverage": len(all_variants) / space if space else 1.0,
            "fp": len(stages.get("fp", ())),
            "vp": len(stages.get("vp", ())),
            "names": names_by_fam.get(family, 0),
            "distinct_sha": len(sha_by_fam.get(family, ())),
        })
    return rows


def write_space(rows):
    with open(SPACE_OUT, "w", encoding="utf-8") as f:
        f.write("family\tslots\tradix\ttheoretical\tshipped\tcoverage\tfp\tvp\tnames\tdistinct_sha\n")
        for r in rows:
            f.write("\t".join([
                r["family"], str(r["slots"]), ",".join(str(x) for x in r["radix"]),
                str(r["space"]), str(r["shipped"]), f"{r['coverage']:.4f}",
                str(r["fp"]), str(r["vp"]), str(r["names"]), str(r["distinct_sha"]),
            ]) + "\n")


def pick_bases(variants, limit=MAX_BASES):
    """按数值排序后均匀采样，保证覆盖不同区段。"""
    # 0 槽族的 variant 是空串，排序时按 -1 处理
    ordered = sorted(variants, key=lambda v: int(v) if v else -1)
    if len(ordered) <= limit:
        return ordered
    step = len(ordered) / float(limit)
    return [ordered[int(i * step)] for i in range(limit)]


def slot_effects(fam, entries):
    """对每个 (family, stage, slot) 统计单槽翻转是否改变编译产物。

    以 sha12 相同作为"编译产物相同"的判据（sha 是明文字节级摘要，
    相同即字节相同；12 位十六进制在本数据集规模下不存在碰撞）。
    """
    sha_of = {e["name"]: e["sha12"] for e in entries}
    rows = []
    for family in sorted(fam):
        for stage in sorted(fam[family]):
            variants = fam[family][stage]
            radix = slot_radix(variants)
            bases = pick_bases(variants)
            for slot, rad in enumerate(radix):
                if rad <= 1:
                    continue
                tested = same = diff = 0
                for base in bases:
                    d = int(base[slot])
                    if d + 1 >= rad:
                        continue
                    nb = list(base)
                    nb[slot] = str(d + 1)
                    nb = "".join(nb)
                    if nb not in variants:
                        continue
                    a = sha_of.get(f"{family}.{base}.{stage}")
                    b = sha_of.get(f"{family}.{nb}.{stage}")
                    if not a or not b:
                        continue
                    tested += 1
                    if a == b:
                        same += 1
                    else:
                        diff += 1
                if tested == 0:
                    verdict = "no-adjacent"
                elif diff == 0:
                    verdict = "code-invariant"
                elif same == 0:
                    verdict = "code-changing"
                else:
                    verdict = "mixed"
                rows.append({
                    "family": family,
                    "stage": stage,
                    "slot": slot,
                    "radix": rad,
                    "tested": tested,
                    "same": same,
                    "diff": diff,
                    "verdict": verdict,
                })
    return rows


def write_effects(rows):
    with open(EFFECT_OUT, "w", encoding="utf-8") as f:
        f.write("family\tstage\tslot\tradix\ttested\tcode_same\tcode_diff\tverdict\n")
        for r in rows:
            f.write("\t".join([
                r["family"], r["stage"], str(r["slot"]), str(r["radix"]),
                str(r["tested"]), str(r["same"]), str(r["diff"]), r["verdict"],
            ]) + "\n")


def eboot_check(entries):
    """与 eboot 内的程序名表双向比对，验证 shader 集合完整性。"""
    if not os.path.exists(EBOOT):
        return None
    data = open(EBOOT, "rb").read()
    found = {m.group()[:-1].decode() for m in EBOOT_RE.finditer(data)}
    man = {e["name"] for e in entries}
    return {
        "eboot": len(found),
        "manifest": len(man),
        "both": len(found & man),
        "eboot_only": sorted(found - man),
        "manifest_only": sorted(man - found),
    }


def report_space(rows):
    total_space = sum(r["space"] for r in rows)
    total_shipped = sum(r["shipped"] for r in rows)
    full = [r for r in rows if r["coverage"] >= 0.999]
    print(f"[space] families={len(rows)} theoretical={total_space} "
          f"shipped={total_shipped} coverage={total_shipped/total_space:.1%}")
    print(f"[space] 完整排列（覆盖率 100%）的族：{len(full)} / {len(rows)}")
    print(f"[space] 槽位数最多：", end="")
    top = sorted(rows, key=lambda r: -r["slots"])[:3]
    print(", ".join(f"{r['family']}({r['slots']}槽/{r['space']}排列)" for r in top))


def report_effects(rows):
    c = collections.Counter(r["verdict"] for r in rows)
    print(f"[slot] 槽位记录 {len(rows)} 条：{dict(c)}")
    inv = [r for r in rows if r["verdict"] == "code-invariant"]
    fam_inv = collections.defaultdict(list)
    for r in inv:
        fam_inv[r["family"]].append(r["slot"])
    print(f"[slot] 代码不变槽位（可退化为 uniform）：{len(inv)} 个，涉及 {len(fam_inv)} 族")
    for fam in sorted(fam_inv)[:6]:
        print(f"       {fam}: slots {fam_inv[fam]}")
    mixed = [r for r in rows if r["verdict"] == "mixed"]
    if mixed:
        print(f"[slot] 混合槽位（依赖其他槽位）：{len(mixed)} 个")
        for r in mixed[:6]:
            print(f"       {r['family']}.{r['stage']} slot{r['slot']} "
                  f"same={r['same']} diff={r['diff']}")


def main():
    ap = argparse.ArgumentParser(description="shader 特征槽位解码与效应分析")
    ap.add_argument("--space", action="store_true", help="生成 permutation_space.tsv")
    ap.add_argument("--slot-effects", action="store_true", help="生成 slot_effects.tsv")
    ap.add_argument("--eboot-check", action="store_true", help="与 eboot 程序名表交叉校验")
    ap.add_argument("--verify", action="store_true", help="全部执行并断言")
    args = ap.parse_args()
    if not any([args.space, args.slot_effects, args.eboot_check, args.verify]):
        ap.print_help()
        return 1

    entries, bad = load_manifest()
    fam = group_by_family(entries)
    print(f"[load] entries={len(entries)} bad={bad} families={len(fam)}")
    assert bad == 0, "manifest 存在无法解析的行"

    if args.space or args.verify:
        rows = build_space(fam, entries)
        write_space(rows)
        report_space(rows)

    if args.slot_effects or args.verify:
        eff = slot_effects(fam, entries)
        write_effects(eff)
        report_effects(eff)

    if args.eboot_check or args.verify:
        r = eboot_check(entries)
        if r is None:
            print(f"[eboot] 未找到 {EBOOT}，跳过")
        else:
            print(f"[eboot] eboot={r['eboot']} manifest={r['manifest']} "
                  f"both={r['both']} eboot_only={len(r['eboot_only'])} "
                  f"manifest_only={len(r['manifest_only'])}")
            if r["eboot_only"][:5]:
                print("        eboot_only 样例:", r["eboot_only"][:5])
            if r["manifest_only"][:5]:
                print("        manifest_only 样例:", r["manifest_only"][:5])
            assert r["eboot"] == r["manifest"] == r["both"], "eboot 与 manifest 程序名表不一致"

    if args.verify:
        print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
