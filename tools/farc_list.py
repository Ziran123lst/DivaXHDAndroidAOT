#!/usr/bin/env python3
"""
farc_list.py — 解析 SEGA FARC 容器（DIVA 系列资源格式）

格式（据 shader_ps4.farc 实测）：
  0x00  magic  "FARC"
  0x04  u32    版本/标志
  0x08  u32    条目数
  0x0C  u32
  0x10  u32    数据区起始
  0x14  u32
  0x1C  条目表开始（表尾 = 数据区起点 0xE0000）：
        文件名（NUL 结尾，无填充）
        u32 BE  数据偏移
        u32 BE  数据大小
        u32 BE  附加字段（用途待定，可能是解压后大小）

用法：
    python3 farc_list.py <file.farc>              # 摘要
    python3 farc_list.py <file.farc> --list 20    # 前 20 条明细
    python3 farc_list.py <file.farc> --json out.json
"""
import struct, sys, json, os

HDR = 0x1C


def parse(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"FARC":
        raise SystemExit(f"不是 FARC 容器（magic={data[:4]!r}）")
    ver, cnt_hint, _z, data_off, _y = struct.unpack(">IIIII", data[4:0x18])

    entries = []
    p = HDR
    n = len(data)
    while p < n:
        e = data.find(b"\x00", p, p + 256)
        if e < 0:
            break
        name = data[p:e].decode("utf-8", "replace")
        if not name or any(ord(c) < 32 for c in name):
            break
        q = e + 1          # 条目无填充：名称 + NUL + 12 字节字段
        if q + 12 > n:
            break
        off, size, extra = struct.unpack(">III", data[q:q + 12])
        if off + size > n:
            break
        entries.append(dict(name=name, offset=off, size=size, extra=extra,
                            table_pos=p))
        p = q + 12

    # 覆盖率校验：数据区是否被条目完整覆盖
    covered = sum(e["size"] for e in entries)
    first = min((e["offset"] for e in entries), default=0)
    last = max((e["offset"] + e["size"] for e in entries), default=0)
    return dict(path=path, file_size=n, version=ver, count_hint=cnt_hint,
                data_start=data_off, entries=entries, covered=covered,
                span=(first, last))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    info = parse(sys.argv[1])
    es = info["entries"]

    print(f"文件      : {info['path']}  ({info['file_size']:,} B)")
    print(f"头部版本  : {info['version']:#010x}   头部条目数: {info['count_hint']}")
    print(f"解析条目  : {len(es)}")
    print(f"数据跨度  : {info['span'][0]:,} – {info['span'][1]:,}")
    print(f"条目总量  : {info['covered']:,} B")
    if es:
        ratio = info["covered"] / max(info["span"][1] - info["span"][0], 1)
        print(f"覆盖密度  : {ratio * 100:.1f}%  "
              f"({'结构解析可信' if 0.5 < ratio <= 1.05 else '需复核'})")
        print(f"名称样例  : {', '.join(e['name'] for e in es[:6])}")

        # 后缀分布
        from collections import Counter
        suf = Counter(os.path.splitext(e["name"])[1] or "(无)" for e in es)
        print("\n后缀分布:")
        for k, v in suf.most_common(10):
            print(f"   {k:<10} {v}")

    if "--list" in sys.argv:
        k = int(sys.argv[sys.argv.index("--list") + 1])
        print(f"\n{'名称':<40}{'偏移':>12}{'大小':>12}")
        for e in es[:k]:
            print(f"{e['name']:<40}{e['offset']:>12,}{e['size']:>12,}")

    if "--json" in sys.argv:
        out = sys.argv[sys.argv.index("--json") + 1]
        json.dump(info, open(out, "w", encoding="utf-8"), ensure_ascii=False, indent=1)
        print(f"\n已写出: {out}")


if __name__ == "__main__":
    main()
