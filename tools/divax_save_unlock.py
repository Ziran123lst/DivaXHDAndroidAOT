#!/usr/bin/env python3
"""
Hatsune Miku: Project DIVA X HD (CUSA02908) Save Data Unlocker (`savefile01`).

Unlocks all Modules (服装模组), Accessories (饰品), Songs & Difficulties (全歌曲与全难度含 EXTREME),
Areas/Clouds (全云区), Quests (全地区任务与特殊任务), Events (全事件任务), Home Room Menu items,
Stage/Concert items, and Free Play mode directly in the unencrypted `LGM0`/`PRM0`/`FLAG` chunk.

All FLAG bit ranges are reverse-engineered directly from CUSA02908 `eboot.bin` (`GetFlag=0x460ee0`,
`SetFlag=0x460f20`, flag ID = 1,000,000 + bit_index) and cross-verified against live saves.

Usage:
    python3 tools/divax_save_unlock.py <path/to/savefile01> [--backup <path>] [--dry-run]
"""

from __future__ import annotations

import argparse
import os
import shutil
import struct
import sys
from pathlib import Path

# Verified FLAG bit ranges (inclusive start, exclusive end) from CUSA02908 eboot.bin:
# NOTE: Inverted flags (getter uses `xorb $1, %al`, such as NEW badges at 8841/9041/21259/23259/
# 24459/24658/25008/25948/29952/46436/20258) are intentionally NOT touched so UI badges stay sane.
UNLOCK_RANGES: list[tuple[str, int, int]] = [
    # All Clouds / Areas (Neutral, Cute, Cool, Beauty, Chaos, Final: 1..6)
    ("clouds_unlocked", 21, 27),              # FLAG[20 + 1..6]      (0x485e90)
    ("clouds_opened", 29482, 29488),          # FLAG[29481 + 1..6]   (0x485ef0, AET_AREA_OPEN)

    # All Quests: Area Quests, Special Quests, Medley Quests, Event Quests (1..850, opt-in only)
    ("quests_unlocked", 256, 1106),           # FLAG[255 + 1..850]   (0x4738f0)
    ("quests_selectable", 1106, 1956),        # FLAG[1105 + 1..850]  (0x473950, AET_QUEST_LIST01)

    # All 30 Songs (24 regular + 6 medleys + DLC slots, 1..99) & All 4 Difficulties (EASY..EXTREME)
    ("songs_unlocked", 8642, 8741),           # FLAG[8641 + 1..99]   (0x46eef0)
    ("songs_available", 8742, 8841),          # FLAG[8741 + 1..99]   (0x46ef50, SPR_AREA_SONG)
    ("songs_seen", 8942, 9041),               # FLAG[8941 + 1..99]   (0x46f170)
    ("songs_freeplay", 46336, 46435),         # FLAG[46335 + 1..99]  (0x46efb0)
    ("songs_all_diffs", 11542, 11902),        # FLAG[11538 + s*4+d]  (0x46f870, EASY/NORM/HARD/EXT)

    # All Modules / Costumes (衣服/模组, 500 slots: 0..499)
    ("modules_owned", 20259, 20759),          # FLAG[20259 + 0..499] (0x4818d0)
    ("modules_seen", 20759, 21259),           # FLAG[20759 + 0..499] (0x481920)

    # All Accessories (饰品, 500 slots: 0..499)
    ("accessories_owned", 22259, 22759),      # FLAG[22259 + 0..499] (0x482700)
    ("accessories_seen", 22759, 23259),       # FLAG[22759 + 0..499] (0x482750, SPR_DRITM_THMB)
    ("accessories_used", 23759, 24259),       # FLAG[23759 + 0..499] (0x482850, completion check)

    # All Stages / Home Room Themes / Presents / Album Illustrations / Titles
    ("stages_unlocked", 24259, 24359),        # FLAG[24259 + 0..99]  (0x471340)
    ("stages_seen", 24359, 24459),            # FLAG[24359 + 0..99]  (0x4713a0)
    ("room_themes_owned", 24560, 24608),      # FLAG[24559 + 1..48]  (0x483520, AET_HOME_THM)
    ("room_themes_seen", 24609, 24658),       # FLAG[24608 + 1..49]  (0x483580)
    ("presents_unlocked", 24758, 25008),      # FLAG[24758 + 0..249] (0x4838f0, AET_HOME_PRS_MAIN)
    ("illust_owned", 25259, 25408),           # FLAG[25258 + 1..149] (0x483f40, SPR_ILLUST_FULL)
    ("illust_seen", 25409, 25558),            # FLAG[25408 + 1..149] (0x484070)
    ("titles_unlocked", 25709, 25829),        # FLAG[25708 + 1..120] (0x464d90, AET_SEL_RECORD)
    ("titles_seen", 25829, 25949),            # FLAG[25828 + 1..120] (0x464df0)

    # Mark story/cloud-intro Home Room events as already watched so opening Clouds 2..6
    # does NOT trigger an unskippable cutscene marathon upon entering Home Room.
    ("events_watched_main", 27093, 28117),    # FLAG[27093..28116]   (watched event flags)
    ("events_watched_cloud", 29540, 29591),   # FLAG[29540..29590]   (watched cloud-intro flags)

    # All 7 Home Room Menu items (地區任務/事件任務/禮物/更換樣式/後台準備/確認親密度/相簿)
    ("home_menu_unlocked", 29830, 29837),     # FLAG[29830 + 0..6]   (0x46a900)
    ("home_menu_seen", 29837, 29844),         # FLAG[29837 + 0..6]   (0x46a940)

    # Free Play / Concert Editor global mode unlock
    ("freeplay_mode_flag", 29954, 29955),     # FLAG[29954]          (0x46df60)
]

