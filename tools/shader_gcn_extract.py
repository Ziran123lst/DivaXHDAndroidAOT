#!/usr/bin/env python3
"""
shader_gcn_extract.py — 从解密的 Shdr 容器切出裸 GCN 指令段

输入：shader_farc_extract.py 产出的明文 *.shdr.bin（36B 外层头 + Shdr 容器）
输出：<out>/<sha>_<stage>.gcn.bin —— 可直接喂给 shadPS4 shader_recompiler 的裸 GCN 指令流

提取算法（与参考工程 sbo_extract.py::ps4_code 完全一致，已对 DIVA X 200 抽样验证）：
    - Shdr@header, version=0x20007
    - stage   = u32(shdr+8) & 0xFF  → 1=vertex, 2=fragment（0x1902 的 0x02=fragment）
    - code    = shdr + u32(shdr+24) + 16
    - prologue = 0xBEEB03FF (s_mov_b32 vcc_hi, literal) 必须命中
    - 终点：首个「覆盖最大分支目标」的 S_ENDPGM(0xBF810000)
      （首个 S_ENDPGM 可能是早退路径，分支会跳到其后继续执行）

用法：
    python3 tools/shader_gcn_extract.py <shdr_dir> --out <gcn_dir> [--manifest <tsv>] [--limit N]
"""
import struct, os, sys, glob, argparse, collections

PROLOGUE = 0xBEEB03FF
S_ENDPGM = 0xBF810000
SHDR_MAGIC = b"Shdr"


def u32(b, p):
    return struct.unpack_from("<I", b, p)[0]


def extract_gcn(o):
    """从明文 Shdr 数据返回 (stage, gcn_bytes, meta) 或抛异常。"""
    s = o.find(SHDR_MAGIC)
    if s < 0 or s + 28 > len(o):
        raise ValueError("no Shdr magic")
    version = u32(o, s + 4)
    if version != 0x20007:
        raise ValueError(f"bad Shdr version 0x{version:x}")
    hdr2 = u32(o, s + 8)
    stage = {1: "vertex", 2: "fragment"}.get(hdr2 & 0xFF)
    if not stage:
        raise ValueError(f"unknown Shdr stage type {hdr2:#x}")

    code = s + u32(o, s + 24) + 16
    if code + 4 > len(o) or u32(o, code) != PROLOGUE:
        raise ValueError(f"no prologue @ {code:#x} (got {u32(o, code):#x})")

    container_end = len(o)
    ndwords = (container_end - code) // 4
    endpgms, max_target = [], 0
    for i in range(ndwords):
        w = u32(o, code + 4 * i)
        if w == S_ENDPGM:
            endpgms.append(i + 1)
        elif (w >> 23) == 0x17F:  # SOPP
            op = (w >> 16) & 0x7F
            if op in (2, 4, 5, 6, 7, 8, 9):  # S_BRANCH / S_CBRANCH_*
                simm = w & 0xFFFF
                if simm >= 0x8000:
                    simm -= 0x10000
                max_target = max(max_target, i + 1 + simm)
    ends = [e for e in endpgms if e >= max_target + 1]
    if ends:
        end = code + 4 * min(ends)
    elif endpgms:
        # 兜底：个别 shader 的分支目标越出所有 S_ENDPGM（异常容器），
        # 取最后一个 S_ENDPGM 作为代码终点，避免整条丢失。
        end = code + 4 * max(endpgms)
    else:
        raise ValueError(f"no S_ENDPGM at all @ {code:#x}")
    gcn = o[code:end]
    if len(gcn) < 8 or len(gcn) % 4:
        raise ValueError(f"bad GCN length {len(gcn)}")
    return stage, gcn, dict(shdr_off=s, code_off=code, hdr2=hdr2,
                            hdr6=u32(o, s + 24), max_branch_target=max_target,
                            dwords=len(gcn) // 4)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("shdr_dir", help="解密 Shdr 目录（*.shdr.bin）")
    ap.add_argument("--out", required=True, help="GCN 输出目录")
    ap.add_argument("--manifest", help="manifest TSV")
    ap.add_argument("--limit", type=int, default=0)
    a = ap.parse_args()

    files = sorted(glob.glob(os.path.join(a.shdr_dir, "*.shdr.bin")))
    if a.limit:
        files = files[:a.limit]
    os.makedirs(a.out, exist_ok=True)

    stage_cnt = collections.Counter()
    ok, fail = 0, 0
    rows = []
    total_dwords = 0
    fail_samples = []
    for f in files:
        sha = os.path.basename(f)[:16]
        try:
            o = open(f, "rb").read()
            stage, gcn, meta = extract_gcn(o)
            outname = f"{sha}_{stage}.gcn.bin"
            with open(os.path.join(a.out, outname), "wb") as g:
                g.write(gcn)
            stage_cnt[stage] += 1
            total_dwords += meta["dwords"]
            ok += 1
            rows.append((sha, stage, meta["dwords"], len(gcn), "OK"))
        except Exception as ex:
            fail += 1
            if len(fail_samples) < 5:
                fail_samples.append((os.path.basename(f), str(ex)))
            rows.append((sha, "-", 0, 0, f"FAIL: {ex}"))

    print(f"输入 Shdr     : {len(files)}")
    print(f"GCN 提取成功  : {ok}  失败: {fail}")
    print(f"阶段分布      : {dict(stage_cnt)}")
    print(f"GCN 指令总dword: {total_dwords}")
    if fail_samples:
        print(f"失败样例      : {fail_samples}")
    print(f"输出目录      : {a.out}")

    if a.manifest:
        os.makedirs(os.path.dirname(os.path.abspath(a.manifest)), exist_ok=True)
        with open(a.manifest, "w", encoding="utf-8") as mf:
            mf.write("sha\tstage\tdwords\tbytes\tstatus\n")
            for r in rows:
                mf.write("\t".join(str(x) for x in r) + "\n")
        print(f"manifest      : {a.manifest}")


if __name__ == "__main__":
    main()
