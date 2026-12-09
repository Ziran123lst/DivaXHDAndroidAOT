#!/usr/bin/env python3
"""audit_libmap.py — 还原 eboot 的 libcode/modcode→库名，并提取 bundled PRX 导出 NID。

处理 SELF 段重映射（与 divax_loader.cpp 一致）：SELF 的 blocked 段把 ELF 相对偏移
重映射到 SELF 文件绝对偏移。据此定位 PT_DYNAMIC / PT_SCE_DYNLIBDATA。

用法：
  python3 audit_libmap.py <eboot.bin> [--prx libc.prx libSceFios2.prx ...] [--nids NID...]
"""
import struct, sys, base64, string

ID_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-"
NID_CHARS = set(string.ascii_letters + string.digits + "-_+")


def encode_id(value):
    r = ID_ALPHABET[value & 63]
    value >>= 6
    while value:
        r = ID_ALPHABET[value & 63] + r
        value >>= 6
    return r


def read_u16(d, o): return struct.unpack_from("<H", d, o)[0]
def read_u32(d, o): return struct.unpack_from("<I", d, o)[0]
def read_u64(d, o): return struct.unpack_from("<Q", d, o)[0]


def unwrap(data):
    """返回 (elf_offset, self_segs[{id, file_offset}])，裸 ELF 时 self_segs 为空。"""
    if data[:4] == b"\x7fELF":
        return 0, []
    if data[:4] != b"\x4f\x15\x3d\x1d":
        raise SystemExit("不是 SELF/ELF")
    # 扫描 16 字节对齐找内嵌 ELF（与 C++ UnwrapSelf 一致）
    elf_off = None
    for off in range(0x20, len(data) - 4, 16):
        if data[off:off + 4] == b"\x7fELF":
            elf_off = off
            break
    if elf_off is None:
        raise SystemExit("SELF 中未找到 ELF")
    segs = []
    n = read_u16(data, 24)
    for i in range(n):
        o = 0x20 + i * 32
        if o + 32 > len(data): break
        flags = read_u64(data, o)
        foff = read_u64(data, o + 8)
        if flags & 0x800:
            segs.append({"id": (flags >> 20) & 0xFFF, "file_offset": foff})
    return elf_off, segs


def parse_map(data):
    elf_off, self_segs = unwrap(data)
    e = data[elf_off:elf_off + 64]
    phoff = read_u64(e, 0x20)
    phentsize = read_u16(e, 0x36)
    phnum = read_u16(e, 0x38)
    phdrs = []
    for i in range(phnum):
        o = elf_off + phoff + i * phentsize
        if o + 56 > len(data): break
        typ = read_u32(data, o)
        off = read_u64(data, o + 8)
        vaddr = read_u64(data, o + 16)
        filesz = read_u64(data, o + 32)
        memsz = read_u64(data, o + 40)
        phdrs.append({"type": typ, "off": off, "vaddr": vaddr,
                      "filesz": filesz, "memsz": memsz, "orig_off": off})
    # SELF 段重映射
    for p in phdrs:
        for ss in self_segs:
            pid = ss["id"]
            if pid >= len(phdrs): continue
            po = phdrs[pid]["orig_off"]
            ps = phdrs[pid]["filesz"]
            if p["off"] >= po and p["off"] < po + ps:
                p["off"] = ss["file_offset"] + (p["off"] - po)
                break
    PT_DYNAMIC = 2
    PT_SCE_DYNLIBDATA = 0x61000000
    dyn = next((p for p in phdrs if p["type"] == PT_DYNAMIC), None)
    lib = next((p for p in phdrs if p["type"] == PT_SCE_DYNLIBDATA), None)
    if not dyn or not lib:
        raise SystemExit("缺少 PT_DYNAMIC / PT_SCE_DYNLIBDATA")

    # 动态标签（从文件绝对偏移读）
    tags = []
    for pos in range(dyn["off"], dyn["off"] + dyn["filesz"], 16):
        tag = read_u64(data, pos)
        val = read_u64(data, pos + 8)
        if tag == 0: break
        tags.append((tag, val))
    blob = data[lib["off"]:lib["off"] + lib["filesz"]]

    def tagval(t):
        for k, v in tags:
            if k == t: return v
        return 0

    strtab = tagval(0x61000035)
    strsz = tagval(0x61000037)

    def s(off):
        # 库名偏移是相对 strtab 的，需加 strtab 基址
        full = strtab + off
        if full < 0 or full >= len(blob): return ""
        end = blob.find(b"\x00", full)
        return blob[full:end].decode("ascii", "replace") if end >= 0 else ""

    libraries, modules = {}, {}
    DT_LIB_A, DT_LIB_B = 0x61000015, 0x6100000F
    DT_MOD_A, DT_MOD_B = 0x61000016, 0x61000010
    for tag, val in tags:
        key = encode_id(val >> 48)
        name = s(val & 0xFFFFFFFF)
        if tag in (DT_LIB_A, DT_LIB_B):
            libraries[key] = name
        elif tag in (DT_MOD_A, DT_MOD_B):
            modules[key] = name
    return libraries, modules


