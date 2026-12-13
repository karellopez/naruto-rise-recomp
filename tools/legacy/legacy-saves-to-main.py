#!/usr/bin/env python3
# Copyright (C) 2026 karellopez
# SPDX-License-Identifier: GPL-3.0-only
# Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

# Naruto: Rise of a Ninja - copy the saves of the LEGACY build (the legacy branch: narutorise, ReXGlue
# SDK) into the user folder of this runtime (roan-xenon). The reverse is main-saves-to-legacy.py.
#
#   legacy-saves-to-main.py <legacy data folder> <main user folder> [--dry-run]
#     <legacy data folder>: the legacy build's data folder (on Linux ~/.local/share/narutorise, or a
#                           copy of it); its user/ folder also works. It is only READ: nothing is ever
#                           written there.
#     <main user folder>:   data/user beside roan-xenon (settings.toml lives there).
#
# What is copied, and how (legacy -> main):
#   saves     user/<xuid>/555307E5/00000001/<name>/<files>      -> content/E000000000000001/00000001/<name>/<files>
#             (Save.dat byte for byte; a legacy __thumbnail.png  -> <name>.thumbnail beside the folder)
#   headers   user/<xuid>/555307E5/Headers/00000001/<name>.header (XCONTENT_AGGREGATE_DATA, 0x148 bytes:
#             device 1, type 1, display name WCHAR[128] BE at +8, file name CHAR[42] at +0x108,
#             xuid u64 BE at +0x138, title id u32 BE at +0x140)
#                                                              -> content/E000000000000001/00000001/<name>.header
#             (main keeps only the display name: the 256 bytes of +8..+0x108, as they are)
#   profile   user/555307E5/profile/User/63E83FFF, 63E83FFE, 63E83FFD (raw payloads of the title-specific
#             profile settings XPROFILE_TITLE_SPECIFIC1..3)    -> profile/E000000000000001/settings.bin
#             (records {u32 id, u32 size} little-endian + the payload, sorted by id; other records kept)
# Not copied (main has no place for them):
#   - achievements (user/achievements/555307E5.toml): main does not implement achievements.
#   - DLC packs (user/0000000000000000/555307E5/00000002/...): see legacy-dlc-to-main.py.
#   - the legacy profile's XUID (the SDK's B13EBABEBABEBABE): main's one profile is E000000000000001; the saves do not
#     contain the XUID (checked), and main answers "you are the creator" for every save.
#   - the legacy header's xuid / title id / 4 padding bytes (main does not store them).
import argparse
import hashlib
import os
import shutil
import struct
import sys
from pathlib import Path

TITLE_ID = "555307E5"
SAVED_GAME = "00000001"
MAIN_XUID = "E000000000000001"
HEADER_SIZE = 0x148
NAME_OFFSET, NAME_SIZE = 8, 256
FILE_OFFSET, FILE_SIZE = 0x108, 42
TITLE_SPECIFIC = (0x63E83FFF, 0x63E83FFE, 0x63E83FFD)
LEGACY_THUMBNAIL = "__thumbnail.png"


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()[:16]


def max_size(setting_id):
    return (setting_id >> 16) & 0xFFF


def is_valid_main_name(name):
    # main lists only printable-ASCII folder names shorter than the 42-byte file name field.
    return 0 < len(name) < FILE_SIZE and all(0x20 <= ord(c) <= 0x7E for c in name) and \
        not any(c in name for c in '\\/:*?"<>|') and name not in (".", "..")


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


def write_settings_bin(path, records):
    out = bytearray()
    for sid in sorted(records):
        out += struct.pack("<II", sid, len(records[sid])) + records[sid]
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(out)
    os.replace(tmp, path)


def find_legacy_user(source):
    source = source.resolve()
    if (source / "user").is_dir():
        return source / "user"
    if source.name == "user" and source.is_dir():
        return source
    raise SystemExit(f"error: no legacy user/ folder in {source}")


def legacy_profiles(user):
    # Profile folders (16 hex digits) that hold saved games of this title. 0000000000000000 is the DLC.
    found = []
    for entry in sorted(user.iterdir()):
        if len(entry.name) == 16 and entry.name != "0" * 16 and (entry / TITLE_ID / SAVED_GAME).is_dir():
            found.append(entry)
    return found