# Exact 34 base quest slots (PRDB +0x48: 30 base songs 180100..183000 + Final Medley 299900/299901
# + DLC songs Sharing The World 183100 [slot 332] & Hand in Hand 183200 [slot 341]).
# Free Play visibility (0x48c670 -> 0x48c4a0) requires at least one quest of each song to have
# FLAG[1955 + qslot] == 1 (0x4739b0). Setting ONLY these 34 bits unlocks all 30 base songs +
# 2 DLC songs in Free Play WITHOUT touching quests_unlocked (256..1106) or quests_selectable.
SONG_BASE_QUEST_SLOTS: tuple[int, ...] = (
    1, 10, 19, 28, 37, 46, 55, 64, 73, 84, 95, 104, 113, 122, 131, 140,
    149, 158, 167, 176, 185, 194, 203, 212, 221, 230, 239, 248, 257, 266,
    329, 330, 332, 341,
)

# Default verified groups: All 30 Free Play songs + 4 diffs, all 5 Clouds + Final Cloud,
# story_progress >= 20100 (unlocks 5-area Area Select wheel & Home menu),
# 100% Modules, 100% Accessories, 100% Room Items/Presents, Stages — quests left untouched.
SAFE_GROUPS = {
    "clouds_unlocked", "clouds_opened", "story_progress",
    "songs_unlocked", "songs_available", "songs_seen", "songs_freeplay", "songs_all_diffs",
    "freeplay_mode_flag", "freeplay_song_quests",
    "modules_owned", "modules_seen",
    "accessories_owned", "accessories_seen", "accessories_used",
    "stages_unlocked", "stages_seen",
    "room_themes_owned", "room_themes_seen",
    "presents_unlocked", "presents_qty",
    "events_watched_main", "events_watched_cloud",
    "home_menu_unlocked", "home_menu_seen",
}


def find_chunks(buf: bytes) -> dict[str, tuple[int, int]]:
    """Locate sections inside an `LGM0`/`PRM0` DIVA X HD savefile."""
    if len(buf) < 0x60 or buf[0:4] != b"LGM0":
        raise ValueError("Invalid savefile: missing LGM0 header")
    if buf[0x20:0x24] != b"PRM0":
        raise ValueError("Invalid savefile: missing PRM0 container at 0x20")

    chunks: dict[str, tuple[int, int]] = {}
    off = 0x40
    while off + 0x20 <= len(buf):
        magic, sec_sz, hdr_sz, _flags, _depth, data_sz = struct.unpack_from("<4sIIIII", buf, off)
        if magic == b"EOFC":
            break
        data_off = off + hdr_sz
        if data_off + data_sz > len(buf):
            raise ValueError(f"{magic!r} chunk exceeds file size")
        chunks[magic.decode("ascii")] = (data_off, data_sz)
        if hdr_sz < 0x20 or sec_sz == 0:
            break
        off += hdr_sz + sec_sz
    if "FLAG" not in chunks:
        raise ValueError("FLAG chunk not found in savefile")
    return chunks


