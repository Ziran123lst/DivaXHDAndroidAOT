#!/usr/bin/env python3
"""
shader_farc_extract.py — DIVA X shader_ps4.farc 解密提取器

解密链（由 MikuMikuLibrary.FarcArchive / PD_Tool.KKdFARC 交叉验证）：
    FARC 条目字节
      -> AES-128-ECB 解密, key = ASCII "project_diva.bin"   (DT/XHD)
         （Future Tone 变体：AES-128-CBC + 文件内 16B IV，本工具按 DT 处理）
      -> GZip 解压（zlib wbits=31，容忍 END 后尾随字节）
      -> 明文：36B 外层头 + Shdr 容器(magic="Shdr", version=0x20007)
               + GCN 指令代码 + 数据段

用途：把 23,384 个加密 shader 还原为可被 shadPS4 shader_recompiler 直接读取的明文 Shdr，
      并按内容去重（实测 23,383 -> 11,458 唯一），产出 manifest 供后续 GCN->SPIR-V 批量翻译。

用法：
    python3 tools/shader_farc_extract.py <farc> --out <dir> [--manifest <tsv>] [--limit N] [--verify-only]
    python3 tools/shader_farc_extract.py <farc> --verify-only     # 只校验不落盘
"""
import struct, sys, json, hashlib, zlib, argparse, os
from Crypto.Cipher import AES

KEY = b"project_diva.bin"          # 16 bytes, DIVA DT/XHD FARC AES key (ASCII)
SHDR_MAGIC = b"Shdr"
SHDR_VERSION = 0x20007
OUTER_HDR = 36                      # 明文外层头长度，Shdr 紧随其后


def parse_farc(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"FARC":
        raise SystemExit(f"不是 FARC 容器: magic={data[:4]!r}")
    ver, cnt_hint, _z, data_off, _y = struct.unpack(">IIIII", data[4:0x18])
    entries, p, n = [], 0x1C, len(data)
    while p < n:
        e = data.find(b"\x00", p, p + 256)
        if e < 0:
            break
        name = data[p:e].decode("utf-8", "replace")
        if not name or any(ord(c) < 32 for c in name):
            break
        q = e + 1
        if q + 12 > n:
            break
        off, size, extra = struct.unpack(">III", data[q:q + 12])
        if off + size > n:
            break
        entries.append(dict(name=name, offset=off, size=size, unpacked=extra))
        p = q + 12
    return data, entries


def decrypt_entry(blob, e, cipher):
    raw = blob[e["offset"]:e["offset"] + e["size"]]
    n = len(raw) // 16 * 16                     # ECB 块对齐
    dec = cipher.decrypt(raw[:n])
    try:
        d = zlib.decompressobj(31)              # gzip，容忍尾随字节
        out = d.decompress(dec) + d.flush()
    except zlib.error as ex:
        raise ValueError(f"gzip 解压失败: {ex}")
    return out


def parse_shdr(out):
    pos = out.find(SHDR_MAGIC)
    if pos < 0:
        return None
    if pos + 12 > len(out):
        return None
    version, info = struct.unpack_from("<II", out, pos + 4)
    text_size = struct.unpack_from("<I", out, pos + 0x10)[0] & 0x00FFFFFF
    return dict(offset=pos, version=version, info=info, text_size=text_size,
                outer_header=out[:OUTER_HDR])


def sha(b):
    return hashlib.sha256(b).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("farc", help="shader_ps4.farc 路径")
    ap.add_argument("--out", help="解密产物输出目录（每个唯一 shader 一个 .shdr.bin）")
    ap.add_argument("--manifest", help="条目 manifest TSV 路径")
    ap.add_argument("--limit", type=int, default=0, help="只处理前 N 条（0=全部）")
    ap.add_argument("--verify-only", action="store_true", help="只校验不写盘")
    a = ap.parse_args()

    blob, entries = parse_farc(a.farc)
    shaders = [e for e in entries if e["name"].endswith((".fp", ".vp"))]
    if a.limit:
        shaders = shaders[:a.limit]
    cipher = AES.new(KEY, AES.MODE_ECB)

    stats = dict(total=len(shaders), decrypted=0, failed=0, shdr_ok=0,
                 version_ok=0, dedup_unique=0, outer_hdr_variants=set())
    unique = {}                       # sha -> bytes
    manifest = []
    version_hist = {}
    info_hist = {}

    for e in shaders:
        try:
            out = decrypt_entry(blob, e, cipher)
            stats["decrypted"] += 1
        except Exception as ex:
            stats["failed"] += 1
            manifest.append((e["name"], e["size"], e["unpacked"], "FAIL", str(ex)))
            continue
        sh = parse_shdr(out)
        h = sha(out)
        if sh:
            stats["shdr_ok"] += 1
            version_hist[hex(sh["version"])] = version_hist.get(hex(sh["version"]), 0) + 1
            info_hist[hex(sh["info"])] = info_hist.get(hex(sh["info"]), 0) + 1
            if sh["version"] == SHDR_VERSION:
                stats["version_ok"] += 1
            stats["outer_hdr_variants"].add(out[:4].hex())
        if h not in unique:
            unique[h] = out
        manifest.append((e["name"], e["size"], e["unpacked"], "OK",
                         f"len={len(out)} shdr={sh['offset'] if sh else -1} "
                         f"v={hex(sh['version']) if sh else '-'} sha={h[:12]}"))

    stats["dedup_unique"] = len(unique)
    stats["outer_hdr_variants"] = sorted(stats["outer_hdr_variants"])
    dedup_ratio = stats["total"] / max(stats["dedup_unique"], 1)

    print(f"文件       : {a.farc}")
    print(f"shader 条目: {stats['total']}")
    print(f"解密成功   : {stats['decrypted']}  失败: {stats['failed']}")
    print(f"Shdr magic : {stats['shdr_ok']}  version=0x20007: {stats['version_ok']}")
    print(f"外层头变体 : {stats['outer_hdr_variants']}")
    print(f"版本分布   : {version_hist}")
    print(f"类型分布   : {dict(sorted(info_hist.items(), key=lambda x: -x[1])[:8])}")
    print(f"内容去重   : {stats['total']} -> {stats['dedup_unique']} 唯一  (比 {dedup_ratio:.2f}:1)")

    if a.verify_only:
        print("\n[verify-only] 未写盘")
        return

    if a.out:
        os.makedirs(a.out, exist_ok=True)
        for h, out in unique.items():
            with open(os.path.join(a.out, h[:16] + ".shdr.bin"), "wb") as f:
                f.write(out)
        print(f"已写出 {len(unique)} 个唯一 Shdr 到: {a.out}")
    if a.manifest:
        os.makedirs(os.path.dirname(os.path.abspath(a.manifest)), exist_ok=True)
        with open(a.manifest, "w", encoding="utf-8") as f:
            f.write("name\tcompressed_size\tunpacked_size\tstatus\tdetail\n")
            for row in manifest:
                f.write("\t".join(str(x) for x in row) + "\n")
        print(f"已写出 manifest: {a.manifest}")


if __name__ == "__main__":
    main()
