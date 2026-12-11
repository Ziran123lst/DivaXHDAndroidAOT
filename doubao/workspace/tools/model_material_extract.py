#!/usr/bin/env python3
"""解密 DIVA X 模型/材质资源并建立索引。

重大发现：模型/材质容器（.osd=MOSD 模型、.a3da=A3DA 属性/动画）与 shader 使用
**同一套加密链**——FARC 条目 → AES-128-ECB（key=ASCII "project_diva.bin"）→ GZip
→ 明文 MOSD/A3DA。本机可 100% 解密（实测 8,208/8,208）。

本工具遍历 data 目录下全部 .farc，解密 .osd/.a3da 条目，提取：
  - 模型 object 名（MOSD OMDL 段 / A3DA object_list）
  - 材质名（MZ_*）
  - shader 名（SX*，模型侧材质 shader 标识）
生成：
  data/model/model_index.tsv    每个模型条目一行：farc, entry, kind, objects, materials, shaders
  data/model/shader_usage.tsv   模型侧 shader 名 -> 使用它的模型条目数（反向索引）

注意命名体系：模型侧 shader 名（如 SX010Z_phong1）与 shader_ps4.farc 的 program family
（obj_pbr / obj_toon_pbr 等）是**两套体系**，二者对应关系需额外对照表，本工具不臆造。

用法:
  python3 tools/model_material_extract.py --root /workspace/ext/base/CUSA02908/rom/data
  python3 tools/model_material_extract.py --root ... --verify     # 统计覆盖
  python3 tools/model_material_extract.py --list SX010Z_phong1    # 查某 shader 用在哪些模型
"""
import argparse
import collections
import glob
import os
import re
import struct
import sys
import zlib

try:
    from Crypto.Cipher import AES
except ImportError:
    raise SystemExit("需要 pycryptodome: pip3 install pycryptodome")

KEY = b"project_diva.bin"
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT_DIR = os.path.join(ROOT, "data", "model")

MODEL_EXTS = (".osd", ".a3da")
RE_SHADER = re.compile(rb"SX[0-9A-Za-z_]{3,50}")
RE_MATERIAL = re.compile(rb"MZ_[0-9A-Za-z_]{1,40}")
RE_OBJECT = re.compile(rb"(?:object_list\.\d+=|object\.\d+\.name=\|?)([0-9A-Za-z_|]{3,60})")


def parse_farc(data):
    if data[:4] != b"FARC" or len(data) < 0x1C:
        return []
    cnt = struct.unpack(">I", data[8:12])[0]
    entries, p, n = [], 0x1C, len(data)
    try:
        for _ in range(cnt):
            e = data.find(b"\x00", p, p + 256)
            if e < 0:
                break
            name = data[p:e].decode("utf-8", "replace")
            if not name or any(ord(c) < 32 for c in name):
                break
            q = e + 1
            if q + 12 > n:
                break
            off, size, unpacked = struct.unpack(">III", data[q:q + 12])
            if off + size > n:
                break
            entries.append((name, off, size, unpacked))
            p = q + 12
    except (ValueError, struct.error):
        pass
    return entries


