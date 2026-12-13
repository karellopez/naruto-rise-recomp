#!/usr/bin/env python3
# Copyright (C) 2026 karellopez
# SPDX-License-Identifier: GPL-3.0-only
# Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

# Naruto: Rise of a Ninja - the REVERSE of legacy-saves-to-main.py: copy the saves of this runtime
# (roan-xenon) into a NEW folder in the LEGACY build's layout (the legacy branch: narutorise).
#
#   main-saves-to-legacy.py <main user folder> <new legacy data folder> [--dry-run]
#     <main user folder>:       data/user beside roan-xenon (only read).
#     <new legacy data folder>: an empty or new folder; it gets user/... as the legacy build lays it out.
#                               Look at the result, back up ~/.local/share/narutorise, and only then copy
#                               the files you want into it by hand, with the legacy game closed.
#                               It refuses to write into ~/.local/share/narutorise itself.
#
# Mapping (main -> legacy):
#   content/E000000000000001/00000001/<name>/<files> -> user/B13EBABEBABEBABE/555307E5/00000001/<name>/<files>
#   <name>.thumbnail                                 -> user/B13EBABEBABEBABE/555307E5/00000001/<name>/__thumbnail.png
#   <name>.header (display name, 256 bytes)          -> user/B13EBABEBABEBABE/555307E5/Headers/00000001/<name>.header
#       rebuilt as XCONTENT_AGGREGATE_DATA (0x148 bytes): device 1, type 1, the display name, the file
#       name, xuid 0 and title id 555307E5 (as the legacy build wrote them); padding zero (the legacy
#       files carry 4 uninitialised padding bytes at +0x144 that no code reads).
#   profile/E000000000000001/settings.bin records 63E83FFF/FE/FD -> user/555307E5/profile/User/<id>
#       (the legacy build stores only title-specific settings; other records are listed, not copied)
import argparse
import hashlib
import shutil
import struct
import sys
from pathlib import Path

TITLE_ID = 0x555307E5
SAVED_GAME = "00000001"
MAIN_XUID = "E000000000000001"
LEGACY_XUID = "B13EBABEBABEBABE"
HEADER_SIZE = 0x148
NAME_SIZE = 256
FILE_SIZE = 42
LEGACY_THUMBNAIL = "__thumbnail.png"


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()[:16]


def read_settings_bin(path):
    records = {}
    if not path.exists():
        return records
    data = path.read_bytes()
    at = 0
    while at + 8 <= len(data):
        sid, size = struct.unpack_from("<II", data, at)
        if at + 8 + size > len(data):
            raise SystemExit(f"error: {path} is damaged at byte {at}")
        records[sid] = data[at + 8:at + 8 + size]
        at += 8 + size
    return records


def legacy_header(name, display):
    data = bytearray(HEADER_SIZE)
    struct.pack_into(">II", data, 0, 1, 1)                 # device id 1 (hard drive), saved game
    data[8:8 + NAME_SIZE] = display[:NAME_SIZE].ljust(NAME_SIZE, b"\0")
    raw = name.encode("ascii")[:FILE_SIZE]
    data[0x108:0x108 + len(raw)] = raw                     # file name, zero-padded; +0x132 padding 0
    struct.pack_into(">Q", data, 0x138, 0)                 # xuid 0, as the game's own headers
    struct.pack_into(">I", data, 0x140, TITLE_ID)
    return bytes(data)


def main():
    ap = argparse.ArgumentParser(description="Copy roan-xenon's saves into a new folder in the legacy layout.")
    ap.add_argument("main_user", type=Path, help="roan-xenon's user folder: data/user beside the executable (read only)")
    ap.add_argument("legacy_out", type=Path, help="a NEW or empty folder for the legacy layout")
    ap.add_argument("--xuid", default=LEGACY_XUID, help=f"legacy profile folder (default {LEGACY_XUID})")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    src = args.main_user.resolve()
    out = args.legacy_out.resolve()
    live = (Path.home() / ".local/share/narutorise").resolve()
    if out == live or live in out.parents or out in live.parents:
        raise SystemExit(f"error: refusing to write into the legacy build's live folder {live}; "
                         "write to a new folder and copy by hand after a backup")
    if out == src or src in out.parents or out in src.parents:
        raise SystemExit("error: the output must not be inside main's folder (or the reverse)")
    if out.exists() and any(out.iterdir()):
        raise SystemExit(f"error: {out} is not empty")
    saves_dir = src / "content" / MAIN_XUID / SAVED_GAME
    if not saves_dir.is_dir():
        raise SystemExit(f"error: no saves in {saves_dir}")

    user = out / "user"
    out_saves = user / args.xuid.upper() / f"{TITLE_ID:08X}" / SAVED_GAME
    out_headers = user / args.xuid.upper() / f"{TITLE_ID:08X}" / "Headers" / SAVED_GAME
    out_profile = user / f"{TITLE_ID:08X}" / "profile" / "User"

    plan = []
    for save in sorted(p for p in saves_dir.iterdir() if p.is_dir()):
        name = save.name
        try:
            name.encode("ascii")
        except UnicodeEncodeError:
            print(f"skip   {name}: not an ASCII name")
            continue
        header = saves_dir / (name + ".header")
        display = header.read_bytes()[:NAME_SIZE] if header.is_file() else name.encode("utf-16-be")
        plan.append((save, name, display))
    records = read_settings_bin(src / "profile" / MAIN_XUID / "settings.bin")
    title_specific = {sid: v for sid, v in records.items() if (sid & 0x3F00) == 0x3F00}
    others = sorted(sid for sid in records if sid not in title_specific)

    for save, name, display in plan:
        text = display.decode("utf-16-be", "replace").split("\0")[0]
        files = sorted(p for p in save.rglob("*") if p.is_file())
        print(f"save   {name} \"{text}\": " +
              ", ".join(f"{p.relative_to(save)} {p.stat().st_size} B sha {sha(p)}" for p in files))
    for sid, value in sorted(title_specific.items()):
        print(f"profile setting {sid:08X}: {len(value)} B sha {hashlib.sha256(value).hexdigest()[:16]}")
    if others:
        print("NOT copied (the legacy build keeps only title-specific settings): " +
              ", ".join(f"{sid:08X}" for sid in others))
    if args.dry_run:
        print("dry run: nothing written")
        return

    for save, name, display in plan:
        target = out_saves / name
        target.mkdir(parents=True)
        for path in sorted(save.rglob("*")):
            rel = path.relative_to(save)
            if path.is_dir():
                (target / rel).mkdir(parents=True, exist_ok=True)
            else:
                shutil.copy2(path, target / rel)
        thumb = saves_dir / (name + ".thumbnail")
        if thumb.is_file():
            shutil.copyfile(thumb, target / LEGACY_THUMBNAIL)
        out_headers.mkdir(parents=True, exist_ok=True)
        (out_headers / (name + ".header")).write_bytes(legacy_header(name, display))
    if title_specific:
        out_profile.mkdir(parents=True, exist_ok=True)
        for sid, value in title_specific.items():
            (out_profile / f"{sid:08X}").write_bytes(value)
    print(f"done: {len(plan)} saves and {len(title_specific)} profile settings into {user}")


if __name__ == "__main__":
    sys.exit(main())
