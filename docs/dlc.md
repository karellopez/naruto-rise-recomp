# DLCs and Title Updates

[Documentation](README.md) · [Build guide](build-and-run.md)

The project implements installation and enumeration of additional content for Title ID **`555307E5`**, including STFS packages and already extracted folders. Content files must be supplied by the user.

## 1. Install through the game menu

1. Open **DLC** on the setup screen, or press **F1** / **Back+Start** during play and select **DLC**.
2. Select the folder containing your packages or extracted content.
3. For staged STFS packages, start or reopen the game to complete installation.

The DLC page recursively searches for packages with `CON `, `LIVE`, or `PIRS` signatures, even without a recognized extension. When packages are found, it copies them to `dlc/` in the active data folder (by default `<exe>/data/dlc/` on Windows). The runtime installs them on the next launch and writes content metadata. If no STFS packages are found, it treats the selection as a folder of already extracted files.

Staged packages show the name from their metadata, with the filename as a fallback when no name is available. Once the extracted content and runtime header exist in the user data folder, the page lists the DLC once as installed, even while the source package remains in `dlc/`.

The page uses the effective user data folder, including `user_data_root` and CLI/environment overrides. The base game can run without DLC. Each **character DLC** requires its matching recompiled engine module; copying content packages alone does not create these DLLs.

| Character DLC | Guest engine | Recompiled module | XEX entry point |
| --- | --- | --- | --- |
| Shikamaru | `AI2C@1.dll` | `narutorise_ai2c1.dll` | `0x883A0CF8` |
| Jiraiya & Sarutobi | `AI2C@2.dll` | `narutorise_ai2c2.dll` | `0x883ADD48` |
| Choji & Temari | `AI2C@3.dll` | `narutorise_ai2c3.dll` | `0x883AEF88` |

Japanese Voices does not contain an engine DLL. When multiple character packs are installed, the game selects an engine revision; ship all three native modules to support every combination.

## 2. Paths and manual installation

```text
<executable folder>/
├── narutorise.exe
├── narutorise_ai2c1.dll
├── narutorise_ai2c2.dll
├── narutorise_ai2c3.dll
└── defaults/narutorise.toml

<active data folder>/       # Windows default: <exe>/data/
├── dlc/
│   └── <user-supplied STFS packages>
└── user/                   # the guest root (user_data_root)
    └── 0000000000000000/
        └── 555307E5/
            ├── 00000002/
            │   └── <contents of each package>/
            └── Headers/
                └── 00000002/
                    └── <.header metadata>
```

You can also place packages directly in `<active data folder>/dlc/` and launch the game. The default `dlc_source_path = "dlc"` follows the active data folder. A custom value preserves its historical base and is shared by the menu and runtime; an empty string disables scanning that source, but does not remove installed content or disable its repair step.

Legacy staging is copied without altering its source. Different files with the same destination name are preserved and reported as conflicts; modification time never decides which content wins. See [Data folder and recovery](data-folder.md).

Already installed packages are recognized by their content and corresponding header. The runtime also repairs content from earlier versions, long folder names, and missing headers. Check the log to confirm the result rather than treating the existence of a folder alone as proof of successful installation.

`tools/install-content.ps1` helps copy **already extracted files** and Title Updates; pass `-UserDataRoot` with the exact active guest root for DLC operations (or explicitly set `REX_USER_DATA_ROOT`); the tool does not guess Documents or a persisted selection. it does not extract STFS packages. The menu + runtime workflow described above performs that extraction.

### 2.1. Trial licenses

An installed pack reports the license bits of its STFS header. The Jiraiya & Sarutobi, Choji & Temari and Japanese Voices packs bought on a console carry only bit 0, which the game reads as a trial: each trial character or stage can be used 3 times per profile and is then greyed out. The purchase license does not travel with a package. Packs placed by hand get a header with the full mask from the runtime (see above), so this concerns packs installed from their STFS files.

`dlc_full_license = true` in `narutorise.toml` (off by default) reports every installed pack as fully licensed when the game opens it. `NARUTORISE_DLC_FULL_LICENSE=1` (or `0`) in the environment overrides the setting for one run. Each `content create` line of the log (section 5) shows the mask returned to the game and, in brackets, the package's own.

## 3. Build with the DLC module

### 3.1. Why are there separate engine DLLs?

The base game uses the guest module `ai2c.dll`, recompiled as `narutorise_ai2c.dll`. Character packs supply `AI2C@1.dll`, `AI2C@2.dll`, or `AI2C@3.dll`, each with a different code layout. They must be recompiled separately; renaming a native DLL from another revision is not a substitute.

### 3.2. Prepare the file

Extract the three engine DLLs from your DLC packages using an STFS-compatible tool. If you have already imported the DLCs, they may also be present in the effective guest content folder shown by your storage configuration (or legacy Documents before import).

Copy `AI2C@1.dll` to **`game_root/ai2c1.dll`**, `AI2C@2.dll` to **`game_root/ai2c2.dll`**, and `AI2C@3.dll` to **`game_root/ai2c3.dll`**. Local names without `@` produce valid CMake target names; the guest names retain `@1`, `@2`, and `@3`.

### 3.3. Generate the recompiled module

All three mappings are already present in `app/narutorise_manifest.toml`, with a separate seed file for each revision. For example:

