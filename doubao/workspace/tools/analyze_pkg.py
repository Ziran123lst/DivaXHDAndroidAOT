#!/usr/bin/env python3
"""
analyze_pkg.py — PS4 PKG 结构分析（只读，不解密）

移植前先弄清手上的 PKG 是什么、里面有什么、内容是否加密。
能读到的：头部、条目表、PlayGo 分块名、明文 param.sfo 元数据。
读不到的：加密的 PFS 正文（eboot.bin 与游戏资产都在里面）。

用法：
    python3 analyze_pkg.py <file.pkg> [--json out.json]
"""
import struct, sys, json, os

MAGIC = 0x7F434E54  # "\x7fCNT"

ENTRY_NAMES = {
    0x0001: "pfs-image", 0x0010: "pfs-header", 0x0020: "pkg-header",
    0x0080: "pkg-entry-keys", 0x0100: "pkg-image", 0x0200: "playgo-chunk-names",
    0x0400: "playgo-chunk-data", 0x0401: "playgo-chunk-meta",
    0x1000: "param.sfo", 0x1001: "playgo-chunk.dat", 0x1002: "playgo-chunk.ffst",
    0x1003: "pronunciation.xml", 0x1004: "pronunciation.sig",
    0x1005: "pic1.png", 0x1006: "icon0.png", 0x1007: "pic0.png",
    0x1008: "snd0.at9", 0x1009: "changeinfo.xml", 0x100A: "changeinfo.sig",
    0x1200: "nptitle.dat", 0x1220: "localized-nptitle.dat",
    0x1280: "icon0.dds", 0x12A0: "pic1.dds", 0x12C0: "pic0.dds",
    0x1400: "pubtoolinfo.dat",
}

SFO_FMT = {0x0204: "utf8", 0x0404: "uint32", 0x0004: "bytes"}


def parse_sfo(d):
    """解析明文 param.sfo，返回 dict。失败返回 None。"""
    if len(d) < 20 or d[:4] != b"\x00PSF":
        return None
    _, _, keyoff, dataoff, count = struct.unpack("<4sIIII", d[:20])
    out = {}
    try:
        for i in range(count):
            koff, fmt, ln, _mx, doff = struct.unpack("<HHIII", d[0x14 + i * 16:0x14 + (i + 1) * 16])
            a = keyoff + koff
            k = d[a:d.index(b"\x00", a)].decode("utf-8", "replace")
            raw = d[dataoff + doff:dataoff + doff + ln]
            if fmt == 0x0204:
                out[k] = raw.rstrip(b"\x00").decode("utf-8", "replace")
            elif fmt == 0x0404:
                out[k] = struct.unpack("<I", raw)[0] if len(raw) >= 4 else None
            else:
                out[k] = raw.hex()
    except (struct.error, ValueError):
        return None
    return out


