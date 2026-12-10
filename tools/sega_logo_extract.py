#!/usr/bin/env python3
"""从 DIVA X 真实游戏资源解出开场 SEGA logo，合成 splash 画面（PPM/PNG）。

资源链（全部来自零售 CUSA02908，无外部素材）：
  spr_adv_cmn.farc/spr_adv_cmn.spr  → SpriteSet（内嵌 TextureSet）
  SPR_ADV_CMN_LOGO_SEGA  → tex[7]=SPRTEX_ADV_CMN_MERGE_NOCOMP_1 (2048x1024 RGBA8)
  UV=(0.4092,0.3652)-(0.7334,0.7012)  → 664x344 logo（DX/PS4 贴图，垂直翻转存储）

解密链与 shader/model 一致：FARC 条目 → AES-128-ECB(key="project_diva.bin") → GZip。
SpriteSet 的结构解析用 C#（tools/sprite_probe），本脚本做字节导出后的 UV 裁切与合成。

产出：
  data/frame_render/sega_logo_splash.ppm  白底合成图（作为真实 sprite shader 的输入纹理）
  data/frame_render/sega_logo_splash.png  同图 PNG（可直接查看）
  data/frame_render/sega_logo_alpha.png   透明底 logo（sprite 原始裁切）

用法：
  python3 tools/sega_logo_extract.py --raw /tmp/sega_atlas.raw   # 用已导出的 tex[7]
  python3 tools/sega_logo_extract.py --auto                      # 从头解密+调 sprite_probe 导出
"""
import argparse, os, sys, zlib, subprocess
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "data", "frame_render")
ATLAS_W, ATLAS_H = 2048, 1024
UV = (0.4092, 0.3652, 0.7334, 0.7012)  # u0,v0,u1,v1（v 需翻转）
SPLASH_W, SPLASH_H = 1280, 720

def decrypt_all(farc_path):
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    from farc_list import parse
    from Crypto.Cipher import AES
    cipher = AES.new(b"project_diva.bin", AES.MODE_ECB)
    info = parse(farc_path); data = open(farc_path, "rb").read()
    out = {}
    for e in info["entries"]:
        raw = data[e["offset"]:e["offset"] + e["size"]]
        d = cipher.decrypt(raw[:len(raw) // 16 * 16])
        try:
            z = zlib.decompressobj(31); plain = z.decompress(d) + z.flush()
        except zlib.error:
            continue
        out[e["name"]] = plain
    return out

def dump_tex_via_probe(spr_bytes, tex_index, out_raw):
    """把解密的 .spr 写到临时文件，调 C# sprite_probe 导出 tex 原始字节。"""
    import tempfile
    probe = os.path.join(ROOT, "tools", "sprite_probe", "bin", "Release", "net8.0", "sprite_probe.dll")
    if not os.path.exists(probe):
        raise SystemExit(f"缺少 sprite_probe，请先编译: cd tools/sprite_probe && dotnet build -c Release")
    dotnet = "/opt/dotnet8/dotnet"
    with tempfile.NamedTemporaryFile(suffix=".spr", delete=False) as tf:
        tf.write(spr_bytes); spr_tmp = tf.name
    try:
        r = subprocess.run([dotnet, probe, "tex", spr_tmp, str(tex_index), out_raw],
                           capture_output=True, text=True)
        if r.returncode != 0:
            raise SystemExit(f"sprite_probe 失败: {r.stderr}")
        print("  " + r.stdout.strip().splitlines()[0])
    finally:
        os.unlink(spr_tmp)

def crop_logo(raw_bytes):
    atlas = np.frombuffer(raw_bytes, dtype=np.uint8).reshape(ATLAS_H, ATLAS_W, 4)
    u0, v0, u1, v1 = UV
    x0, x1 = int(u0 * ATLAS_W), int(u1 * ATLAS_W)
    y0, y1 = int((1 - v1) * ATLAS_H), int((1 - v0) * ATLAS_H)  # v 翻转
    logo = atlas[y0:y1, x0:x1][::-1]  # 垂直翻转 → 正立
    return logo

def compose_splash(logo, bg=(255, 255, 255)):
    # 白底 splash，logo 等比居中放大到画面宽度 ~62%
    canvas = np.zeros((SPLASH_H, SPLASH_W, 3), dtype=np.uint8)
    canvas[:] = bg
    lh, lw = logo.shape[:2]
    scale = (SPLASH_W * 0.62) / lw
    nw, nh = int(lw * scale), int(lh * scale)
    img = Image.fromarray(logo).resize((nw, nh), Image.LANCZOS)
    arr = np.array(img)
    a = arr[:, :, 3:4].astype(float) / 255.0
    rgb = arr[:, :, :3].astype(float)
    px = (SPLASH_W - nw) // 2
    py = (SPLASH_H - nh) // 2
    region = canvas[py:py+nh, px:px+nw].astype(float)
    region = rgb * a + region * (1 - a)
    canvas[py:py+nh, px:px+nw] = region.astype(np.uint8)
    return canvas

def write_ppm(path, rgb):
    h, w = rgb.shape[:2]
    with open(path, "wb") as f:
        f.write(f"P6\n{w} {h}\n255\n".encode())
        f.write(rgb.tobytes())

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--raw", help="已导出的 tex[7] 原始 RGBA8 字节文件")
    ap.add_argument("--auto", action="store_true", help="从 farc 完整解密并导出")
    ap.add_argument("--farc", default="/workspace/ext/base/CUSA02908/rom/data/spr_adv_cmn.farc")
    args = ap.parse_args()

    os.makedirs(OUT, exist_ok=True)
    if args.raw:
        raw = open(args.raw, "rb").read()
    elif args.auto:
        print("[1/3] 解密 spr_adv_cmn.farc ...")
        entries = decrypt_all(args.farc)
        spr = entries["spr_adv_cmn.spr"]
        print("[2/3] C# 导出 tex[7] (SPR_ADV_CMN_LOGO_SEGA) ...")
        raw_tmp = "/tmp/sega_atlas.raw"
        dump_tex_via_probe(spr, 7, raw_tmp)
        raw = open(raw_tmp, "rb").read()
    else:
        raise SystemExit("需要 --raw 或 --auto")

    print("[3/3] UV 裁切 + 白底合成 ...")
    logo = crop_logo(raw)
    Image.fromarray(logo).save(os.path.join(OUT, "sega_logo_alpha.png"))
    splash = compose_splash(logo)
    ppm = os.path.join(OUT, "sega_logo_splash.ppm")
    write_ppm(ppm, splash)
    Image.fromarray(splash).save(os.path.join(OUT, "sega_logo_splash.png"))
    print(f"  logo {logo.shape[1]}x{logo.shape[0]}, splash {SPLASH_W}x{SPLASH_H}")
    print(f"  写出: {ppm}")
    print("SEGA_LOGO_EXTRACT_DONE")

if __name__ == "__main__":
    main()
