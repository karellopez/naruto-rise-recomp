// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#pragma once

// Host paths of the runtime.

#include <filesystem>
#include <string>

namespace host
{
    // The folder of the running executable, or an empty path when the OS cannot give it (logged
    // once). Any thread; does not throw.
    std::filesystem::path ExecutableDirectory();

    // A path as UTF-8, for the log. Does not throw (a path the conversion rejects gives "?").
    std::string PathText(const std::filesystem::path& path);

    // Where the runtime keeps what it writes (host/data_folders.cpp).
    //
    // As built, beside the executable: data/user (settings.toml, the saves and profiles, shader-capture),
    // cache (the pipeline cache) and diagnostics; the log goes to the terminal only.
    //
    // From an AppImage (its runtime sets APPIMAGE and APPDIR, and the executable lies inside APPDIR), whose
    // folder is read-only, one data folder holds user/, cache/, diagnostics/ and logs/ (a log file of each
    // start, besides the terminal):
    //   - data/ beside the AppImage file, when that folder exists: the portable layout (a folder of the
    //     legacy branch's, which holds its narutorise.toml, is not taken);
    //   - otherwise $XDG_DATA_HOME/narutorise-new-engine, by default ~/.local/share/narutorise-new-engine
    //     (never ~/.local/share/narutorise, the legacy branch's folder).
    struct DataFolders
    {
        std::filesystem::path user;
        std::filesystem::path cache;
        std::filesystem::path diagnostics;
        std::filesystem::path logs;      // empty: no log file
        std::filesystem::path appImage;  // the AppImage file the runtime runs from; empty when none
        const char* layout = "";         // for the log: "beside the executable", "portable" or "AppImage"
    };
    // The folders, found at the first call from the executable's folder and the environment. Any thread
    // after the first call, which the main thread makes before any other thread starts.
    const DataFolders& GetDataFolders();
}