def parse(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        h = f.read(0x1000)
        magic, = struct.unpack(">I", h[0:4])
        if magic != MAGIC:
            raise SystemExit(f"魔数不匹配: {magic:#x}（期望 {MAGIC:#x} \\x7fCNT）")
        pkg_type, = struct.unpack(">I", h[0x0C:0x10])
        entry_count, = struct.unpack(">I", h[0x10:0x14])
        table_off, = struct.unpack(">I", h[0x18:0x1C])
        body_count, = struct.unpack(">I", h[0x1C:0x20])

        f.seek(table_off)
        raw = f.read(entry_count * 32)
        entries = []
        for i in range(entry_count):
            e = raw[i * 32:(i + 1) * 32]
            eid, nameoff, f1, f2, off, sz = struct.unpack(">IIIIII", e[:24])
            entries.append(dict(id=eid, id_hex=f"{eid:#08x}",
                                name=ENTRY_NAMES.get(eid, "?"),
                                flags1=f1, flags2=f2, offset=off, size=sz))

        # 偏移基准判定：条目 offset 可能是文件绝对偏移，也可能相对 0x1000
        sfo = next((e for e in entries if e["id"] == 0x1000 and e["size"]), None)
        base = 0
        if sfo:
            for cand in (0, 0x1000):
                f.seek(cand + sfo["offset"])
                if f.read(4) == b"\x00PSF":
                    base = cand
                    break

        meta = None
        if sfo:
            f.seek(base + sfo["offset"])
            meta = parse_sfo(f.read(sfo["size"]))

        chunks = []
        for e in entries:
            if e["id"] == 0x200 and e["size"]:
                f.seek(base + e["offset"])
                blob = f.read(e["size"])
                chunks = [s.decode("utf-8", "replace") for s in blob.split(b"\x00")
                          if s and all(32 <= c < 127 for c in s)]

        # 加密判定：正文区抽样找明文特征
        f.seek(base)
        probe = f.read(min(8 << 20, size - base))
        sigs = {"param.sfo": b"\x00PSF", "pfs-image": b"_PFS",
                "self": b"SCE\x00", "elf": b"\x7fELF"}
        found = {k: probe.find(v) for k, v in sigs.items()}

    return dict(path=path, size=size, pkg_type=pkg_type, offset_base=base,
                entry_count=entry_count, table_offset=table_off,
                body_count=body_count, entries=entries,
                playgo_chunks=chunks, sfo=meta, plaintext_signatures=found)


def report(i):
    print(f"文件      : {i['path']}")
    print(f"大小      : {i['size']:,} 字节 ({i['size'] / 2**30:.2f} GiB)")
    print(f"PKG 类型  : {i['pkg_type']}    偏移基准: {i['offset_base']:#x}")
    print(f"条目数    : {i['entry_count']}    正文条目: {i['body_count']}")
    print()
    if i["sfo"]:
        s = i["sfo"]
        print("param.sfo（明文）:")
        for k in ("TITLE", "TITLE_ID", "CONTENT_ID", "CATEGORY", "APP_VER",
                  "VERSION", "SYSTEM_VER", "ATTRIBUTE", "APP_TYPE"):
            if k in s:
                v = s[k]
                if k == "SYSTEM_VER":
                    v = f"{v:#010x} (0x{v >> 24}.{v >> 16 & 0xff:02x})"
                print(f"   {k:<12} = {v}")
        print()
    print(f"{'条目ID':<10}{'语义':<22}{'标志':<12}{'偏移':>14}{'大小':>12}")
    print("-" * 72)
    for e in i["entries"]:
        print(f"{e['id_hex']:<10}{e['name']:<22}{e['flags1']:#010x}  "
              f"{e['offset']:>14,}{e['size']:>12,}")
    print()
    if i["playgo_chunks"]:
        c = i["playgo_chunks"]
        print(f"PlayGo 分块 ({len(c)} 个):")
        for n in range(0, len(c), 6):
            print("   " + "  ".join(f"{x:<18}" for x in c[n:n + 6]))
        print()
    print("正文明文特征（前 8 MB）:")
    for k, v in i["plaintext_signatures"].items():
        print(f"   {k:<12} {'偏移 ' + hex(v) if v >= 0 else '未找到'}")
    body_plain = any(v >= 0 for k, v in i["plaintext_signatures"].items() if k != "param.sfo")
    print()
    print("结论: " + ("正文已加密（零售包）。eboot.bin 与资产无法直接提取，"
                    "移植前必须先在自有主机上取得解密 dump。"
                    if not body_plain else "检测到明文正文，可能已是解密包，可直接提取。"))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    info = parse(sys.argv[1])
    report(info)
    if "--json" in sys.argv:
        out = sys.argv[sys.argv.index("--json") + 1]
        with open(out, "w", encoding="utf-8") as fh:
            json.dump(info, fh, ensure_ascii=False, indent=2)
        print(f"\n已写出 JSON: {out}")
