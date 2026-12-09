#!/usr/bin/env python3
"""
ps4_elf_imports.py — 从 PS4 ELF/SELF 提取导入 NID 清单

依据 bb-recomp 的 shared/prepare/ps4.cpp 实现：
  DT_SCE_SYMTAB / DT_SCE_SYMTABSZ 与 DT_SCE_STRTAB / DT_SCE_STRSIZE
  都是相对 PT_SCE_DYNLIBDATA 段的偏移（不是虚拟地址）。

符号名格式：`<11字符NID>#<库名>`，导入符号 st_shndx == 0。

用法：
    python3 ps4_elf_imports.py eboot.elf --out imports.tsv
    python3 ps4_elf_imports.py eboot.bin --debug        # SELF 也支持
"""
import struct, sys

PT_LOAD = 1
PT_DYNAMIC = 2
PT_SCE_DYNLIBDATA = 0x61000000

DT_SCE_STRTAB = 0x61000035
DT_SCE_STRSIZE = 0x61000037
DT_SCE_SYMTAB = 0x61000039
DT_SCE_SYMTABSZ = 0x6100003F


def find_elf(d):
    if d[:4] == b"\x7fELF":
        return 0
    if d[:4] == b"\x4f\x15\x3d\x1d":
        off, = struct.unpack("<Q", d[0x40:0x48])
        if d[off:off + 4] == b"\x7fELF":
            return off
        i = d.find(b"\x7fELF", 0, 0x1000)
        if i > 0:
            return i
    raise SystemExit("不是 ELF/SELF")


def parse(data):
    base = find_elf(data)
    e = data[base:base + 64]
    phoff, = struct.unpack("<Q", e[0x20:0x28])
    phentsize, phnum = struct.unpack("<HH", e[0x36:0x3A])
    phdrs = []
    for i in range(phnum):
        p = data[base + phoff + i * phentsize: base + phoff + (i + 1) * phentsize]
        typ, flags, off, vaddr, paddr, filesz, memsz, align = struct.unpack("<IIQQQQQQ", p[:56])
        phdrs.append((typ, off, filesz))

    dyn = next((p for p in phdrs if p[0] == PT_DYNAMIC), None)
    lib = next((p for p in phdrs if p[0] == PT_SCE_DYNLIBDATA), None)
    if not dyn or not lib:
        raise SystemExit(f"缺少 PT_DYNAMIC / PT_SCE_DYNLIBDATA（段类型: {[hex(p[0]) for p in phdrs]}）")

    tags = {}
    for pos in range(dyn[1], dyn[1] + dyn[2], 16):
        tag, val = struct.unpack("<QQ", data[pos:pos + 16])
        if tag == 0:
            break
        tags[tag] = val

    blob = data[lib[1]:lib[1] + lib[2]]
    a, n = tags[DT_SCE_SYMTAB], tags[DT_SCE_SYMTABSZ]
    sa, sn = tags[DT_SCE_STRTAB], tags[DT_SCE_STRSIZE]
    syms = blob[a:a + n]
    strings = blob[sa:sa + sn]

    def s(off):
        end = strings.find(b"\x00", off)
        return strings[off:end].decode("ascii", "replace") if end >= 0 else ""

    out = []
    for pos in range(0, len(syms), 24):
        nameoff, info, other, shndx = struct.unpack("<IBBH", syms[pos:pos + 8])
        value, size = struct.unpack("<QQ", syms[pos + 8:pos + 24])
        full = s(nameoff)
        if not full:
            continue
        nid, sep, libname = full.partition("#")
        is_import = (shndx == 0 and (info & 15) == 2)
        out.append(dict(nid=nid, lib=libname if sep else "", name=full,
                        import_=is_import, value=value, size=size,
                        info=info, shndx=shndx))
    return base, out


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    data = open(sys.argv[1], "rb").read()
    base, rows = parse(data)
    imps = [r for r in rows if r["import_"]]
    print(f"ELF 偏移 {base:#x} ｜ 符号 {len(rows)} ｜ 导入 {len(imps)} ｜ 库 {len(set(r['lib'] for r in imps))}", file=sys.stderr)

    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else None
    lines = ["# nid\tlib\tname"]
    for r in imps:
        lines.append("\t".join([r["nid"], r["lib"], r["name"]]))
    text = "\n".join(lines) + "\n"
    if out:
        open(out, "w", encoding="utf-8").write(text)
        print(f"写出 {len(imps)} 条 → {out}", file=sys.stderr)
    else:
        print(text[:4000])


if __name__ == "__main__":
    main()
