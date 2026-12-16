Naruto: Rise of a Ninja - recompiled, new engine (roan-xenon) - Linux AppImage

You need your own copy of the game: the Xbox 360 disc image (.iso) or the game's folder (with default.xex).
Nothing of the game is in this AppImage.

START
- Make the file executable (Properties > Permissions, or chmod +x NarutoRise-NewEngine-*.AppImage) and open it.
- The game is found in this order:
  1. a path given on the command line: ./NarutoRise-NewEngine-*.AppImage /path/to/game.iso
  2. the game you picked at an earlier start (game.path in settings.toml);
  3. a disc image (.iso) or a game folder next to the AppImage (when there is exactly one);
  4. otherwise a picker lists the copies it found in your home folder (Games, Downloads, Desktop, Documents,
     ROMs, Emulation/roms/xbox360) and on your drives and SD cards (/run/media, /media, /mnt). Choose one with
     the pad (A), the keyboard (Enter), the mouse or a tap; it is remembered for the next start. If nothing was
     found, the picker says where to put the game.
- Steam Deck: in Desktop Mode, Steam > Games > "Add a Non-Steam Game to My Library..." > Browse > pick the
  AppImage. Back in Game Mode, start it and pick your disc once in the picker.

DATA
- Settings, saves, the pipeline cache and the logs go to:
    ~/.local/share/narutorise-new-engine/      ($XDG_DATA_HOME/narutorise-new-engine)
      user/settings.toml        the port's settings (also in the port menu: the game's Options, or Escape)
      user/content/, profile/   saves and profile
      user/shader-capture/      shaders the game made that the build lacked (please send them with a report)
      cache/                    the pipeline cache (rebuilt when deleted)
      logs/                     the log of each start (the last 10)
- Portable: make a folder named "data" next to the AppImage, and everything goes there instead.
- This is not the folder of the legacy build (~/.local/share/narutorise): the two keep separate saves.

DLC
- The character packs (Shikamaru; Jiraiya & Sarutobi; Choji & Temari) and the Japanese voices work with your own
  copies of them. The code of their AI2C@1-3.dll revisions is built into this AppImage; the packs' own files are
  not. Put each pack, extracted, in:
    ~/.local/share/narutorise-new-engine/user/content/0000000000000000/00000002/<pack file name>/
    ~/.local/share/narutorise-new-engine/user/content/0000000000000000/00000002/<pack file name>.header
  (the repository's README.md, "DLC packs", gives the layout; its tools/legacy/legacy-dlc-to-main.py copies
  the packs from the legacy build's data folder).

WITHOUT FUSE
- ./NarutoRise-NewEngine-*.AppImage --appimage-extract-and-run   (or APPIMAGE_EXTRACT_AND_RUN=1)

NEEDS
- 64-bit Linux 6.7 or newer (the runtime records the game's memory writes with a feature of 6.7), glibc 2.34 or
  later (Ubuntu 22.04, Debian 12, Fedora 35, RHEL 9 and newer; SteamOS), and a Vulkan driver (tested: Mesa's RADV on
  the Steam Deck).