def unlock_save(
    save_path: Path,
    backup_path: Path | None = None,
    *,
    mark_quests_cleared: bool = False,
    dry_run: bool = False,
    full: bool = False,
    groups: set[str] | None = None,
) -> dict[str, int]:
    raw = bytearray(save_path.read_bytes())
    chunks = find_chunks(raw)
    data_off, data_sz = chunks["FLAG"]
    max_bits = data_sz * 8

    active = groups if groups else (({r[0] for r in UNLOCK_RANGES} | {"freeplay_song_quests", "presents_qty", "story_progress"}) if full else SAFE_GROUPS)
    ranges = [r for r in UNLOCK_RANGES if r[0] in active]
    if mark_quests_cleared:
        ranges.append(("quests_cleared", 1956, 2806))

    before_bits = sum(bin(b).count("1") for b in raw[data_off : data_off + data_sz])
    stats: dict[str, int] = {}

    for name, start, end in ranges:
        if end > max_bits:
            raise ValueError(f"Range {name} ({start}..{end}) exceeds FLAG bit capacity ({max_bits})")
        newly_set = 0
        for bit in range(start, end):
            byte_idx = data_off + (bit >> 3)
            mask = 1 << (bit & 7)
            if not (raw[byte_idx] & mask):
                raw[byte_idx] |= mask
                newly_set += 1
        stats[name] = newly_set

    if "freeplay_song_quests" in active:
        newly_set = 0
        for qslot in SONG_BASE_QUEST_SLOTS:
            bit = 1955 + qslot
            byte_idx = data_off + (bit >> 3)
            mask = 1 << (bit & 7)
            if not (raw[byte_idx] & mask):
                raw[byte_idx] |= mask
                newly_set += 1
        stats["freeplay_song_quests"] = newly_set

    if "presents_qty" in active and "I8  " in chunks:
        i8_off, i8_sz = chunks["I8  "]
        filled = 0
        for pid in range(1, 251):
            idx = i8_off + 2392 + pid
            if idx < i8_off + i8_sz and raw[idx] == 0:
                raw[idx] = 5
                filled += 1
        stats["presents_qty_i8"] = filled

    # Story progression counter I32[11] (ID 0x2191cb = 2,200,011, checked via 0xa5eb0 -> 0x465420).
    # Area Select wheel (0x105972) computes `areas = 1 + (I32[11] >= 20000) * 4`: below 20000 it
    # hard-locks the wheel to 1 area (Neutral only) even if all clouds_opened FLAG bits are set!
    # Raising to 20100 unlocks all 5 areas (Neutral/Cute/Cool/Beauty/Chaos) + all 7 Home menu items.
    if "story_progress" in active and "I32 " in chunks:
        i32_off, i32_sz = chunks["I32 "]
        if 12 * 4 <= i32_sz:
            cur_prog = struct.unpack_from("<i", raw, i32_off + 11 * 4)[0]
            if cur_prog < 20100:
                struct.pack_into("<i", raw, i32_off + 11 * 4, 20100)
                stats["story_progress_i32_11"] = 20100

    after_bits = sum(bin(b).count("1") for b in raw[data_off : data_off + data_sz])

    if not dry_run:
        if backup_path is not None:
            backup_path.parent.mkdir(parents=True, exist_ok=True)
            if not backup_path.exists():
                shutil.copy2(save_path, backup_path)
        tmp_path = save_path.with_suffix(save_path.suffix + ".tmp")
        tmp_path.write_bytes(raw)
        os.replace(tmp_path, save_path)

    stats["_before_total_bits"] = before_bits
    stats["_after_total_bits"] = after_bits
    return stats


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Unlock all modules, accessories, songs, areas, quests, and events in DIVA X HD savefile01."
    )
    parser.add_argument("savefile", type=Path, help="Path to savefile01")
    parser.add_argument(
        "--backup",
        type=Path,
        default=None,
        help="Backup path for original savefile01 (recommended: OUTSIDE savedata0/)",
    )
    parser.add_argument(
        "--mark-quests-cleared",
        action="store_true",
        help="Also mark all quests as cleared (default: keep uncleared so they remain playable)",
    )
    parser.add_argument("--full", action="store_true", help="EXPERIMENTAL: also write quest/song/cloud/menu flags (can break quest entry)")
    parser.add_argument("--groups", default="", help="comma-separated group names to write (overrides default), e.g. songs_unlocked,songs_all_diffs")
    parser.add_argument("--dry-run", action="store_true", help="Inspect changes without writing")
    args = parser.parse_args()

    if not args.savefile.is_file():
        print(f"ERROR: savefile not found: {args.savefile}", file=sys.stderr)
        return 1

    stats = unlock_save(
        args.savefile,
        args.backup,
        mark_quests_cleared=args.mark_quests_cleared,
        dry_run=args.dry_run,
        full=args.full,
        groups=set(filter(None, args.groups.split(","))) or None,
    )
    before = stats.pop("_before_total_bits")
    after = stats.pop("_after_total_bits")
    mode = "DRY-RUN" if args.dry_run else "APPLIED"
    print(f"[{mode}] {args.savefile}")
    if args.backup and not args.dry_run:
        print(f"  Backup: {args.backup}")
    print(f"  FLAG set bits: {before} -> {after} (+{after - before})")
    for k, v in stats.items():
        if v:
            print(f"    + {k}: {v} bits")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
