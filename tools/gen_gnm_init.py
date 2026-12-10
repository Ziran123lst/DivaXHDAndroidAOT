#!/usr/bin/env python3
"""
gen_gnm_init.py — 从参考实现（shadPS4 / divaft-aot 同源）提取 GNM 默认硬件状态序列

GNM 驱动的 `sceGnmDrawInitDefaultHardwareState350` / `sceGnmDrawInitToDefaultContextState` /
`sceGnmDispatchInitDefaultHardwareState` 必须把**真实硬件的默认寄存器状态**写进 DCB。
这些序列是实机抓包得到的固定 dword 表，不能猜。

来源：`third_party/shadps4/src/core/libraries/gnmdriver/gnmdriver_init.h`
（divaft-aot 的 GNM 驱动亦以此为准，许可证 GPL-2.0-or-later，与本项目一致）

输出：`port/runtime/include/divaft/gnm_init_sequences.h`
  inline constexpr uint32_t k<Name>[] = {...};
  inline constexpr size_t k<Name>Size = ...;

用法：
  python3 tools/gen_gnm_init.py                       # 默认路径
  python3 tools/gen_gnm_init.py --src <hdr> --out <h>
"""
import argparse
import os
import re
import sys

DEFAULT_SRC = "third_party/shadps4/src/core/libraries/gnmdriver/gnmdriver_init.h"
DEFAULT_OUT = "port/runtime/include/divaft/gnm_init_sequences.h"

ARRAY_RE = re.compile(
    r"constexpr\s+std::array\s+(\w+)\s*\{(.*?)\}\s*;\s*\n\s*static_assert\(\s*\1\.size\(\)\s*==\s*([^)]+)\)",
    re.S,
)
NUM_RE = re.compile(r"0[xX][0-9a-fA-F]+[uUlL]*|\d+[uUlL]*")


def strip_comments(text: str) -> str:
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r"/\*.*?\*/", "", text, flags=re.S)


def parse_arrays(src_text: str):
    out = []
    for m in ARRAY_RE.finditer(src_text):
        name, body, size_expr = m.group(1), strip_comments(m.group(2)), m.group(3).strip()
        values = []
        for tok in NUM_RE.findall(body):
            tok = tok.rstrip("uUlL")
            values.append(int(tok, 16) if tok.lower().startswith("0x") else int(tok))
        expect = eval(size_expr, {}, {}) if re.fullmatch(r"[0-9x+ ]+", size_expr) else None
        if expect is not None and expect != len(values):
            raise SystemExit(f"{name}: 声明长度 {expect} != 实际 {len(values)}")
        out.append((name, values, expect))
    return out


def emit(arrays, src_path: str) -> str:
    lines = [
        "// 由 tools/gen_gnm_init.py 生成，勿手工编辑。",
        f"// 源：{src_path}",
        "// 内容：GNM 默认硬件状态 / 上下文状态序列（实机抓包得到的固定 PM4 dword 表）。",
        "// SPDX-License-Identifier: GPL-2.0-or-later",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace divaft::gnm_init {",
        "",
    ]
    for name, values, _ in arrays:
        lines.append(f"// {name}（{len(values)} dwords）")
        lines.append(f"inline constexpr uint32_t k{name}[] = {{")
        for i in range(0, len(values), 6):
            chunk = ", ".join(f"0x{v:08x}u" for v in values[i:i + 6])
            lines.append(f"    {chunk},")
        lines.append("};")
        lines.append(f"inline constexpr size_t k{name}Size = {len(values)};")
        lines.append("")
    lines.append("}  // namespace divaft::gnm_init")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", default=DEFAULT_SRC)
    ap.add_argument("--out", default=DEFAULT_OUT)
    args = ap.parse_args()

    if not os.path.exists(args.src):
        print(f"[gen_gnm_init] 找不到源文件: {args.src}", file=sys.stderr)
        return 1
    with open(args.src, "r", encoding="utf-8", errors="replace") as f:
        arrays = parse_arrays(f.read())
    if not arrays:
        print("[gen_gnm_init] 未解析到任何序列", file=sys.stderr)
        return 1

    text = emit(arrays, args.src)
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        f.write(text)

    total = sum(len(v) for _, v, _ in arrays)
    print(f"[gen_gnm_init] {len(arrays)} 个序列 / {total} dwords → {args.out}")
    for name, values, _ in arrays:
        print(f"  {name:<28} {len(values):>5} dwords")
    return 0


if __name__ == "__main__":
    sys.exit(main())