def decrypt(data, cipher, off, size):
    raw = data[off:off + size]
    dec = cipher.decrypt(raw[:len(raw) // 16 * 16])
    d = zlib.decompressobj(31)
    out = d.decompress(dec)
    try:
        out += d.flush()
    except zlib.error:
        pass
    return out


def extract_names(plain):
    objects = sorted({m.group(1).decode("latin1").strip("|") for m in RE_OBJECT.finditer(plain)})
    materials = sorted({m.group(0).decode("latin1") for m in RE_MATERIAL.finditer(plain)})
    shaders = sorted({m.group(0).decode("latin1") for m in RE_SHADER.finditer(plain)})
    return objects, materials, shaders


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default="/workspace/ext/base/CUSA02908/rom/data",
                    help="含 .farc 的目录")
    ap.add_argument("--out", default=OUT_DIR, help="索引输出目录")
    ap.add_argument("--verify", action="store_true", help="统计并校验覆盖")
    ap.add_argument("--list", metavar="SHADER", help="查询某 shader 名用在哪些模型")
    ap.add_argument("--limit", type=int, default=0, help="只处理前 N 个 farc（0=全部）")
    args = ap.parse_args()

    files = sorted(glob.glob(os.path.join(args.root, "*.farc")))
    if args.limit:
        files = files[:args.limit]
    cipher = AES.new(KEY, AES.MODE_ECB)

    rows = []
    shader_usage = collections.defaultdict(set)   # shader -> set(entry)
    stats = dict(farc=0, farc_ok=0, model=0, ok=0, fail=0,
                 mosd=0, a3da=0, bad_magic=0, shader_names=set(), material_names=set())

    for path in files:
        base = os.path.basename(path)
        try:
            with open(path, "rb") as f:
                data = f.read()
        except OSError:
            continue
        stats["farc"] += 1
        entries = parse_farc(data)
        if not entries:
            continue
        stats["farc_ok"] += 1
        for name, off, size, unpacked in entries:
            if not name.lower().endswith(MODEL_EXTS):
                continue
            stats["model"] += 1
            try:
                plain = decrypt(data, cipher, off, size)
                stats["ok"] += 1
            except Exception:
                stats["fail"] += 1
                continue
            kind = ""
            if plain[:4] == b"MOSD":
                kind = "MOSD"; stats["mosd"] += 1
            elif plain[:4] == b"A3DA":
                kind = "A3DA"; stats["a3da"] += 1
            else:
                stats["bad_magic"] += 1
                kind = "?" + plain[:4].decode("latin1", "replace")
            objects, materials, shaders = extract_names(plain)
            stats["shader_names"].update(shaders)
            stats["material_names"].update(materials)
            for s in shaders:
                shader_usage[s].add(f"{base}:{name}")
            rows.append(dict(farc=base, entry=name, kind=kind,
                             objects=objects, materials=materials, shaders=shaders,
                             plain_len=len(plain)))

    if args.list:
        hits = sorted(shader_usage.get(args.list, set()))
        print(f"[list] shader={args.list}: {len(hits)} models")
        for h in hits:
            print("  " + h)
        return 0 if hits else 1

    os.makedirs(args.out, exist_ok=True)
    idx = os.path.join(args.out, "model_index.tsv")
    with open(idx, "w", encoding="utf-8") as f:
        f.write("farc\tentry\tkind\tobjects\tmaterials\tshaders\tplain_len\n")
        for r in rows:
            f.write("\t".join([
                r["farc"], r["entry"], r["kind"],
                ",".join(r["objects"]), ",".join(r["materials"]),
                ",".join(r["shaders"]), str(r["plain_len"]),
            ]) + "\n")

    usage = os.path.join(args.out, "shader_usage.tsv")
    with open(usage, "w", encoding="utf-8") as f:
        f.write("shader_name\tmodel_count\tmodels\n")
        for s in sorted(shader_usage, key=lambda k: (-len(shader_usage[k]), k)):
            ms = sorted(shader_usage[s])
            f.write(f"{s}\t{len(ms)}\t{','.join(ms)}\n")

    print(f"[index] farc={stats['farc']} farc_ok={stats['farc_ok']} "
          f"model_entries={stats['model']} decrypt_ok={stats['ok']} fail={stats['fail']}")
    print(f"[index] MOSD={stats['mosd']} A3DA={stats['a3da']} bad_magic={stats['bad_magic']}")
    print(f"[index] distinct shader names={len(stats['shader_names'])} "
          f"material names={len(stats['material_names'])}")
    print(f"[index] wrote {idx} ({len(rows)} rows)")
    print(f"[index] wrote {usage} ({len(shader_usage)} shader names)")

    if args.verify:
        ok = True

        def check(cond, msg):
            nonlocal ok
            print(("  OK  " if cond else " FAIL ") + msg)
            if not cond:
                ok = False

        print("[verify] 模型资源解密与索引校验")
        check(stats["fail"] == 0, f"全部模型条目解密成功（fail={stats['fail']}）")
        check(stats["bad_magic"] == 0,
              f"解密产物 magic 均为 MOSD/A3DA（bad={stats['bad_magic']}）")
        check(stats["ok"] == stats["model"],
              f"解密成功数 = 模型条目数（{stats['ok']}/{stats['model']}）")
        check(stats["mosd"] + stats["a3da"] == stats["ok"],
              f"MOSD+A3DA 覆盖全部解密条目（{stats['mosd'] + stats['a3da']}）")
        check(len(stats["shader_names"]) > 1000,
              f"提取到大量 distinct shader 名（{len(stats['shader_names'])}）")
        check(len(stats["material_names"]) > 0,
              f"提取到材质名（{len(stats['material_names'])}）")
        print(f"[verify] {'ALL PASS' if ok else 'FAILED'}")
        return 0 if ok else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
