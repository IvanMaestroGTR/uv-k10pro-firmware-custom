#!/usr/bin/env python3
# Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
#
# HF assets: the Si4732 SSB patch, fetched at build time by fetch_patch.py and
# laid out so the resident loader can read it without ever loading a leaf over
# itself (it executes from the root). The ASSET area holds, in order:
#   - CMD15 : the sorted cmd_0x15 block indices (uint16 LE), read by the loader;
#   - PATCH_ASSET : the first whole blocks of patch content.
# The remaining blocks are raw data LEAVES, all of PATCH_MAX_LEAF_BLK blocks
# except the last, each no larger than the window, loaded on demand. A generated
# patch_map.h carries the split as plain #defines (no arrays in the root), so the
# C loader and this split cannot drift. patch_map.h, the .bin sidecars and the
# data-leaf .bin files are git-ignored: the Silicon Labs patch never enters git.
import os, struct, sys
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))
from app_assets import Assets, cdefine

HERE = os.path.dirname(os.path.abspath(__file__))
BLOCK = 7                                              # 7 payload bytes per 8-byte patch line
ASSET_MAX = cdefine("app_overlay.h", "APP_ASSET_MAX")  # header-sector asset area (3840 B)
WIN = int(os.environ.get("HF_LEAF_WIN", "0x420"), 0)   # leaf window, from build.sh
PATCH_FIRST_LEAF_ID = 2                                # leaves 0,1 are code (UI, CTL); patch follows. Seek removed (2.9). CW decoder deactivated (v2.1): if restored as leaf 2, set this to 3

content_bin = os.path.join(HERE, "patch_ssb_content.bin")
cmd15_bin = os.path.join(HERE, "patch_ssb_cmd15.bin")
if not (os.path.exists(content_bin) and os.path.exists(cmd15_bin)):
    sys.exit("gen_assets.py: run fetch_patch.py first (patch sidecars missing)")

content = open(content_bin, "rb").read()
cmd15 = open(cmd15_bin, "rb").read()                   # already uint16 LE bytes
cmd15_size = len(cmd15) // 2
if len(content) % BLOCK:
    sys.exit("patch content %d B is not a multiple of %d" % (len(content), BLOCK))
nblk = len(content) // BLOCK

# Band names shown in the status bar (2.7): lo kHz, hi kHz (uint16 LE), 8-char
# name NUL padded = 12 B each. First match wins (40m HAM before 41m BC at 7200).
# HF broadcast bands per ITU, amateur bands per IARU Region 1.
BANDS = [
    (150, 285, "LW BC"), (520, 1710, "MW BC"), (1810, 2000, "160m HAM"),
    (2300, 2495, "120m BC"), (3200, 3400, "90m BC"), (3500, 3800, "80m HAM"),
    (3900, 4000, "75m BC"), (4750, 5060, "60m BC"), (5351, 5367, "60m HAM"),
    (5900, 6200, "49m BC"), (7000, 7200, "40m HAM"), (7200, 7450, "41m BC"),
    (9400, 9900, "31m BC"), (10100, 10150, "30m HAM"), (11600, 12100, "25m BC"),
    (13570, 13870, "22m BC"), (14000, 14350, "20m HAM"), (15100, 15800, "19m BC"),
    (17480, 17900, "16m BC"), (18068, 18168, "17m HAM"), (18900, 19020, "15m BC"),
    (21000, 21450, "15m HAM"), (21450, 21850, "13m BC"), (24890, 24990, "12m HAM"),
    (25670, 26100, "11m BC"),
]
# Help pages (MENU), 2.8: HELP_LINES lines of 32 B (31 chars + NUL) per page,
# drawn in the 3x5 font (4 px a char: 31 chars = 124 px). The page count is
# HELP_LEN / (6 * 32) in hf_app.h, so the table is padded to whole pages.
HELP_LINES = 6
HELP = [
    "0      Mode AM USB LSB CW",
    "UP/DN  Tune by the step",
    "F      Step (digit underlined)",
    "BAND   Bandwidth",
    "SIDE3  Soft mute off/10/20 dB",
    "A/B    AVC on/off (SSB, CW)",
    "*      Type a frequency in kHz",
    "       then * OK, EXIT cancel",
    "MENU   This help",
    "EXIT   Quit (PTT too)",
]
for line in HELP:
    if len(line) > 31:
        sys.exit("help line over 31 chars: %r" % line)
