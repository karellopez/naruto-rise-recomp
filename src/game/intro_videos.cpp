// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// The logo videos at the start (game.intro_videos, settings.h): the engine plays Ubisoft.bik, then
// LOGO_CORPO_EMEA.bik (LOGO_CORPO_US.bik in the American version: the copyright notice with the Bink and Dolby
// logos) before the title. With the setting at "skip" their opens fail the way the engine's own CreateFile
// wrapper fails, so its video player goes on to what follows as it does for a video it cannot open; the title,
// its attract video and every other video (Intro.bik, the cutscenes) open as usual. The previous port (ReXGlue)
// skips the same three files the same way.

#include "game/addresses.h"
#include "log.h"
#include "memory.h"
#include "settings/settings.h"

#include <ppc_config.h>
#include <ppc_context.h>

#include <string>
#include <string_view>

DECLARE_ORIGINAL(JADE_FILE_OPEN);
PPC_EXTERN_FUNC(XAPI_SET_ERROR_FROM_STATUS);
PPC_EXTERN_FUNC(XAPI_SET_ERROR);

namespace
{
    // The status the wrapper's failure path turns into its last error 80 (ERROR_FILE_EXISTS), and the
    // handle it returns.
    constexpr uint32_t kSkipStatus = 0xC0000035;
    constexpr uint32_t kSkipError = 80;
    constexpr uint32_t kInvalidHandle = 0xFFFFFFFF;
    constexpr uint32_t kMaxPath = 260;

    // The file name of a guest path, in lower case.
    std::string FileName(uint32_t path)
    {
        std::string name;
        for (uint32_t i = 0; path != 0 && i < kMaxPath; i++)
        {
            char c = char(mem::Load8(path + i));
            if (c == 0)
                break;
            if (c == '\\' || c == '/' || c == ':')
                name.clear();
            else
                name += c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        }
        return name;
    }

    bool IsLogoVideo(std::string_view name)
    {
        return name == "ubisoft.bik" || name == "logo_corpo_emea.bik" || name == "logo_corpo_us.bik";
    }
}

// The engine's CreateFile wrapper (822DCA80). Hooked to fail the opens of the logo videos when they are skipped.
PPC_FUNC(JADE_FILE_OPEN)
{
    if (!settings::IntroVideos())
    {
        std::string name = FileName(ctx.r3.u32);
        if (IsLogoVideo(name))
        {
            Log("intro videos: %s skipped (game.intro_videos = \"skip\")", name.c_str());
            // The wrapper's own failure path for that status: the last error from it, then 80, and no handle.
            ctx.r3.u64 = kSkipStatus;
            XAPI_SET_ERROR_FROM_STATUS(ctx, base);
            ctx.r3.u64 = kSkipError;
            XAPI_SET_ERROR(ctx, base);
            ctx.r3.u64 = kInvalidHandle;
            return;
        }
    }
    ORIGINAL(JADE_FILE_OPEN)(ctx, base);
}
