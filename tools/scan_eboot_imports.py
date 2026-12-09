#!/usr/bin/env python3
"""
scan_eboot_imports.py — 从解密后的 eboot 提取导入 NID 清单（实验性）

⚠ 本工具在真实 PS4 eboot 上**尚未校准**。PS4 的导入符号在 ELF 里的存放方式
  与常规 Linux ELF 不同（NID 以 8 字节二进制形式出现，而非可读函数名），
  因此先用 --dump-raw 看原始 dynsym 条目，再按实际情况微调本文件。

前置：需要**已解密**的 eboot.bin（SELF 或纯 ELF）。
     加密零售 PKG 里的 eboot 无法解析 —— 这是移植的硬门槛。

用法：
    python3 scan_eboot_imports.py eboot.bin --out imports.tsv
    python3 scan_eboot_imports.py eboot.bin --dump-raw 32     # 看原始符号表
"""
import struct, sys, base64, string

SELF_MAGIC = b"\x4f\x15\x3d\x1d"
ELF_MAGIC = b"\x7fELF"
NID_CHARS = set(string.ascii_letters + string.digits + "-_+")


def find_elf(data):
    """SELF 里定位内嵌 ELF；纯 ELF 直接返回 0。"""
    if data[:4] == ELF_MAGIC:
        return 0, "ELF"
    if data[:4] == SELF_MAGIC:
        elf_off, = struct.unpack("<Q", data[0x40:0x48])
        if data[elf_off:elf_off + 4] == ELF_MAGIC:
            return elf_off, "SELF"
        # 兜底：扫描前 4 KB
        i = data.find(ELF_MAGIC, 0, 0x1000)
        if i > 0:
            return i, "SELF(扫描)"
        raise SystemExit("SELF 中未找到内嵌 ELF")
    raise SystemExit("既不是 ELF 也不是 SELF —— 大概率仍是加密数据")


def parse_elf64(data, base):
    e = data[base:base + 64]
    if e[:4] != ELF_MAGIC:
        raise SystemExit("ELF 头无效")
    ei_class = e[4]
    if ei_class != 2:
        raise SystemExit(f"非 ELF64（ei_class={ei_class}）")
    e_shoff, = struct.unpack("<Q", e[0x28:0x30])
    e_shentsize, e_shnum = struct.unpack("<HH", e[0x3A:0x3E])
    e_shstrndx, = struct.unpack("<H", e[0x3E:0x40])

    shs = []
    for i in range(e_shnum):
        o = base + e_shoff + i * e_shentsize
        s = data[o:o + 64]
        if len(s) < 64:
            break
        name, typ, flags, addr, off, size, link, info, align, entsize = struct.unpack("<IIQQQQIIQQ", s)
        shs.append(dict(name=name, type=typ, offset=off, size=size,
                        link=link, entsize=entsize))
    if not shs:
        raise SystemExit("节表为空")

    def shname(i):
        st = shs[e_shstrndx]
        a = st["offset"] + shs[i]["name"]
        return data[a:data.index(b"\x00", a)].decode("utf-8", "replace")

    for i in range(len(shs)):
        shs[i]["sname"] = shname(i)
    return shs


def scan(data, base, shs, dump_raw=0):
    dynsym = next((s for s in shs if s["sname"] == ".dynsym"), None)
    dynstr = next((s for s in shs if s["sname"] == ".dynstr"), None)
    if not dynsym:
        raise SystemExit("找不到 .dynsym")
    ent = dynsym["entsize"] or 24
    n = dynsym["size"] // ent
    print(f"# .dynsym: {n} 个符号, entsize={ent}", file=sys.stderr)

    strtab = data[dynstr["offset"]:dynstr["offset"] + dynstr["size"]] if dynstr else b""

    out = []
    guess = "--guess-nids" in sys.argv
    for i in range(n):
        o = dynsym["offset"] + i * ent
        st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack("<IBBHQQ", data[o:o + 24])
        if i == 0 or not any(data[o:o + ent]):
            continue  # 跳过空符号

        if dump_raw and i < dump_raw:
            raw = data[o:o + ent]
            print(f"  [{i:3d}] name={st_name:<6} info={st_info:#04x} shndx={st_shndx:<3} "
                  f"val={st_value:#x} raw={raw[:16].hex()}", file=sys.stderr)

        # 情况 A：st_name 指向 11 字符 NID 字符串，或指向可读符号名
        if st_name and st_name < len(strtab):
            s = strtab[st_name:strtab.index(b"\x00", st_name)]
            if len(s) == 11 and all(chr(c) in NID_CHARS for c in s):
                out.append((s.decode(), "", ""))
                continue
            txt = s.decode("utf-8", "replace")
            if txt:
                out.append(("", "", txt))
                continue

        # 情况 B：st_name == 0，NID 可能以 8 字节裸值存放（PS4 常见）
        # 该路径是**推测**，必须加 --guess-nids 才启用，且需在真实 eboot 上核对
        if guess and st_name == 0 and st_shndx == 0 and st_value == 0 and st_size == 0:
            nid = base64.b64encode(data[o + 8:o + 16]).decode().rstrip("=")
            out.append((nid, "", "(推测)"))
        elif st_name == 0 and st_shndx == 0:
            out.append(("", "", f"(未识别 st_info={st_info:#04x})"))
    return out


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    path = sys.argv[1]
    data = open(path, "rb").read()
    base, kind = find_elf(data)
    print(f"# 容器: {kind}, ELF 偏移: {base:#x}, 文件大小: {len(data):,}", file=sys.stderr)
    shs = parse_elf64(data, base)
    dump = int(sys.argv[sys.argv.index("--dump-raw") + 1]) if "--dump-raw" in sys.argv else 0
    rows = scan(data, base, shs, dump)
    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else None

    lines = ["# nid\tlib\tname\t(由 scan_eboot_imports.py 生成，需人工核对)"]
    seen = set()
    for nid, lib, name in rows:
        key = (nid, lib, name)
        if key in seen:
            continue
        seen.add(key)
        lines.append("\t".join([nid, lib, name]))
    text = "\n".join(lines) + "\n"
    if out:
        open(out, "w", encoding="utf-8").write(text)
        print(f"# 写出 {len(lines)-1} 条 → {out}", file=sys.stderr)
    else:
        print(text)


if __name__ == "__main__":
    main()
