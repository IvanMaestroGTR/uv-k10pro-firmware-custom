#!/usr/bin/env python3
# Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
#
# Fetch the Si4735/Si4732 SSB patch at BUILD TIME and emit it as a C header for
# the SSBPATCH overlay app. The patch is Silicon Labs proprietary firmware,
# redistributed by the community (pu2clr, Vadim Afonkin at 
# https://github.com/pu2clr/SI4735) and NOT under the MIT license of the pu2clr 
# library. It must never live in this repository: this script pulls it during 
# compilation, and the generated header is git-ignored.
#
# This patch is included in this app for NON-commercial use ONLY. The author
# and repository owner are not responsible for any mis-use of the current 
# application, source-code and loaded patch.
#
# Reproducibility: the upstream file is pinned to an exact commit and its
# SHA-256 is checked before anything is written. A changed or missing upstream
# is a hard build failure, not a silent fallback to different bytes.
#
# Source: pu2clr/SI4735, src/patch_ssb_compressed.h (init patch, compressed:
# ssb_patch_content holds 7 bytes per 8-byte line with the leading 0x15/0x16
# command byte stripped; cmd_0x15 lists the line indices that start with 0x15,
# every other line starts with 0x16). This is the variant the ATS-20 (Si4732-A10)
# uses for working SSB RX. The on-device loader reconstructs the 8-byte lines.

import argparse
import hashlib
import os
import re
import struct
import sys
import urllib.request

# --- upstream pin (change these two together, re-run, commit nothing) ---------
PIN_COMMIT = "123eccc730dc03c0ccc28526cbea6e305da7d2fc"
PIN_SHA256 = "43e706d2628d34abf36951eba176f9464b586355b4ad800ca0bcf424ebf040a1"
UPSTREAM_PATH = "src/patch_ssb_compressed.h"

PRIMARY_BASE = "https://raw.githubusercontent.com/pu2clr/SI4735"
# Private archive mirror (resilience if upstream disappears). Same commit/SHA.
# A private repo needs a token: set GH_TOKEN and pass --mirror-base to use it.
MIRROR_BASE_DEFAULT = "https://raw.githubusercontent.com/jdenoy/SI4735-archive"


def fetch(base, commit, path, token=None):
    url = "%s/%s/%s" % (base.rstrip("/"), commit, path)
    req = urllib.request.Request(url, headers={"User-Agent": "ssbpatch-fetch"})
    if token:
        req.add_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(req, timeout=30) as r:
        return url, r.read()