```toml
[[modules]]
guest_path = "ai2c@2.dll"
file_path = "../game_root/ai2c2.dll"
out_directory_path = "generated/ai2c2"
includes = ["ai2c2-seeds.toml"]
```

With the SDK installed and patches applied, run from the repository root:

```powershell
.\sdk\out\install\win-amd64\bin\rexglue.exe codegen .\app\narutorise_manifest.toml
$sdkPrefix = (Resolve-Path .\sdk\out\install\win-amd64).Path
cmake --preset win-amd64-release -S app -B app/out/build/win-amd64-release "-DCMAKE_PREFIX_PATH=$sdkPrefix"
cmake --build app/out/build/win-amd64-release
```

Confirm that `narutorise_ai2c1.dll`, `narutorise_ai2c2.dll`, and `narutorise_ai2c3.dll` exist in `app/out/build/win-amd64-release/`. Packaging builds and includes each generated revision and rejects missing module binaries. The DLLs do not replace DLC content files.

`patches/sdk/codegen-alt-version-dll-modules.patch` is part of this workflow. Avoid regenerating the project with `init --force`, which can remove the custom block. For a base-game-only build, see module selection in the [build guide](build-and-run.md).

### 3.4. Shaders of the character packs

The native renderer's shader cache is translated at build time from `xeshader.sdb`. Character packs bring their own shader database, `xeshader_DLC<n>.sdb`, among the pack's files; without it the native renderer skips the draws that use those shaders, so parts of the DLC characters and stages are missing.

Copy every `xeshader_DLC*.sdb` of your packs next to `xeshader.sdb` in the game folder (`NARUTORISE_GAME_DIR`) and build again. The build appends them after the game's database (identical files only once), so the game's own shaders keep their names. The file list is checked on every build, so adding or removing a file reconfigures the shader cache. Like `xeshader.sdb`, these files come from your own game data and are never committed.

### 3.5. Shaders made at run time

Some shaders of the DLC characters and stages are in no SDB, neither the disc's nor the packs'. They are most likely stored precompiled inside the packs' compressed `.bf` data, so the build cannot translate them. The native renderer skips their draws (`Native draw skipped: shader-not-identified` in the log) and saves each one, once per hash, as a whole SDB container (the literal constants and the code) to `logs/shader-dumps/shader-vs|ps-<hash>-full.bin` in the active data folder. `NARUTORISE_SHADER_DUMP_DIR` chooses another folder.

To add them to your build, play the scenes that miss them, then join the dumps into one more DLC database and build again (3.4):

```bash
cat <active data folder>/logs/shader-dumps/shader-*-full.bin > game_root/xeshader_DLCextra.sdb
```

These dumps come from your game data: keep them out of the repository like the other SDBs.

The dump keeps the first shader seen for each hash of the container. The game sometimes binds a second code variant under the same hash; `NARUTORISE_SHADER_DUMP_ALL=1` (a test switch) saves every shader a draw binds, identified or not, once per code variant, to `logs/shader-dumps/all/shader-vs|ps-<hash>-<code hash>.bin`. Pick the missing ones from there by the `hash` the skip lines name (the first hash of the file name).

## 4. Title Updates

The application configures an update folder mounted as `update:\`. It searches in this order:

1. A valid `update_data_root` in the active TOML file;
2. An explicit cvar/command-line path;
3. `title_update/` inside or alongside the game data folder;
4. `update/` in those same locations.

Example:

```toml
update_data_root = "D:/Games/Naruto/title_update"
```

Use **extracted** Title Update files. Mounting this folder does not mean executable updates are automatically applied to the already recompiled C++; compatibility depends on the game revision and modules used for the build. The repository does not currently provide a matrix of verified TUs and revisions.

## 5. Diagnostics

Search logs for `Installing DLC package`, `DLC auto-install`, `ContentManager lists`, and `DLC install failed`. Successful engine loading also logs `Registering module: ai2c@N.dll` and a function count. If content appears installed but the game fails to load it, check the matching native DLL, the SDK version, and the input file used for code generation.

The game's own content calls are logged too, a few per fight: `[narutorise] content enumerate` (the user, device and content type the game asks for), `content create` (each pack the game opens, with its root name, file name and the license mask returned) and `content close`. A draw the native renderer cannot run is logged as `Native draw skipped:` with the reason (for example `shader-not-identified`), the first 20 times per reason and then at the 100th, 1,000th, 10,000th and 100,000th time.

Issue #7 was reproduced with Choji & Temari: an unsupported `AI2C@3.dll` caused `Execute(883AEF88): function not in function table`, followed by a fatal call to `0x88040000`. A build containing only the `@2` engine cannot run this pack. Setting `dlc_source_path = ""` stops new imports but does not disable installed DLCs; use an isolated user data directory when comparing character packs.

## 6. Startup regression test

With all four packs installed in a user-supplied content tree, run the opt-in
test from the repository root. Use a new output directory:

```powershell
python packaging/tests/test_dlc_runtime.py `
  --package app/out/build/win-amd64-release `
  --game "C:/path/to/extracted/game" `
  --content "C:/path/to/active/data-or-explicit-guest-root" `
  --output out/dlc-startup-test
```

The test copies binaries and marketplace content into isolated directories,
then starts the base game, each character engine separately, and all packs
together. Each case must register the expected engine and remain running for
30 seconds without a fatal function dispatch error. Logs and `results.json`
remain in the output directory. The test does not change installed DLCs,
settings, or saves; it checks startup rather than gameplay.
