#!/bin/sh
# Copyright (C) 2026 karellopez
# SPDX-License-Identifier: GPL-3.0-only
# Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

# Builds a Linux AppImage of roan-xenon: the runtime with the game's translated code (as the build makes
# it from your game/ files), its interface files, an icon and a desktop entry. No game file goes in it:
# the player gives their own copy at the first start (README.txt).
#
#   packaging/appimage/make-appimage.sh [options] <output folder>
#
#   --version NAME        the version in the file name (NarutoRise-NewEngine-NAME-x86_64.AppImage);
#                         default: the commit's short hash
#   --shader-capture DIR  shaders the runtime saved because its cache lacked them (data/user/shader-capture):
#                         copied into game/shader-capture/ before the build, which translates them
#   --runtime FILE        the AppImage type-2 runtime (runtime-x86_64 of github.com/AppImage/type2-runtime)
#   --runtime-from FILE   the same, taken from an existing type-2 AppImage (the bytes before its image)
#   --appimagetool FILE   make the image with appimagetool instead (it brings its own runtime)
#   --build-only          only build (needs clang, cmake and ninja: the build's own tools)
#   --package-only        only package an earlier --build-only (needs mksquashfs or appimagetool)
#
# The build: scripts/recompile.sh (game/ as README.md describes it: the disc's files, and the DLC packs'
# when you have them), then the runtime in build/appimage with ROAN_PORTABLE_GLIBC=ON (CMakeLists.txt), so
# that it runs with glibc 2.34 or later. The package: build/appimage/AppDir, checked (the C library versions
# the executable asks for, the libraries it needs, no game or player file), made into the AppImage, with its
# .sha256 and CONTENTS.txt (every path in the image) beside it.
set -eu

repo_root=$(cd "$(dirname "$0")/../.." && pwd)
name=narutorise-new-engine
version=''
shader_capture=''
runtime=''
runtime_from=''
appimagetool=''
build=1
package=1
output=''

fail()
{
    echo "error: $1" >&2
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        --version) version=$2; shift 2 ;;
        --shader-capture) shader_capture=$2; shift 2 ;;
        --runtime) runtime=$2; shift 2 ;;
        --runtime-from) runtime_from=$2; shift 2 ;;
        --appimagetool) appimagetool=$2; shift 2 ;;
        --build-only) package=0; shift ;;
        --package-only) build=0; shift ;;
        -*) fail "unknown option $1" ;;
        *) [ -z "$output" ] || fail 'one output folder only'; output=$1; shift ;;
    esac
done

build_dir="$repo_root/build/appimage"
exe="$build_dir/roan-xenon"