def parse_u8_array(src, name):
    m = re.search(r"\b" + name + r"\s*\[\s*\]\s*=\s*\{(.*?)\}", src, re.S)
    if not m:
        raise ValueError("array %s not found" % name)
    return [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{1,2}", m.group(1))]


def parse_u16_array(src, name):
    m = re.search(r"\b" + name + r"\s*\[\s*\]\s*=\s*\{(.*?)\}", src, re.S)
    if not m:
        raise ValueError("array %s not found" % name)
    # decimal line indices
    return [int(x) for x in re.findall(r"\d+", m.group(1))]


def emit_header(out_path, content, cmd0x15, src_url):
    rows = []
    rows.append("/* GENERATED FILE - DO NOT COMMIT - DO NOT EDIT.")
    rows.append(" * Silicon Labs proprietary SSB patch, fetched at build time.")
    rows.append(" * Derived from pu2clr/SI4735 %s" % UPSTREAM_PATH)
    rows.append(" * at commit %s" % PIN_COMMIT)
    rows.append(" * (%s)." % src_url)
    rows.append(" * Not covered by the pu2clr MIT license. Not for commercial use.")
    rows.append(" */")
    rows.append("#ifndef SSB_PATCH_GENERATED_H")
    rows.append("#define SSB_PATCH_GENERATED_H")
    rows.append("")
    rows.append("/* Compressed init patch: 7 data bytes per 8-byte line, the")
    rows.append(" * leading 0x15/0x16 command byte stripped. The loader inserts")
    rows.append(" * 0x15 on the lines listed in cmd_0x15, 0x16 on all others. */")
    rows.append("static const unsigned char ssb_patch_content[] = {")
    for i in range(0, len(content), 12):
        chunk = content[i:i + 12]
        rows.append("    " + "".join("0x%02X, " % b for b in chunk).rstrip())
    rows.append("};")
    rows.append("static const unsigned int ssb_patch_content_size = sizeof ssb_patch_content;")
    rows.append("")
    rows.append("static const unsigned short cmd_0x15[] = {")
    for i in range(0, len(cmd0x15), 12):
        chunk = cmd0x15[i:i + 12]
        rows.append("    " + "".join("%d, " % v for v in chunk).rstrip())
    rows.append("};")
    rows.append("static const unsigned int cmd_0x15_size = sizeof(cmd_0x15) / sizeof(cmd_0x15[0]);")
    rows.append("")
    rows.append("#endif /* SSB_PATCH_GENERATED_H */")
    with open(out_path, "w") as f:
        f.write("\n".join(rows) + "\n")


def main():
    ap = argparse.ArgumentParser(description="Fetch + verify the SSB patch, emit a C header.")
    ap.add_argument("out", nargs="?", default="patch_ssb_generated.h",
                    help="output header path (default: patch_ssb_generated.h)")
    ap.add_argument("--commit", default=PIN_COMMIT, help="override the pinned commit")
    ap.add_argument("--primary-base", default=PRIMARY_BASE, help="raw base URL of the upstream repo")
    ap.add_argument("--mirror-base", default=None,
                    help="raw base URL of the private archive mirror (used if primary fails); "
                         "default %s with GH_TOKEN" % MIRROR_BASE_DEFAULT)
    ap.add_argument("--no-verify", action="store_true",
                    help="skip the SHA-256 check (debug only, never in a real build)")
    args = ap.parse_args()

    token = os.environ.get("GH_TOKEN")
    sources = [(args.primary_base, None)]
    if args.mirror_base:
        sources.append((args.mirror_base, token))
    elif token:
        sources.append((MIRROR_BASE_DEFAULT, token))

    data = url = None
    errors = []
    for base, tok in sources:
        try:
            url, data = fetch(base, args.commit, UPSTREAM_PATH, tok)
            break
        except Exception as e:  # noqa: BLE001 - report every source that failed
            errors.append("  %s : %s" % (base, e))
            data = None
    if data is None:
        sys.stderr.write("fetch failed from every source:\n" + "\n".join(errors) + "\n")
        return 2

    got = hashlib.sha256(data).hexdigest()
    if not args.no_verify and got != PIN_SHA256:
        sys.stderr.write(
            "SHA-256 mismatch for %s\n  expected %s\n  got      %s\n"
            "Upstream changed at this commit. Re-pin deliberately or use the mirror.\n"
            % (url, PIN_SHA256, got))
        return 3

    src = data.decode("utf-8", "replace")
    content = parse_u8_array(src, "ssb_patch_content")
    cmd0x15 = parse_u16_array(src, "cmd_0x15")
    if len(content) % 7:
        sys.stderr.write("patch content %d B is not a multiple of 7\n" % len(content))
        return 4
    emit_header(args.out, content, cmd0x15, url)

    # Raw sidecars so gen_assets.py can split the patch into the app asset blob
    # and the data leaves without re-parsing the C header. Both are git-ignored.
    out_dir = os.path.dirname(os.path.abspath(args.out))
    content_bin = os.path.join(out_dir, "patch_ssb_content.bin")
    cmd15_bin = os.path.join(out_dir, "patch_ssb_cmd15.bin")
    with open(content_bin, "wb") as f:
        f.write(bytes(content))
    with open(cmd15_bin, "wb") as f:
        f.write(struct.pack("<%uH" % len(cmd0x15), *cmd0x15))

    print("  patch   source : %s" % url)
    print("  patch   sha256 : %s %s" % (got, "(unverified)" if args.no_verify else "OK"))
    print("  patch   content: %d bytes (%d blocks of 7), cmd_0x15: %d block indices"
          % (len(content), len(content) // 7, len(cmd0x15)))
    print("  patch   written: %s + patch_ssb_content.bin + patch_ssb_cmd15.bin" % args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
