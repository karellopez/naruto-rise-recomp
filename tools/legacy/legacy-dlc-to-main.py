#!/usr/bin/env python3
# Copyright (C) 2026 karellopez
# SPDX-License-Identifier: GPL-3.0-only
# Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

# Naruto: Rise of a Ninja - copy the DLC packs installed by the LEGACY build (the legacy branch:
# narutorise, which extracts the STFS packages itself) into the user folder of this runtime (roan-xenon).
#
#   legacy-dlc-to-main.py <legacy data folder> <main user folder> [--dry-run]
#
# Legacy (packs already extracted):
#   <legacy>/user/0000000000000000/555307E5/00000002/<file name>/...            the pack's files
#   <legacy>/user/0000000000000000/555307E5/Headers/00000002/<file name>.header  XCONTENT_AGGREGATE_DATA
#       (0x148 bytes) and, when the package had license entries, its license mask (4 bytes, little-endian)
# Main (src/kernel/content.cpp):
#   <main user>/content/0000000000000000/00000002/<file name>/...               the same files
#   <main user>/content/0000000000000000/00000002/<file name>.header            the display name (the 256
#       bytes at +8 of XCONTENT_DATA: 128 big-endian UTF-16 units), then the license mask, big-endian,
#       when the legacy header has one
# The STFS packages themselves (<legacy>/dlc) are not read: only the extracted packs.
#
# It only reads the legacy folder, refuses ~/.local/share/narutorise as the destination and never
# replaces a pack main already has.
import argparse
import shutil
import struct
import sys
from pathlib import Path

TITLE = "555307E5"
SHARED = "0000000000000000"
MARKETPLACE = "00000002"
DISPLAY_NAME = slice(8, 8 + 256)
AGGREGATE_SIZE = 0x148  # XCONTENT_AGGREGATE_DATA; the legacy license mask follows it


def main():
    ap = argparse.ArgumentParser(description="Copy the legacy build's installed DLC packs into roan-xenon's "
                                             "user folder.")
    ap.add_argument("legacy", type=Path, help="legacy data folder (read only)")
    ap.add_argument("main_user", type=Path, help="roan-xenon's user folder: data/user beside the executable")
    ap.add_argument("--dry-run", action="store_true", help="only print what would be done")
    args = ap.parse_args()

    player = (Path.home() / ".local/share/narutorise").resolve()
    dest_root = args.main_user.resolve()
    if dest_root == player or player in dest_root.parents:
        sys.exit("refused: the destination is inside the legacy build's data folder")

    src_packs = args.legacy / "user" / SHARED / TITLE / MARKETPLACE
    src_headers = args.legacy / "user" / SHARED / TITLE / "Headers" / MARKETPLACE
    dest = args.main_user / "content" / SHARED / MARKETPLACE
    if not src_packs.is_dir():
        sys.exit(f"no installed packs in {src_packs}")

    copied = 0
    for pack in sorted(p for p in src_packs.iterdir() if p.is_dir()):
        header = src_headers / (pack.name + ".header")
        if not header.is_file():
            print(f"skipped {pack.name}: no header in {src_headers}")
            continue
        data = header.read_bytes()
        if len(data) < 264 or int.from_bytes(data[4:8], "big") != 2:
            print(f"skipped {pack.name}: not a marketplace content header")
            continue
        name = data[DISPLAY_NAME].decode("utf-16-be", "replace").split("\0")[0]
        main_header = data[DISPLAY_NAME]
        license_text = "no license mask"
        if len(data) >= AGGREGATE_SIZE + 4:
            (mask,) = struct.unpack_from("<I", data, AGGREGATE_SIZE)
            main_header += struct.pack(">I", mask)
            license_text = f"license {mask:08X}"
        target = dest / pack.name
        if target.exists():
            print(f"kept {pack.name} ({name}): main already has it")
            continue
        files = sorted(f for f in pack.rglob("*") if f.is_file())
        size = sum(f.stat().st_size for f in files)
        print(f"{'would copy' if args.dry_run else 'copy'} {pack.name} ({name}, {license_text}): "
              f"{len(files)} files, {size / 2**20:.1f} MB")
        if args.dry_run:
            continue
        dest.mkdir(parents=True, exist_ok=True)
        shutil.copytree(pack, target)
        (dest / (pack.name + ".header")).write_bytes(main_header)
        copied += 1
    print(f"{copied} pack(s) copied to {dest}")


if __name__ == "__main__":
    main()
