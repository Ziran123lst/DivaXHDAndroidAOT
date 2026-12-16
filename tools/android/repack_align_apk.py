#!/usr/bin/env python3
"""Repack APK replacing lib/arm64-v8a/{libbbgpu,libbbcpu,libbbprobe}.so
with 4096-byte page alignment for all uncompressed .so files and 4-byte alignment
for other uncompressed entries (resources.arsc, etc.)."""
import os, sys, struct, zipfile

if len(sys.argv) != 4:
    print(f"Usage: {sys.argv[0]} <base.apk> <libs_dir> <out_aligned.apk>")
    sys.exit(1)

base_apk, libs_dir, out_apk = sys.argv[1], sys.argv[2], sys.argv[3]
replace_map = {}
for name in ("libbbgpu.so", "libbbcpu.so", "libbbprobe.so"):
    p = os.path.join(libs_dir, name)
    if os.path.isfile(p):
        replace_map[f"lib/arm64-v8a/{name}"] = p

with zipfile.ZipFile(base_apk, "r") as zin, zipfile.ZipFile(out_apk, "w") as zout:
    for info in zin.infolist():
        fn = info.filename
        if fn.startswith("META-INF/"):
            continue
        if fn in replace_map:
            with open(replace_map[fn], "rb") as f:
                data = f.read()
            compress_type = zipfile.ZIP_STORED
        else:
            data = zin.read(fn)
            compress_type = info.compress_type
            if fn.endswith(".so") or fn == "resources.arsc":
                compress_type = zipfile.ZIP_STORED

        zi = zipfile.ZipInfo(fn, date_time=info.date_time)
        zi.compress_type = compress_type
        zi.external_attr = info.external_attr
        zi.create_system = info.create_system

        # Compute exact data start offset inside output ZIP if written with empty extra
        if compress_type == zipfile.ZIP_STORED:
            align = 4096 if fn.endswith(".so") else 4
            cur_pos = zout.fp.tell()
            hdr_len = 30 + len(fn.encode("utf-8"))
            data_pos = cur_pos + hdr_len
            pad = (align - (data_pos % align)) % align
            if pad:
                zi.extra = b"\x00" * pad

        zout.writestr(zi, data, compress_type=compress_type)

# Strictly verify alignment of every ZIP_STORED entry
with open(out_apk, "rb") as f, zipfile.ZipFile(out_apk, "r") as zchk:
    for info in zchk.infolist():
        if info.compress_type != zipfile.ZIP_STORED:
            continue
        f.seek(info.header_offset)
        sig, _, _, _, _, _, _, _, _, fn_len, ex_len = struct.unpack("<IHHHHHIIIHH", f.read(30))
        assert sig == 0x04034B50, f"Bad local header sig for {info.filename}"
        data_off = info.header_offset + 30 + fn_len + ex_len
        if info.filename.endswith(".so"):
            assert data_off % 4096 == 0, f"{info.filename} data_off={data_off} not 4096-aligned!"
            print(f"  OK 4096-aligned: {info.filename} ({info.file_size} B, offset=0x{data_off:x})")
        elif info.filename == "resources.arsc":
            assert data_off % 4 == 0, f"resources.arsc data_off={data_off} not 4-aligned!"
            print(f"  OK    4-aligned: {info.filename} ({info.file_size} B, offset=0x{data_off:x})")
print("Aligned APK written:", out_apk)