def prx_exports(path):
    """提取 PRX 的导出 NID（shndx!=0 且名为 11 字符）。"""
    data = open(path, "rb").read()
    elf_off, self_segs = unwrap(data)
    e = data[elf_off:elf_off + 64]
    phoff = read_u64(e, 0x20)
    phentsize = read_u16(e, 0x36)
    phnum = read_u16(e, 0x38)
    phdrs = []
    for i in range(phnum):
        o = elf_off + phoff + i * phentsize
        if o + 56 > len(data): break
        typ = read_u32(data, o)
        off = read_u64(data, o + 8)
        filesz = read_u64(data, o + 32)
        phdrs.append({"type": typ, "off": off, "filesz": filesz, "orig_off": off})
    for p in phdrs:
        for ss in self_segs:
            pid = ss["id"]
            if pid >= len(phdrs): continue
            po = phdrs[pid]["orig_off"]
            ps = phdrs[pid]["filesz"]
            if p["off"] >= po and p["off"] < po + ps:
                p["off"] = ss["file_offset"] + (p["off"] - po)
                break
    dyn = next((p for p in phdrs if p["type"] == 2), None)
    lib = next((p for p in phdrs if p["type"] == 0x61000000), None)
    if not dyn or not lib:
        return set()
    tags = []
    for pos in range(dyn["off"], dyn["off"] + dyn["filesz"], 16):
        tag = read_u64(data, pos); val = read_u64(data, pos + 8)
        if tag == 0: break
        tags.append((tag, val))
    def tv(t):
        return next((v for k, v in tags if k == t), 0)
    blob = data[lib["off"]:lib["off"] + lib["filesz"]]
    symoff, symsz = tv(0x61000039), tv(0x6100003F)
    stroff, strsz = tv(0x61000035), tv(0x61000037)
    exports = set()
    for pos in range(symoff, symoff + symsz - 24 + 1, 24):
        nameoff = read_u32(blob, pos)
        shndx = read_u16(blob, pos + 6)
        if shndx == 0: continue
        end = blob.find(b"\x00", stroff + nameoff)
        name = blob[stroff + nameoff:end].decode("ascii", "replace")
        nid = name.split("#")[0]
        if len(nid) == 11 and all(c in NID_CHARS for c in nid):
            exports.add(nid)
    return exports


def main():
    eboot = sys.argv[1]
    libs, mods = parse_map(open(eboot, "rb").read())
    print("# libcode -> library")
    for k, v in sorted(libs.items(), key=lambda x: x[1]):
        print(f"{k}\t{v}")
    print("# modcode -> module")
    for k, v in sorted(mods.items(), key=lambda x: x[1]):
        print(f"{k}\t{v}")
    if "--prx" in sys.argv:
        ex = set()
        for p in sys.argv[sys.argv.index("--prx") + 1:]:
            if p.startswith("--"): break
            e = prx_exports(p)
            print(f"# PRX {p}: {len(e)} exports", file=sys.stderr)
            ex |= e
        print("# bundled PRX exports")
        for nid in sorted(ex):
            print(nid)


if __name__ == "__main__":
    main()