HELP += [""] * (-len(HELP) % HELP_LINES)
helpbin = b"".join(line.encode().ljust(32, b"\0") for line in HELP)
bands = b"".join(struct.pack("<HH8s", lo, hi, n.encode()) for lo, hi, n in BANDS)

# Asset area: band table, cmd_0x15 table, then as many whole content blocks as fit.
asset_blk = (ASSET_MAX - len(bands) - len(helpbin) - len(cmd15)) // BLOCK
asset_blk = min(asset_blk, nblk)
asset_bytes = content[:asset_blk * BLOCK]
rem = content[asset_blk * BLOCK:]
rem_blk = nblk - asset_blk
max_leaf_blk = WIN // BLOCK                            # whole blocks that fit the window
if max_leaf_blk < 1:
    sys.exit("leaf window %d B too small for a %d-byte block" % (WIN, BLOCK))

# Clear stale patch leaves from a previous window, then re-split (uniform size).
for name in os.listdir(HERE):
    if name.startswith("patch_leaf") and name.endswith(".bin"):
        os.remove(os.path.join(HERE, name))
nleaf = 0
off = 0
while off < rem_blk:
    n = min(max_leaf_blk, rem_blk - off)
    with open(os.path.join(HERE, "patch_leaf%u.bin" % nleaf), "wb") as f:
        f.write(rem[off * BLOCK:(off + n) * BLOCK])
    nleaf += 1
    off += n

# App asset blob: BANDS at offset 0, then HELP, CMD15, PATCH_ASSET.
a = Assets('HF')
a.prefix('BANDS', bands)
a.prefix('HELP', helpbin)
a.prefix('CMD15', cmd15)
a.prefix('PATCH_ASSET', asset_bytes)
a.main()                                               # argv: <out.bin> <out.h>

# patch_map.h : plain #defines only, no arrays (nothing added to the root rodata).
m = ["/* GENERATED by gen_assets.py - DO NOT COMMIT - DO NOT EDIT.",
     " * Layout of the Si4732 SSB patch split across the asset area (CMD15 +",
     " * PATCH_ASSET, offsets in hf_assets.h) and uniform data leaves.",
     " * Derived from the Silicon Labs patch; keep it out of git. */",
     "#ifndef PATCH_MAP_H", "#define PATCH_MAP_H", "",
     "#define PATCH_BLOCKS        %uu" % nblk,
     "#define PATCH_BLOCK_BYTES   %uu" % BLOCK,
     "#define PATCH_ASSET_BLOCKS  %uu   /* first blocks, read by asset_read at PATCH_ASSET */" % asset_blk,
     "#define PATCH_MAX_LEAF_BLK  %uu   /* blocks per data leaf (last one may hold fewer) */" % max_leaf_blk,
     "#define PATCH_LEAF_COUNT    %uu" % nleaf,
     "#define PATCH_FIRST_LEAF_ID %uu   /* leaf id of patch_leaf0 (UI=0, CTL=1; CW decoder deactivated) */" % PATCH_FIRST_LEAF_ID,
     "#define CMD_0X15_SIZE       %uu   /* cmd_0x15 entries at asset offset CMD15 (uint16 LE) */" % cmd15_size,
     "", "#endif /* PATCH_MAP_H */", ""]
with open(os.path.join(HERE, "patch_map.h"), "w") as f:
    f.write("\n".join(m))

print("  assets  patch  : %d blocks -> cmd15 %d + %d in assets (%d B), %d in %d leaves of <=%d blocks"
      % (nblk, cmd15_size, asset_blk, len(cmd15) + len(asset_bytes), rem_blk, nleaf, max_leaf_blk))
