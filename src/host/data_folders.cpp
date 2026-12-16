// Copyright (C) 2026 karellopez
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// Where the runtime writes (paths.h, DataFolders).

#include "host/paths.h"

#include <algorithm>
#include <cstdlib>
#include <system_error>

namespace host
{
    namespace
    {
        namespace fs = std::filesystem;

        // The folder in XDG_DATA_HOME. Not "narutorise": that is the legacy branch's, with its own saves.
        constexpr const char* kXdgFolderName = "narutorise-new-engine";

        // The environment variable as an absolute path; empty when it is unset, empty or relative (the
        // XDG rule for XDG_DATA_HOME, applied to the others too).
        fs::path AbsoluteVariable(const char* name)
        {
            const char* value = std::getenv(name);
            if (value == nullptr || *value == '\0')
                return {};
            fs::path path(value);
            return path.is_absolute() ? path : fs::path();
        }

        // Whether child is folder or inside it, both made canonical where they exist.
        bool IsInside(const fs::path& child, const fs::path& folder)
        {
            std::error_code error;
            fs::path a = fs::weakly_canonical(child, error);
            if (error)
                a = child.lexically_normal();
            fs::path b = fs::weakly_canonical(folder, error);
            if (error)
                b = folder.lexically_normal();
            auto mismatch = std::mismatch(b.begin(), b.end(), a.begin(), a.end());
            return mismatch.first == b.end();
        }

        DataFolders Find()
        {
            DataFolders folders;
            const fs::path executable = ExecutableDirectory();
            // The AppImage's runtime names the image and the folder it is mounted (or extracted) at. Both
            // are inherited by any program started from an AppImage, so they count only when this
            // executable runs from inside that folder.
            const fs::path appImage = AbsoluteVariable("APPIMAGE");
            const fs::path appDir = AbsoluteVariable("APPDIR");
            if (appImage.empty() || appDir.empty() || executable.empty() || !IsInside(executable, appDir))
            {
                folders.user = executable / "data" / "user";
                folders.cache = executable / "cache";
                folders.diagnostics = executable / "diagnostics";
                folders.layout = "beside the executable";
                return folders;
            }
            folders.appImage = appImage;
            std::error_code error;
            fs::path root;
            const fs::path portable = appImage.parent_path() / "data";
            if (fs::is_directory(portable, error) && !fs::exists(portable / "narutorise.toml", error))
            {
                root = portable;
                folders.layout = "portable";
            }
            else
            {
                fs::path base = AbsoluteVariable("XDG_DATA_HOME");
                if (base.empty())
                {
                    fs::path home = AbsoluteVariable("HOME");
                    // Without a home folder, beside the AppImage (created there).
                    base = home.empty() ? appImage.parent_path() : home / ".local" / "share";
                }
                root = base / kXdgFolderName;
                folders.layout = "AppImage";
            }
            folders.user = root / "user";
            folders.cache = root / "cache";
            folders.diagnostics = root / "diagnostics";
            folders.logs = root / "logs";
            return folders;
        }
    }

    const DataFolders& GetDataFolders()
    {
        static const DataFolders folders = Find();
        return folders;
    }
}
