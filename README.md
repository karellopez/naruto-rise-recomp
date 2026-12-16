> [!TIP]
> Looking for Naruto: The Broken Bond? Click [here](https://github.com/jorjbarbosa/broken-bond-recomp/releases/latest)

> [!IMPORTANT]
> This is the port rebuilt on [XenonRecomp](https://github.com/hedge-dev/XenonRecomp). It has no release yet.
> To play now, download the [latest release](https://github.com/jorjbarbosa/naruto-rise-recomp/releases/latest)
> of the previous port, built on ReXGlue.

<h1 align="center">Naruto: Rise of a Ninja — Recomp</h1>

<p align="center">
  A static recompilation of the Xbox 360 game for PC<br>
  <strong>Direct3D 12 and Vulkan • Internal resolution up to 4320p • Ultrawide up to 32:9 • 60 FPS and beyond</strong>
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#building">Building</a> ·
  <a href="#running">Running</a> ·
  <a href="#settings">Settings</a> ·
  <a href="#status">Status</a> ·
  <a href="#support">Support</a>
</p>

<p align="center">
  <a href="https://github.com/jorjbarbosa/naruto-rise-recomp/stargazers"><img src="https://img.shields.io/github/stars/jorjbarbosa/naruto-rise-recomp" alt="Stars"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/jorjbarbosa/naruto-rise-recomp" alt="License"></a>
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20(experimental)-blue" alt="Platforms">
  <a href="https://buymeacoffee.com/jorjbarbosa"><img src="https://img.shields.io/badge/Buy%20Me%20a%20Coffee-support-FFDD00?logo=buymeacoffee&logoColor=black" alt="Buy Me a Coffee"></a>
</p>

> [!WARNING]
> This port is a work in progress and is only built from source for now. Expect bugs, crashes and
> visual issues, keep a backup of your saves, and report problems on the
> [Issues page](https://github.com/jorjbarbosa/naruto-rise-recomp/issues).

## About

A PC port of **Naruto: Rise of a Ninja** (Ubisoft Montreal, Xbox 360). [XenonRecomp](https://github.com/hedge-dev/XenonRecomp)
translates the game's PowerPC code (`default.xex` and `AI2C.dll`) into C++, which is compiled for x64 and
runs on a runtime written for this game: memory, kernel and XAM services, files, audio with an XMA decoder,
input, and a renderer. The renderer draws the game's Direct3D calls with Direct3D 12 or Vulkan, through
[Plume](https://github.com/renderbag/plume); [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) translates
the game's shaders when the port is built.

The repository contains no game code or data. The translation is made from your own copy of the game, and
the game's files are read from it at run time.

This code base replaces the previous port, built on the ReXGlue SDK (v0.4.2-beta and earlier), whose
releases stay available until this one has its own.

> [!NOTE]
> AI tools are used to assist the development of this project. The project's direction, technical
> decisions, and testing are the maintainer's, who reviews every change before it is published.

## Features

**Graphics**

- **Direct3D 12** (default on Windows) or **Vulkan** (`ROAN_GPU_API=vulkan`, and the only one on Linux).
- **Aspect ratio**: **auto**, the window's own shape from 4:3 to 32:9, or a fixed **16:9**, **16:10**, **21:9** or
  **32:9**, centred with bars where the window's shape differs. **21:9** is the shape of the screens sold as
  21:9, which are not all alike: that of the chosen resolution (2560×1080 and 5120×2160 are 64:27, 2.37;
  1720×720 and 3440×1440 43:18, 2.39; 3840×1600 12:5, 2.40); with the resolution on **auto**, the screen's own
  shape on a screen 2.33 to 2.40 times as wide as high, and 64:27 on another. Wider than 16:9 (ultrawide, up to
  32:9), the camera is widened and the picture shows more on the sides; taller (16:10 on the Steam Deck, down to
  4:3), it shows more above and below at the same width (Vert+), with the full-screen effects over the whole
  picture and the HUD against the top and bottom edges. Nothing is stretched: the menus, dialogues, videos, HUD
  and effects keep their proportions, only plain fills (fades, black stripes) spread over the picture; the title,
  the menus and the loading screens fill the picture as the previous port's do: their own art around the 16:9
  stage, their backgrounds enlarged alike on both axes to cover it, some pieces moved to its edges.
- **Resolution**: the size the game is drawn at, or **auto**: the size the picture is shown at in the window.
  The port menu lists the usual resolutions of the chosen aspect ratio: 16:9 1280×720, 1600×900, 1920×1080,
  2560×1440, 3840×2160; 16:10 1280×800, 1440×900, 1680×1050, 1920×1200, 2560×1600; 21:9 the ultrawide screens'
  1720×720, 2560×1080, 3440×1440, 3840×1600, 5120×2160, each drawn in its own shape; 32:9 2560×720, 3840×1080,
  5120×1440, 7680×2160 (the "dual 4K" screens). With **auto** it lists those of the screen's shape, or for
  another shape the size the picture is shown at and the same shape at 720, 1080, 1440 and 2160 lines. Changing
  the aspect ratio moves the resolution to the size of the new shape with the nearest height. The settings file
  keeps the height (any from 360 to 4320); the width follows the shape. At 21:9 each height of the list is one
  size (1440 is 3440×1440), and another height takes the shape of **auto**. The picture is reduced to the window
  by area averaging.
- **Anti-aliasing**: the game's own 2× and 4× MSAA, or off, 2×, 4× or 8× in its place; **transparency
  anti-aliasing** for the cut-out edges of leaves, grass and hair.
- **Anisotropic filtering** up to 16× on the game's textures.
- **Interface edges at the internal resolution**: the menus' vector shapes are drawn at the rendering size.
- **Image fit** (in the settings file only): aspect, stretch, or integer scaling.
- **Frame rate**: the game's own, the monitor's refresh rate, or any rate from 31 to 240 FPS. The game's logic
  keeps its original step (30 per second in the open world, 60 in fights); the frames in between are drawn by
  interpolating objects, poses and the camera, so game speed and timing stay those of the console. The title,
  the menus and the loading screens run at that rate too, their animations at their own speed.
- **Windowed or borderless**, switched with `Alt+Enter`; the window's size and place are kept.

**Port menu**

- Opened with `Escape`, the controller's **Guide** button, or from the game's own **Options**. The game is
  paused while it is open.
- Pages **GAME**, **VIDEO**, **AUDIO** and **CONTROLS**; changes apply while playing, except the graphics card
  and the game language, which apply at the next start.
- Keyboard bindings: one or two keys per controller input, rebound in the CONTROLS page.

**Game and system**

- **Game language**: English, French (text, voices and videos), Spanish, Italian and German (text).
- **Intro videos**: the logo videos at the start (Ubisoft, then the copyright notice with the Bink and Dolby
  logos) are skipped by default, the game going straight to its title; they can be shown again.
- **Game files** from the extracted folder, the path to its `default.xex`, the Xbox 360 disc image (read in
  place), or a ZArchive (`.zar`).
- **Saves** kept beside the executable, in `data/user/`.
- **Audio**: master volume, output device, and mute while the window is in the background.

## Requirements

- **Windows x64** with a GPU and driver that support Direct3D 12 or Vulkan.
- **Linux x86-64** (experimental, see [Status](#status)) with a Vulkan driver and **Linux 6.7 or newer**.
- Your own copy of the Xbox 360 game: its disc image, or the extracted files with `default.xex`,
  `AI2C.dll` and `xeshader.sdb`.
- A controller is recommended; the keyboard works with the default bindings below.

## Building

### Windows

- Visual Studio 2022 (or its Build Tools) with **C++ Clang tools for Windows** (clang-cl 19), CMake and Ninja.
  The scripts load the developer environment themselves.
- Git, with the submodules.

```powershell
git clone --recursive https://github.com/jorjbarbosa/naruto-rise-recomp.git
cd naruto-rise-recomp
# Put the extracted game files in game/ (default.xex, AI2C.dll, xeshader.sdb and the rest).
.\scripts\recompile.ps1   # applies patches/, builds the recompilers, translates the game into build/ppc and build/shaders
.\scripts\build.ps1       # builds build/runtime/roan-xenon.exe
```

`recompile.ps1` needs the extracted `default.xex`, `AI2C.dll` and `xeshader.sdb` in `game/`, and fails on any
warning from the recompilers. Run it again after a change to `config/` or `patches/`; a change under `src/`
only needs `build.ps1`. The first build compiles the whole generated code and takes a few minutes.

### Linux

The same steps with the shell scripts, using the system's clang, CMake and Ninja:

```sh
./patches/apply.sh
./scripts/recompile.sh
./scripts/build.sh        # builds build/runtime/roan-xenon
```

The executable asks for the C and C++ libraries of the system it is built on. Configured with
`-DROAN_PORTABLE_GLIBC=ON`, it also runs on older systems, down to glibc 2.34 (Ubuntu 22.04, Debian 12, Fedora
35, RHEL 9): libstdc++ is linked in, a library nothing calls is left out, and `src/host/posix/glibc_compat.cpp`
stands in for the C library functions the build's headers ask for in a version newer than 2.34 (the same
results; it calls their older versions).

### AppImage (Linux)

`packaging/appimage/make-appimage.sh` builds a Linux AppImage: the runtime (built in `build/appimage` with
`ROAN_PORTABLE_GLIBC=ON`, after `recompile.sh`), its interface files, an icon, a desktop entry and the licenses.
Nothing of the game goes in it: the player gives their own copy at the first start (the picker above), and the
data goes to the AppImage's [data folder](#running).

```sh
# game/ as above (the DLC packs' files too, if you have them)
packaging/appimage/make-appimage.sh --build-only                  # with clang, CMake and Ninja
packaging/appimage/make-appimage.sh --package-only --runtime runtime-x86_64 --version <name> <output folder>
```

`--shader-capture <folder>` first copies the shaders the runtime saved because its cache lacked them
(`shader-capture/` of a data folder) into `game/shader-capture/`, so the build translates them. The image is
made with `mksquashfs` and the AppImage type-2 runtime (`--runtime`, the `runtime-x86_64` of
[type2-runtime](https://github.com/AppImage/type2-runtime), or `--runtime-from` an existing type-2 AppImage), or
with `--appimagetool`. The script checks the executable (no glibc version newer than 2.34, no library beyond
libc, libm and libgcc_s) and that the image holds no game or player file, and writes the AppImage's `.sha256`
and `CONTENTS.txt` (every path in it) beside it. `packaging/appimage/README.txt` is the players' guide inside the
image.

## Running

```powershell
.\build\runtime\roan-xenon.exe [game]
```

`game` is the game folder, its `default.xex`, the disc image or a ZArchive. Without it, the runtime takes, in
this order: the game picked at an earlier start (`game.path` in `settings.toml`); the `game/` folder of the
repository (run from an AppImage: a disc image or game folder beside the AppImage, when there is exactly one);
else the **picker**, a window of its own that lists the copies of the game it finds in the usual places (the home
folder and its `Games`, `Downloads`, `Desktop`, `Documents`, `ROMs` and `Emulation/roms/xbox360` folders, and the
drives under `/run/media`, `/media` and `/mnt`; a copy is the game when its `default.xex` has the game's title ID)
and keeps the one chosen in `game.path` for the next start. It works with a controller (A to choose, B to quit),
the keyboard, the mouse or a touch screen, and needs no dialog program, so it also shows in Steam's Game Mode.
When it finds nothing it says where to put the game. `ROAN_PICK=<n>[@<seconds>]` makes it choose the n-th entry
by itself (default after 3 s; `0` quits), for scripted tests.

**Data folder.** Built from source, the runtime writes beside the executable: `data/user/` (`settings.toml`, the
saves and the profile, `shader-capture/`), `cache/` (the pipeline cache) and `diagnostics/`; the log goes to the
terminal. Run from an AppImage, whose folder is read-only, it writes to one data folder holding `user/`, `cache/`,
`diagnostics/` and `logs/` (the log of each start, besides the terminal; the last 10 are kept):

- `data/` beside the AppImage file, when that folder exists (portable: make it to keep everything beside the
  AppImage; a `data/` folder of the legacy build, which holds its `narutorise.toml`, is not taken);
- otherwise `$XDG_DATA_HOME/narutorise-new-engine`, by default `~/.local/share/narutorise-new-engine`. The legacy
  build's `~/.local/share/narutorise` is never used: the two keep separate saves.

The runtime counts as run from an AppImage when the AppImage's runtime set `APPIMAGE` and `APPDIR` and the
executable lies inside `APPDIR`.

| Action | Keyboard | Controller |
| --- | --- | --- |
| Port menu | `Escape` | Guide |
| Windowed / borderless | `Alt+Enter` | |
| A, B, X, Y | `Space`, `Left Shift`, `F`, `R` | |
| Start, Back | `Enter`, `Backspace` | |
| LB, RB, LT, RT | `Q`, `E`, `Z`, `C` | |
| Left stick, right stick | `W` `A` `S` `D`, `I` `J` `K` `L` | |
| Stick clicks (LS, RS) | `Tab`, `O` | |
| D-pad | Arrow keys | |

## Settings

The port's settings live in `data/user/settings.toml` (from an AppImage, `user/settings.toml` of its
[data folder](#running)), written with comments on its first run. Most are also
in the port menu. An environment variable overrides a setting for one run without writing it to the file.

| Setting | Variable | Values (default first) |
| --- | --- | --- |
| `video.aspect_ratio` | `ROAN_ASPECT_RATIO` | `auto`, `16:9`, `16:10`, `21:9`, `32:9` |
| `video.resolution` | `ROAN_RESOLUTION` | `"auto"`, or the picture's height in pixels, `360` to `4320` |
| `video.msaa` | `ROAN_MSAA` | `"game"`, `1` (off), `2`, `4`, `8` |
| `video.anisotropy` | `ROAN_ANISOTROPY` | `"game"`, `1` (off), `2`, `4`, `8`, `16` |
| `video.transparency_aa` | `ROAN_TRANSPARENCY_AA` | `false`, `true` |
| `video.image_fit` | `ROAN_IMAGE_FIT` | `aspect`, `stretch`, `integer` (not in the port menu) |
| `video.display_gamma` | `ROAN_DISPLAY_GAMMA` | `tv`, `srgb` (applies at the next start) |
| `video.frame_rate` | `ROAN_FRAME_RATE` | `"game"`, `"display"`, `31` to `240` |
| `video.vsync` | `ROAN_VSYNC` | `true`, `false` |
| `video.adapter` | `ROAN_ADAPTER` | `""` (the default card), or a card's name as the log shows it |
| `window.mode` | | `windowed`, `borderless` |
| `audio.volume` | | `100`, down to `0` |
| `audio.device` | | `""` (the system's default), or a device's name as the log shows it |
| `audio.mute_in_background` | | `false`, `true` |
| `gamepad.dead_zone` | | `0` to `50` percent |
| `game.language` | `ROAN_LANGUAGE` | `english`, `french`, `spanish`, `italian`, `german` |
| `game.intro_videos` | `ROAN_INTRO_VIDEOS` | `skip`, `show` (applies at the next start) |
| `game.dlc_full_license` | `ROAN_DLC_FULL_LICENSE` | `false`, `true`: report every installed DLC pack as fully licensed (see [DLC packs](#dlc-packs)) |
| `game.path` | | `""`, or the game picked at an earlier start (see [Running](#running); the command line comes first) |
| `keyboard.*` | | one or two SDL key names per controller input |

`video.aspect_ratio` and `video.resolution` replace the settings `video.ultrawide`, `video.fill_taller` and
`video.resolution_scale` of earlier versions. A settings file of an earlier version is read once: the two new
settings are chosen for the window the game starts in so that it shows the same picture as before (with both
fills on, `auto`; with the picture kept at 16:9, `16:9`; the scale times the title's 720 lines times the
picture's stretch, `800` for a scale of 1 at 16:10), and the file is written without the old keys.

`video.display_gamma` is the display the game is told it shows on, which its gamma ramp is made for, as on the
console: `tv` (an HDTV, BT.709) gives the contrast and dark shades the game was made with; `srgb` (a computer
monitor) leaves the ramp as the game sets it, a lighter picture with paler darks.

For development, `ROAN_GPU_API` (`d3d12`, `vulkan`, `none`), `ROAN_GPU_DEBUG=1` (the D3D12 debug layer or the
Vulkan validation layer) and `ROAN_TRACE=1` (kernel call tracing) are read from the environment only.
`ROAN_PERF_UNTILE=0` reads the levels of the game's textures block by block, as before the faster reading in
runs (for comparisons). `ROAN_PERF_LISTS=0` keeps four command lists in place of eight, so the GPU thread
waits for the GPU to finish a frame before it records the next, as before (for comparisons).
`ROAN_PERF_KEEP=0` draws the title's depth-only draws and its draws without depth and stencil in a framebuffer of
their own targets, as before; by default they stay in the last draw's framebuffer, writing nothing to its other
target (for comparisons).
`ROAN_PERF_FLUSH=0` submits the recorded draws only at the title's kicks, as before; by default they also go to the
GPU as soon as it has run dry, or is about to while the GPU thread has nothing left to record (for comparisons).
`ROAN_PERF_PRESENT=0` presents a picture shown at its own size through the area filter, as before; by default
each pixel takes the texel under it (for comparisons).
`ROAN_PERF_SHAPE=0` starts the renderer at 16:9 and moves it to the window's shape after the first frames, as
before; by default it starts in the window's shape, so that the listed depth-bias pipelines are made for it (for
comparisons).
`ROAN_PERF_WAIT=0` makes every wait of the game's threads read the clock and every signal wake every blocked wait,
as before (for comparisons).
`ROAN_PERF_VFETCH=0` decodes the vertex elements by their fetch descriptors read per draw, as before; by default
each pipeline's vertex shader is specialized for the descriptors of its draws (Vulkan; for comparisons).
`ROAN_PERF_CLIP=0` computes the six user clip distances of every draw from its planes, as before; by default each
pipeline's vertex shader is specialized for whether its draws have clip planes (Vulkan; for comparisons).
`ROAN_PERF_HANDLES=0` looks up every handle of a wait, a release or a signal in the handle table under its lock,
as before; by default a thread answers the handles it used lately from its own list (for comparisons).
`ROAN_PERF_MUTANT=0` takes and gives back every mutant under the dispatcher lock, as before; by default a wait for
a free mutant or one the thread owns, and the owner's release, take no lock (for comparisons).
`ROAN_PERF_DYNAMIC=0` bakes the cull mode, the depth bias and the depth and stencil state into the pipelines, as
before; by default the draws set them on the command list, so that draws which differ only there share a pipeline
(Vulkan with VK_EXT_extended_dynamic_state 1 and 2; for comparisons).
`ROAN_SMOOTH_PACING=0` lets a frame shown above the game's own rate (`video.frame_rate` 31 to 240) that is more than
half a frame late or early take the real time for its picture, as before: when a frame misses a vertical blank the
picture then holds for a refresh and jumps a refresh a few frames later (a step back and forth, seen as a vibration
when the camera moves fast); by default the picture's time catches up over a few frames and follows a frame rate
the game keeps below the setting, and takes the real time only past a frame and a half (a hitch, a load) (for
comparisons).
`ROAN_PROJECTION_FOV=0` builds the projection of a frame shown above the game's own rate from the field of view the
game left in the view, as before: the tick's in the first frame after a tick and the frame before's in the others,
so that in a zoom (a sprint's start and stop in the village, a fight's camera) the picture steps ahead and back once
per tick; by default it is built from the field of view the frame's camera is drawn with, as at the game's own
rate (for comparisons).
`ROAN_SHADER_CAPTURE=0` saves nothing; by default a shader the game creates that the shader cache lacks (the game
makes some of its shaders while it runs, so no shader database holds them, and their draws are skipped) is saved
once, as a shader database stores it, to `data/user/shader-capture/<vs|ps>-<key>.bin`, and the log names the file.
Copied to `game/shader-capture/`, `scripts/recompile.sh` translates it into the next build's shader cache.
`ROAN_KEEP_SHAPES=0` stretches some of the interface over a wider or taller picture, as before: the effects over
a fighter or the screen (the hand seals, the chakra charge, the damage, the speed lines, a flash, the wipes), the
start of a fight and its pause and the fighters' HUDs in a wide picture, and the bitmaps of the menus' bands and
the dialogue box that do not repeat; by default each keeps its proportions (for comparisons).
`ROAN_MENU_FILL=0` keeps the title, the menus and the loading screens in the 16:9 frame of a wider or taller
picture (bars around them), and the pause and save menus' bands and paper spread over it, as before; by default
they fill the picture as the previous port's do, nothing stretched (for comparisons).
`ROAN_MENU_FRAME_RATE=0` shows the title, the menus and the loading screens (the frames without the game's fixed
step) at the game's own 30 FPS, as before; by default they are paced at `video.frame_rate`, the game measuring the
time of each frame as it does at its own rate (for comparisons).
`ROAN_RECORD_ARRAYS=0` gives each of the renderer's two frames the game's array of 3,200 draw records, as before:
the game takes the records from it without checking its end, and a frame with more draws wrote past it, over the
game's heap (the first frames after loading a save from the main menu reach about 3,300 to 3,500 draws here, at
16:9 too), so that the game crashed (an indirect call to 00000000) or misbehaved a frame or a few seconds later;
by default each frame has room for 16,384 draw records (7 MB more memory), and the log names the most draws a frame
made past 3,200 (for comparisons).
`ROAN_PERF_LIBRARIES=0` makes the whole pipeline of a draw that has none ready at the draw, as before (a hitch of
10 to 40 ms each on a first visit); by default the vertex and pixel shaders of the shader cache are made into
pipeline libraries in the background ahead of the draws (kept in the pipeline cache), and such a draw links its
libraries in a fraction of a millisecond while its whole pipeline is made in the background (Vulkan with
VK_EXT_graphics_pipeline_library and dynamic state; for comparisons).
`scripts/compare-gpu.ps1` replays recorded frames on both APIs and compares the images, and
`scripts/profile.ps1` samples the running game.

## DLC packs

The character packs of the Xbox 360 marketplace (Shikamaru, Jiraiya & Sarutobi, Choji & Temari) and Japanese
Voices work with your own copies of them. Nothing from the packs is in this repository: you supply the files,
and the build translates what it needs from them. Linux scripts only for now (`recompile.ps1` does not
translate the packs' files yet).

**Build.** Before `./scripts/recompile.sh`, put in `game/`, next to the disc's files:

- `ai2c1.dll`, `ai2c2.dll`, `ai2c3.dll`: copies of `AI2C@1.dll` (Shikamaru), `AI2C@2.dll` (Jiraiya & Sarutobi)
  and `AI2C@3.dll` (Choji & Temari) from the packs. With character packs installed, the game loads the newest
  of these revisions of `AI2C.dll` instead of the disc's. Each is translated on its own (`config/ai2c<n>.toml`)
  and the runtime picks the one made from the very file the game loads (by its hash). A character pack whose
  revision is not built in cannot run.
- The packs' shader databases (`xeshader_DLC<n>.sdb`). Every `game/xeshader*.sdb` goes into the shader cache.
- Optionally, more shader databases with shaders captured at run time (below).

Then run `./scripts/recompile.sh` and `./scripts/build.sh`; do the same after adding or removing any of these
files. Without them the build is the disc's game alone.

**Install.** The packs go extracted into the user folder, beside the executable (from an AppImage, `user/` of its
[data folder](#running)):

```text
data/user/content/0000000000000000/00000002/<file name>/         the pack's files
data/user/content/0000000000000000/00000002/<file name>.header   its display name, then optionally its license
```

`<file name>` is the pack's content file name (up to 42 printable characters; the console's names are the
42-character content hashes). The `.header` holds the display name as 128 big-endian UTF-16 units (256 bytes,
zero-padded), optionally followed by the package's license mask (4 bytes, big-endian, the license bits of its
STFS header). Extracting an STFS package needs an STFS tool. The legacy build extracts the packs into its own
data folder, and `tools/legacy/legacy-dlc-to-main.py <legacy data folder> data/user` copies them from there
into this layout, with their names and license masks. Packs are opened read-only.

**License.** The game gets the mask the `.header` records, or every bit when it records none. Packs bought on a
console record only bit 0, which the game reads as a trial: each DLC character or stage can be used 3 times
per profile and is then greyed out (the purchase license does not travel with a package).
`game.dlc_full_license = true` in `settings.toml` (or `ROAN_DLC_FULL_LICENSE=1` for one run) reports every
installed pack as fully licensed. It is off by default. The log shows each pack opened and its license
(`content: pack "..." opened as ... (license ..., ...)`).

**Shaders made at run time.** Some shaders of the DLC characters and stages are in no shader database, neither
the disc's nor the packs' (the game makes some of its shaders while it runs, and some may be stored precompiled
inside the packs' compressed data). Their draws are skipped, with `gpu: shader <hash> is not in the shader cache;
its draws are skipped` in the log. This runtime saves each such shader the first time the game creates it
(`ROAN_SHADER_CAPTURE`, see [Settings](#settings)): copied to `game/shader-capture/`, it goes into the next build's
shader cache. A legacy build with the shader dump (`NARUTORISE_SHADER_DUMP_ALL=1`, or its dump of unidentified
shaders to `logs/shader-dumps`) saves them too, as whole shader-database containers: joined into one more
`game/xeshader_<name>.sdb`, they go into the shader cache like the packs' own. With the packs above, 45 such
shaders turned up in testing: 42 in the DLC stages and the DLC characters' moves and ultimates, and 3 in the
crater at the end of Choji's Human Boulder. Playing every fighter on every VS stage met 31 more: Sarutobi's Mud
River on every stage, most fighters' moves on Leaf Village Night, and two on Land of Waves.

**Not supported.** The main menu's Exclusive Content entry starts `LinkApp.xex`, a separate program on the disc
that no port translates (issue #110); this runtime shows QUIT GAME there instead.

## Saves from the legacy build

`tools/legacy/legacy-saves-to-main.py <legacy data folder> data/user [--dry-run]` copies the saves of the legacy
build (the `legacy` branch; on Linux its data folder is `~/.local/share/narutorise`) into this runtime's user
folder: each save folder byte for byte with its display name and thumbnail, and the game's title-specific
profile records (`XPROFILE_TITLE_SPECIFIC1` to `3`; one of them holds the DLC trial counters) into
`profile/E000000000000001/settings.bin`. It only reads the legacy folder and never replaces a save that is
already there. Achievements are not copied: this runtime has none.

`tools/legacy/main-saves-to-legacy.py data/user <new folder> [--dry-run]` does the reverse into a new, empty
folder in the legacy layout, whose files you then copy by hand into the legacy data folder (back it up first,
with the game closed); it refuses to write into `~/.local/share/narutorise` itself. On copies, legacy to main
and back gives byte-identical saves and profile records. The field mappings are written at the top of each
script.

## Status

The game boots, plays its videos, and runs its menus, the open world and fights on Direct3D 12 and Vulkan on
Windows. Known gaps:

- **Linux** builds and runs, but has only been tested without a renderer so far; Vulkan on a native Linux
  install, controllers and audio there are next.
- **Vulkan** has only been tested on AMD's driver.
- **Taller screens**: the dialogue box, the mini-games' prompts and the save icon stay in the 16:9 band; the
  side bands of the pause and save menus keep their 16:9 height (as in the previous port); and a save's thumbnail
  taken in a tall window is squeezed, as in a wide one.
- **Ultrawide**: some HUD elements of the open world stay centered instead of at the screen's edges; the parts of
  the dialogue box and the menus' bands drawn from bitmaps that do not repeat stay in the 16:9 frame (they would be
  stretched); and a save's thumbnail taken in a wide window is squeezed.
- **Controller bindings** cannot be changed yet; only the keyboard's.
- With vsync off, the process may not exit after the window is closed.
- The first-run picker finds the game in the usual places only (see [Running](#running)); a copy elsewhere is
  passed on the command line once, or placed beside the AppImage.

## Contributing

When reporting an issue, include the steps to reproduce it, your CPU, GPU and driver, the API (Direct3D 12 or
Vulkan), your `settings.toml`, and the log.

Keep game files, derived shader data and the generated code (`build/`) out of commits. Changes to the
submodules (XenonRecomp, XenosRecomp, Plume, SDL and the others) go in `patches/<submodule>/` as numbered
patch files, documented in [`patches/README.md`](patches/README.md), never as commits inside the submodule.

## Support

If you enjoy the project, you can [buy me a coffee](https://buymeacoffee.com/jorjbarbosa). It's optional and
unlocks nothing; releases stay free for everyone.

## Credits

**Testing**

- [entityeternal](https://github.com/entityeternal), for testing the previous port's renderer and frame rate
  builds and reporting issues.
- [JellySnek](https://github.com/JellySnek), for helping the project since the beginning, reporting bugs and
  suggesting features.
- [tylerl567](https://github.com/tylerl567), for testing on the Steam Deck.
- [rubenlopezgirao](https://github.com/rubenlopezgirao), for helping investigate crashes
  ([#72](https://github.com/jorjbarbosa/naruto-rise-recomp/issues/72)).

**Projects and libraries**

- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) and [XenosRecomp](https://github.com/hedge-dev/XenosRecomp),
  the code and shader recompilers.
- [Plume](https://github.com/renderbag/plume), with [D3D12 Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator)
  and [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator).
- [SDL](https://github.com/libsdl-org/SDL), [FFmpeg](https://ffmpeg.org) (the XMA decoder),
  [RmlUi](https://github.com/mikke89/RmlUi), [FreeType](https://freetype.org), [zlib](https://github.com/madler/zlib),
  [zstd](https://github.com/facebook/zstd) and [toml++](https://github.com/marzer/tomlplusplus).
- The Edo SZ font by Vic Fieger, used by the port menu.

**References**

- [Xenia](https://github.com/xenia-project/xenia) and the Xenia Canary community, whose game patch for this
  title showed where the game keeps its screen ratio.
- [Unleashed Recompiled](https://github.com/hedge-dev/UnleashedRecomp), the model for the renderer's design.
- [ReXGlue](https://github.com/rexglue/rexglue-sdk), on which the previous port was built.
- Ubisoft Montreal, for the original game.

## License

Copyright (C) 2026 Jorge Barbosa. The source code of this port is licensed under version 3 of the GNU General
Public License ([GPL-3.0-only](LICENSE)).

Third-party code keeps its own license: the submodules under `tools/` and `thirdparty/` carry theirs, and the
Edo SZ font is covered by `data/ui/fonts/Vic Fieger License.txt`.

Naruto: Rise of a Ninja, its content, artwork and trademarks belong to their respective owners and are not
covered by this license. No game data is distributed with this project.