if [ "$build" -eq 1 ]; then
    if [ -n "$shader_capture" ]; then
        [ -d "$shader_capture" ] || fail "$shader_capture is not a folder"
        mkdir -p "$repo_root/game/shader-capture"
        for shader in "$shader_capture"/*.bin; do
            [ -f "$shader" ] || continue
            target="$repo_root/game/shader-capture/$(basename "$shader")"
            if [ -f "$target" ]; then
                cmp -s "$shader" "$target" || fail "$target differs from $shader"
            else
                cp "$shader" "$target"
            fi
        done
        echo "captured shaders: $(ls "$repo_root/game/shader-capture" | grep -c '\.bin$') in game/shader-capture"
    fi
    "$repo_root/scripts/recompile.sh" || fail 'scripts/recompile.sh failed'
    if [ ! -f "$build_dir/CMakeCache.txt" ]; then
        cmake -S "$repo_root" -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang \
            -DCMAKE_CXX_COMPILER=clang++ -DROAN_PORTABLE_GLIBC=ON || fail 'CMake configuration failed'
    fi
    grep -q '^ROAN_PORTABLE_GLIBC:BOOL=ON' "$build_dir/CMakeCache.txt" || fail "$build_dir is not configured with ROAN_PORTABLE_GLIBC=ON"
    cmake --build "$build_dir" --target roan-xenon || fail 'build failed'
    echo "built $exe"
fi
[ "$package" -eq 1 ] || exit 0

[ -n "$output" ] || fail 'no output folder given'
[ -f "$exe" ] || fail "$exe not found: build first"
for tool in objdump readelf strip; do
    command -v "$tool" >/dev/null 2>&1 || fail "$tool not found (binutils)"
done
if [ -z "$appimagetool" ]; then
    command -v mksquashfs >/dev/null 2>&1 || fail 'mksquashfs not found (squashfs-tools), and no --appimagetool'
    [ -n "$runtime" ] || [ -n "$runtime_from" ] || fail 'give --runtime, --runtime-from or --appimagetool'
fi
if [ -z "$version" ]; then
    version=$(git -C "$repo_root" rev-parse --short HEAD 2>/dev/null) || version=local
fi
mkdir -p "$output"
output=$(cd "$output" && pwd)
image="$output/NarutoRise-NewEngine-$version-x86_64.AppImage"
[ ! -e "$image" ] || fail "$image already exists"

# The executable's checks: no C library version newer than 2.34, no C++ library, nothing to bundle, nothing of
# the C library exported.
max_glibc=$(objdump -T "$exe" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -t. -k1,1n -k2,2n | tail -n 1)
newer=$(objdump -T "$exe" | grep -E 'GLIBC_2\.(3[5-9]|[4-9][0-9])' || true)
[ -z "$newer" ] || { echo "$newer" >&2; fail "the executable asks for glibc newer than 2.34: build with ROAN_PORTABLE_GLIBC=ON"; }
needed=$(readelf -d "$exe" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | tr '\n' ' ')
for library in $needed; do
    case "$library" in
        libc.so.6|libm.so.6|libgcc_s.so.1|ld-linux-x86-64.so.2) ;;
        *) fail "the executable needs $library, which is not part of every system" ;;
    esac
done
# It exports only the recompiled functions (for the crash report): a C library function defined in it and
# exported would stand in for the system's in every library the process loads.
exported=$(readelf --dyn-syms -W "$exe" | awk 'NR > 3 && $7 != "UND" && $8 != "" {print $8}' | grep -vE '^(__imp__)?sub_' || true)
[ -z "$exported" ] || { echo "$exported" >&2; fail 'the executable exports functions besides the recompiled ones'; }
echo "executable: glibc $max_glibc or later; needs $needed"

appdir="$build_dir/AppDir"
payload="$appdir/usr/lib/$name"
docs="$appdir/usr/share/doc/$name"
rm -rf "$appdir"
mkdir -p "$payload/data" "$docs/licenses" "$appdir/usr/share/applications" "$appdir/usr/share/icons/hicolor/scalable/apps"
# Debug information out (the dynamic symbols that name the recompiled functions in a crash report stay).
strip --strip-debug "$exe" -o "$payload/roan-xenon"
chmod 755 "$payload/roan-xenon"
cp -R "$repo_root/data/ui" "$payload/data/ui"
cp "$repo_root/packaging/appimage/AppRun" "$appdir/AppRun"
chmod 755 "$appdir/AppRun"
cp "$repo_root/packaging/appimage/$name.desktop" "$appdir/$name.desktop"
cp "$repo_root/packaging/appimage/$name.desktop" "$appdir/usr/share/applications/$name.desktop"
cp "$repo_root/packaging/appimage/$name.svg" "$appdir/$name.svg"
cp "$repo_root/packaging/appimage/$name.svg" "$appdir/usr/share/icons/hicolor/scalable/apps/$name.svg"
if command -v rsvg-convert >/dev/null 2>&1; then
    rsvg-convert -w 256 -h 256 "$repo_root/packaging/appimage/$name.svg" -o "$appdir/.DirIcon"
else
    cp "$repo_root/packaging/appimage/$name.svg" "$appdir/.DirIcon"
fi
cp "$repo_root/LICENSE" "$docs/LICENSE"
cp "$repo_root/packaging/appimage/README.txt" "$docs/README.txt"
# The licenses of the code built into the executable.
license()
{
    for file in "$repo_root/$2"; do
        [ -f "$file" ] && { cp "$file" "$docs/licenses/$1"; return; }
    done
    fail "license file $2 not found"
}
license SDL.txt 'thirdparty/SDL/LICENSE.txt'
license RmlUi.txt 'thirdparty/RmlUi/LICENSE.txt'
license FreeType.txt 'thirdparty/freetype/LICENSE.TXT'
license FreeType-FTL.txt 'thirdparty/freetype/docs/FTL.TXT'
license FFmpeg.md 'thirdparty/ffmpeg/LICENSE.md'
license FFmpeg-LGPL-2.1.txt 'thirdparty/ffmpeg/COPYING.LGPLv2.1'
license plume.txt 'thirdparty/plume/LICENSE'
license zlib.txt 'thirdparty/zlib/LICENSE'
license XenonRecomp.md 'tools/XenonRecomp/LICENSE.md'
license XenosRecomp.md 'tools/XenosRecomp/LICENSE.md'
# The recompilers' libraries that go into the executable (XenonUtils, the shader cache's): the first license
# file of each (a library without one has its license in its sources' headers).
for third in "$repo_root"/tools/XenonRecomp/thirdparty/* "$repo_root"/tools/XenosRecomp/thirdparty/*; do
    [ -d "$third" ] || continue
    file=$(find "$third" -maxdepth 2 -type f \( -iname 'licen[cs]e*' -o -iname 'unlicense*' -o -iname 'copying*' \) |
        LC_ALL=C sort | head -n 1)
    [ -z "$file" ] || cp "$file" "$docs/licenses/$(basename "$third")-$(basename "$file")"
done
commit=$(git -C "$repo_root" rev-parse HEAD 2>/dev/null || echo unknown)
dirty=$(git -C "$repo_root" status --porcelain --ignore-submodules=all 2>/dev/null | grep -c . || true)
{
    echo "Naruto: Rise of a Ninja recomp (new engine), AppImage $version"
    echo "commit: $commit$([ "$dirty" = 0 ] || echo " (with $dirty uncommitted changes)")"
    echo "built: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "roan-xenon sha256: $(sha256sum "$payload/roan-xenon" | cut -d' ' -f1)"
    echo "glibc: $max_glibc or later"
    echo "shader cache: $(grep -o 'g_shaderCacheEntryCount = [0-9]*' "$repo_root/build/shaders/shader_cache.cpp" | sed 's/.* = //') shaders"
    echo "AI2C revisions translated in: disc$(for r in 1 2 3; do [ -d "$repo_root/build/ppc_ai2c$r" ] && printf ' @%s' "$r"; done)"
} > "$docs/build-info.txt"

# Nothing of a game or of a player in the image: no disc file, DLC or shader database, no save, profile,
# setting, cache or log.
bad=$(cd "$appdir" && find . \( -iname '*.iso' -o -iname '*.xex' -o -iname '*.dll' -o -iname '*.sdb' -o -iname '*.bin' \
    -o -iname '*.zar' -o -iname '*.sra' -o -iname '*.bf' -o -iname '*.ninjasave' -o -iname '*.header' \
    -o -iname 'settings.toml' -o -iname '*.log' -o -iname 'settings.bin' -o -name 'user' -o -name 'content' \
    -o -name 'profile' -o -name 'cache' -o -name 'shader-capture' -o -name 'logs' \) -print)
[ -z "$bad" ] || { echo "$bad" >&2; fail 'game or player files in the AppDir'; }

if [ -n "$appimagetool" ]; then
    ARCH=x86_64 "$appimagetool" --no-appstream "$appdir" "$image" || fail 'appimagetool failed'
else
    work="$build_dir/appimage-work"
    rm -rf "$work"
    mkdir -p "$work"
    if [ -n "$runtime_from" ]; then
        # A type-2 AppImage is the runtime's ELF file, then the image: it starts where the ELF's section
        # headers end. appimagetool writes the image's MD5 into the runtime's .digest_md5: zeroed.
        header=$(od -An -tu8 -j 40 -N 8 "$runtime_from" | tr -d ' ')
        entry=$(od -An -tu2 -j 58 -N 2 "$runtime_from" | tr -d ' ')
        count=$(od -An -tu2 -j 60 -N 2 "$runtime_from" | tr -d ' ')
        size=$((header + entry * count))
        head -c "$size" "$runtime_from" > "$work/runtime"
        digest=$(readelf -S -W "$work/runtime" | sed -n 's/.*\.digest_md5 *PROGBITS *[0-9a-f]* \([0-9a-f]*\) \([0-9a-f]*\).*/\1 \2/p')
        if [ -n "$digest" ]; then
            set -- $digest
            dd if=/dev/zero of="$work/runtime" bs=1 seek=$((0x$1)) count=$((0x$2)) conv=notrunc 2>/dev/null
        fi
        runtime="$work/runtime"
    fi
    [ -f "$runtime" ] || fail "$runtime not found"
    echo "runtime: $(sha256sum "$runtime" | cut -d' ' -f1) ($(stat -c %s "$runtime") bytes)"
    mksquashfs "$appdir" "$work/image.squashfs" -root-owned -noappend -comp zstd -mkfs-time 0 -quiet ||
        fail 'mksquashfs failed'
    cat "$runtime" "$work/image.squashfs" > "$image"
    rm -rf "$work"
fi
chmod 755 "$image"
(cd "$output" && sha256sum "$(basename "$image")" > "$(basename "$image").sha256")
(cd "$appdir" && find . -mindepth 1 | sed 's|^\./||' | LC_ALL=C sort) > "$output/CONTENTS.txt"
echo "made $image ($(stat -c %s "$image") bytes)"
cat "$image.sha256"