def main():
    ap = argparse.ArgumentParser(description="Copy the legacy build's saves into roan-xenon's user folder.")
    ap.add_argument("legacy", type=Path, help="legacy data folder (read only)")
    ap.add_argument("main_user", type=Path, help="roan-xenon's user folder: data/user beside the executable")
    ap.add_argument("--xuid", help="legacy profile folder to take, if there are several")
    ap.add_argument("--dry-run", action="store_true", help="only print what would be done")
    args = ap.parse_args()

    user = find_legacy_user(args.legacy)
    dest = args.main_user.resolve()
    if dest == user or user in dest.parents or dest in user.parents:
        raise SystemExit("error: the main folder must not be inside the legacy folder (or the reverse)")
    if not dest.is_dir():
        raise SystemExit(f"error: {dest} does not exist (expected data/user beside roan-xenon)")

    profiles = legacy_profiles(user)
    if args.xuid:
        profiles = [p for p in profiles if p.name.upper() == args.xuid.upper()]
    if len(profiles) != 1:
        raise SystemExit(f"error: expected one legacy profile with saves, found {[p.name for p in profiles]}; "
                         "use --xuid")
    profile = profiles[0]
    saves_dir = profile / TITLE_ID / SAVED_GAME
    headers_dir = profile / TITLE_ID / "Headers" / SAVED_GAME
    out_saves = dest / "content" / MAIN_XUID / SAVED_GAME
    out_profile = dest / "profile" / MAIN_XUID / "settings.bin"

    # Plan everything first, then write: nothing is half-done on an error.
    plan = []
    for save in sorted(p for p in saves_dir.iterdir() if p.is_dir()):
        name = save.name
        if not is_valid_main_name(name):
            print(f"skip   {name}: main cannot list this folder name")
            continue
        header = headers_dir / (name + ".header")
        if header.is_file():
            data = header.read_bytes()
            if len(data) < HEADER_SIZE:
                raise SystemExit(f"error: {header} is {len(data)} bytes, expected {HEADER_SIZE}")
            device, ctype = struct.unpack_from(">II", data, 0)
            fname = data[FILE_OFFSET:FILE_OFFSET + FILE_SIZE].split(b"\0")[0].decode("ascii", "replace")
            if device != 1 or ctype != 1 or fname.lower() != name.lower():
                raise SystemExit(f"error: {header}: device {device}, type {ctype}, file '{fname}' do not match")
            display = data[NAME_OFFSET:NAME_OFFSET + NAME_SIZE]
        else:
            # Legacy lists a save without a header under its folder name: main gets the same name.
            display = name.encode("utf-16-be")[:NAME_SIZE].ljust(NAME_SIZE, b"\0")
        target = out_saves / name
        clash = [p for p in (target, target.with_name(name + ".header"), target.with_name(name + ".thumbnail"))
                 if p.exists()]
        if clash:
            raise SystemExit(f"error: {clash[0]} already exists; move main's saves away first (nothing written)")
        plan.append((save, target, display))

    settings = {}
    profile_dir = user / TITLE_ID / "profile" / "User"
    for sid in TITLE_SPECIFIC:
        path = profile_dir / f"{sid:08X}"
        if path.is_file():
            value = path.read_bytes()
            if len(value) > max_size(sid):
                raise SystemExit(f"error: {path} is {len(value)} bytes, more than the setting's {max_size(sid)}")
            settings[sid] = value

    for save, target, display in plan:
        name_text = display.decode("utf-16-be", "replace").split("\0")[0]
        files = sorted(p for p in save.rglob("*") if p.is_file())
        print(f"save   {save.name} \"{name_text}\": " +
              ", ".join(f"{p.relative_to(save)} {p.stat().st_size} B sha {sha(p)}" for p in files))
    for sid, value in settings.items():
        print(f"profile setting {sid:08X}: {len(value)} B sha {hashlib.sha256(value).hexdigest()[:16]}")
    ach = user / "achievements" / f"{TITLE_ID}.toml"
    if ach.is_file():
        unlocked = [line.strip()[len("[unlocked."):-1] for line in ach.read_text().splitlines()
                    if line.strip().startswith("[unlocked.")]
        print(f"NOT copied: achievements {', '.join(unlocked) or '(none)'} (main has no achievements)")
    if (user / ("0" * 16) / TITLE_ID / "00000002").is_dir():
        print("NOT copied: DLC packages (main does not support DLC)")
    if args.dry_run:
        print("dry run: nothing written")
        return

    for save, target, display in plan:
        target.mkdir(parents=True)
        for path in sorted(save.rglob("*")):
            rel = path.relative_to(save)
            if path.is_dir():
                (target / rel).mkdir(parents=True, exist_ok=True)
            elif rel.as_posix() == LEGACY_THUMBNAIL:
                shutil.copyfile(path, target.with_name(save.name + ".thumbnail"))
            else:
                shutil.copy2(path, target / rel)
        target.with_name(save.name + ".header").write_bytes(display)
        for path in save.rglob("*"):
            rel = path.relative_to(save)
            if path.is_file() and rel.as_posix() != LEGACY_THUMBNAIL and sha(path) != sha(target / rel):
                raise SystemExit(f"error: {target / rel} differs from its source after the copy")
    if settings:
        out_profile.parent.mkdir(parents=True, exist_ok=True)
        records = read_settings_bin(out_profile)
        records.update(settings)
        write_settings_bin(out_profile, records)
    print(f"done: {len(plan)} saves into {out_saves}" + (f", {len(settings)} profile settings into {out_profile}"
                                                         if settings else ""))


if __name__ == "__main__":
    sys.exit(main())
