// Copyright (C) 2026 karellopez
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// The game's files found without a path, and the picker (game_picker.h).

#include "ui/game_picker.h"

#include "host/paths.h"
#include "log.h"
#include "settings/settings.h"
#include "vfs/vfs.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <system_error>

namespace ui
{
    namespace
    {
        namespace fs = std::filesystem;
        using Clock = std::chrono::steady_clock;

        // The search's bounds: the folder entries it reads, and its time.
        constexpr size_t kMaxEntries = 60000;
        constexpr std::chrono::seconds kMaxTime{ 5 };
        // A smaller file is no image of the game (the disc is about 7 GB, a ZArchive of it a few GB).
        constexpr uintmax_t kMinImageSize = uintmax_t(64) << 20;
        // Naruto: Rise of a Ninja's title ID, in default.xex's execution info (optional header 0x00040006,
        // +12). Other discs of the same studio have the same files at the root; another title ID is another game.
        constexpr uint32_t kTitleId = 0x555307E5;
        constexpr uint32_t kExecutionInfo = 0x00040006;
        constexpr size_t kXexHeaderRead = 0x10000;

        struct Search
        {
            std::vector<fs::path> found;
            std::set<fs::path> checked; // canonical paths already mounted
            std::set<fs::path> walked;  // canonical folders already read as a place
            size_t entries = 0;
            Clock::time_point deadline = Clock::now() + kMaxTime;

            bool Exhausted() const
            {
                return entries >= kMaxEntries || Clock::now() >= deadline;
            }
        };

        std::string Lower(std::string text)
        {
            for (char& c : text)
                c = char(std::tolower(uint8_t(c)));
            return text;
        }

        fs::path Canonical(const fs::path& path)
        {
            std::error_code error;
            fs::path canonical = fs::weakly_canonical(path, error);
            return error ? path : canonical;
        }

        // Folders not read: hidden ones, and large ones that hold no game (a Steam library's, a Wine
        // prefix's, the system's).
        bool Skipped(const fs::path& path)
        {
            std::string name = Lower(path.filename().string());
            return name.empty() || name[0] == '.' || name == "steamapps" || name == "compatdata" ||
                name == "shadercache" || name == "node_modules" || name == "proc" || name == "sys";
        }

        void Check(Search& search, const fs::path& path)
        {
            fs::path canonical = Canonical(path);
            if (!search.checked.insert(canonical).second)
                return;
            std::unique_ptr<vfs::Source> source = vfs::Mount(canonical);
            if (source != nullptr && IsTheGame(*source))
            {
                Log("game: found %s", host::PathText(canonical).c_str());
                search.found.push_back(canonical);
            }
        }

        // The candidates in folder, then in its subfolders down to depth levels (1: folder alone).
        void Walk(Search& search, const fs::path& folder, int depth)
        {
            std::error_code error;
            fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, error);
            std::vector<fs::path> subfolders;
            for (fs::directory_iterator end; !error && it != end; it.increment(error))
            {
                if (search.Exhausted())
                    return;
                search.entries++;
                const fs::path& path = it->path();
                std::error_code typeError;
                if (it->is_directory(typeError))
                {
                    if (Skipped(path))
                        continue;
                    if (fs::is_regular_file(path / "default.xex", typeError))
                        Check(search, path);
                    else if (depth > 1)
                        subfolders.push_back(path);
                }
                else if (it->is_regular_file(typeError))
                {
                    std::string extension = Lower(path.extension().string());
                    if ((extension == ".iso" || extension == ".zar") && it->file_size(typeError) >= kMinImageSize)
                        Check(search, path);
                }
            }
            std::sort(subfolders.begin(), subfolders.end());
            for (const fs::path& subfolder : subfolders)
                Walk(search, subfolder, depth - 1);
        }

        void Place(Search& search, const fs::path& folder, int depth)
        {
            std::error_code error;
            if (search.Exhausted() || !fs::is_directory(folder, error))
                return;
            if (search.walked.insert(Canonical(folder)).second)
                Walk(search, folder, depth);
        }

        fs::path AbsoluteVariable(const char* name)
        {
            const char* value = std::getenv(name);
            if (value == nullptr || *value == '\0' || !fs::path(value).is_absolute())
                return {};
            return value;
        }

        // ---- The picker's window ----

        constexpr float kGlyph = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
        // The layout's size in font pixels: the window is drawn at the largest whole multiple of it that fits.
        constexpr int kLayoutWidth = 640;
        constexpr int kLayoutHeight = 360;
        constexpr int kColumns = kLayoutWidth / int(kGlyph) - 4;
        constexpr float kRowHeight = 26.0f;
        constexpr float kListTop = 92.0f;

        // A line cut to the width, the start of a long path replaced by "...".
        std::string Fit(const std::string& text, int columns = kColumns)
        {
            if (int(text.size()) <= columns)
                return text;
            return "..." + text.substr(text.size() - size_t(columns - 3));
        }

        // A path for the list: the home folder as "~", a drive's mount folder as "drive ".
        std::string Shown(const fs::path& path)
        {
            std::string text = host::PathText(path);
            auto under = [&](const std::string& folder) {
                return !folder.empty() && text.size() > folder.size() && text.compare(0, folder.size(), folder) == 0 &&
                    text[folder.size()] == '/';
            };
            std::string home = host::PathText(AbsoluteVariable("HOME"));
            if (under(home))
                return "~" + text.substr(home.size());
            const char* user = std::getenv("USER");
            for (std::string drives : { "/run/media", "/media", "/mnt" })
            {
                if (user != nullptr && *user != '\0' && under(drives + "/" + user))
                    return "drive " + text.substr(drives.size() + 2 + std::strlen(user));
                if (under(drives))
                    return "drive " + text.substr(drives.size() + 1);
            }
            return text;
        }

        struct Picker
        {
            SDL_Window* window = nullptr;
            SDL_Renderer* renderer = nullptr;
            const std::vector<fs::path>* candidates = nullptr;
            std::string note;
            int selected = 0;
            int first = 0; // the first row shown
            float scale = 1.0f;
            float left = 0.0f, top = 0.0f; // the layout's origin in font pixels
            int visibleRows = 1;

            void Text(float x, float y, const std::string& text, uint8_t r, uint8_t g, uint8_t b, float size = 1.0f)
            {
                SDL_SetRenderScale(renderer, scale * size, scale * size);
                SDL_SetRenderDrawColor(renderer, r, g, b, 255);
                SDL_RenderDebugText(renderer, (left + x) / size, (top + y) / size, text.c_str());
            }

            void Layout()
            {
                int width = 0, height = 0;
                SDL_GetCurrentRenderOutputSize(renderer, &width, &height);
                scale = float(std::max(1, std::min(width / kLayoutWidth, height / kLayoutHeight)));
                float layoutHeight = float(height) / scale;
                left = std::max(0.0f, (float(width) / scale - float(kLayoutWidth)) / 2.0f);
                top = 0.0f;
                visibleRows = std::max(1, int((layoutHeight - kListTop - 40.0f) / kRowHeight));
                if (selected < first)
                    first = selected;
                if (selected >= first + visibleRows)
                    first = selected - visibleRows + 1;
            }

            void Draw()
            {
                Layout();
                SDL_SetRenderScale(renderer, 1.0f, 1.0f);
                SDL_SetRenderDrawColor(renderer, 18, 18, 24, 255);
                SDL_RenderClear(renderer);
                int width = 0, height = 0;
                SDL_GetCurrentRenderOutputSize(renderer, &width, &height);
                float bottom = float(height) / scale;

                Text(16, 16, "NARUTO: RISE OF A NINJA", 255, 140, 40, 2.0f);
                const std::vector<fs::path>& list = *candidates;
                if (!note.empty())
                    Text(16, 44, Fit(note), 255, 210, 90);
                if (list.empty())
                {
                    float y = 70;
                    for (const char* line : {
                             "Your copy of the game was not found.",
                             "",
                             "Put your Xbox 360 disc image (.iso) or the game's folder",
                             "next to this program, or in your home folder, Games, Downloads",
                             "or Emulation/roms/xbox360 (EmuDeck), or on the SD card,",
                             "then start the game again.",
                             "",
                             "Or start it with the path of the game:",
                             "    <this program> /path/to/your/game.iso",
                         })
                    {
                        Text(16, y, line, 230, 230, 230);
                        y += 14;
                    }
                    Text(16, bottom - 24, "A / Enter / B / Esc: quit", 150, 150, 160);
                    SDL_RenderPresent(renderer);
                    return;
                }
                Text(16, 64, "Choose your copy of the game (an Xbox 360 disc image or game folder):", 230, 230, 230);
                for (int row = 0; row < visibleRows && first + row < int(list.size()); row++)
                {
                    int index = first + row;
                    float y = kListTop + float(row) * kRowHeight;
                    bool on = index == selected;
                    if (on)
                    {
                        SDL_SetRenderScale(renderer, scale, scale);
                        SDL_SetRenderDrawColor(renderer, 60, 50, 90, 255);
                        SDL_FRect bar{ left + 8, top + y - 5, float(kLayoutWidth - 16), kRowHeight - 2 };
                        SDL_RenderFillRect(renderer, &bar);
                    }
                    const fs::path& path = list[size_t(index)];
                    Text(16, y, Fit((on ? "> " : "  ") + host::PathText(path.filename())), 255, 255, 255);
                    Text(16, y + 10, Fit("  " + Shown(path.parent_path())), 150, 150, 170);
                }
                if (first > 0)
                    Text(kLayoutWidth - 32, kListTop - 12, "^", 200, 200, 200);
                if (first + visibleRows < int(list.size()))
                    Text(kLayoutWidth - 32, kListTop + float(visibleRows) * kRowHeight - 8, "v", 200, 200, 200);
                Text(16, bottom - 24, "A / Enter / tap: play it      B / Esc: quit", 150, 150, 160);
                SDL_RenderPresent(renderer);
            }

            // The row under a point of the window, or -1.
            int RowAt(float windowX, float windowY)
            {
                Layout();
                SDL_SetRenderScale(renderer, scale, scale);
                float x = 0, y = 0;
                if (!SDL_RenderCoordinatesFromWindow(renderer, windowX, windowY, &x, &y))
                    return -1;
                x -= left;
                y -= top;
                if (x < 8 || x > float(kLayoutWidth - 8) || y < kListTop - 5)
                    return -1;
                int row = int((y - (kListTop - 5)) / kRowHeight);
                int index = first + row;
                return row < visibleRows && index < int(candidates->size()) ? index : -1;
            }

            void Move(int delta)
            {
                int count = int(candidates->size());
                if (count > 0)
                    selected = std::clamp(selected + delta, 0, count - 1);
            }
        };
    }

    bool IsTheGame(const vfs::Source& source)
    {
        std::unique_ptr<vfs::File> file = source.Open("default.xex");
        if (file == nullptr)
            return false;
        std::vector<uint8_t> header(kXexHeaderRead);
        uint32_t done = 0;
        if (file->Read(0, header.data(), uint32_t(header.size()), done) != 0)
            return false;
        header.resize(done);
        auto word = [&](size_t at) -> uint32_t {
            if (at + 4 > header.size())
                return 0;
            return uint32_t(header[at]) << 24 | uint32_t(header[at + 1]) << 16 | uint32_t(header[at + 2]) << 8 | header[at + 3];
        };
        // XEX2: the optional headers (key, value) from +0x18, their count at +0x14.
        if (word(0) != 0x58455832)
            return false;
        for (uint32_t i = 0, count = std::min(word(0x14), 256u); i < count; i++)
        {
            size_t entry = 0x18 + size_t(i) * 8;
            if (word(entry) == kExecutionInfo)
                return word(word(entry + 4) + 12) == kTitleId;
        }
        return false;
    }

    std::vector<fs::path> FindGamesIn(const fs::path& folder)
    {
        Search search;
        Place(search, folder, 1);
        return search.found;
    }

    std::vector<fs::path> FindGames()
    {
        Search search;
        Clock::time_point start = Clock::now();
        const fs::path home = AbsoluteVariable("HOME");
        if (!home.empty())
        {
            Place(search, home / "Emulation" / "roms" / "xbox360", 3);
            Place(search, home, 1);
            for (const char* name : { "Games", "games", "Downloads", "Desktop", "Documents", "ROMs", "roms", "Roms", "Emulation" })
                Place(search, home / name, 4);
        }
        // The drives: SteamOS and most desktops mount them in /run/media/<user>/, some in /media/<user>/
        // or /mnt/. EmuDeck's roms folder of each first.
        std::string user = home.empty() ? "" : home.filename().string();
        if (const char* name = std::getenv("USER"); name != nullptr && *name != '\0')
            user = name;
        std::vector<fs::path> drives;
        for (const fs::path& base : { fs::path("/run/media"), fs::path("/media"), fs::path("/mnt") })
        {
            std::error_code error;
            for (fs::directory_iterator it(base, fs::directory_options::skip_permission_denied, error), end;
                 !error && it != end; it.increment(error))
            {
                std::error_code typeError;
                if (!it->is_directory(typeError) || Skipped(it->path()))
                    continue;
                if (!user.empty() && it->path().filename() == user)
                {
                    std::error_code userError;
                    for (fs::directory_iterator drive(it->path(), fs::directory_options::skip_permission_denied, userError);
                         !userError && drive != end; drive.increment(userError))
                        if (std::error_code driveError; drive->is_directory(driveError) && !Skipped(drive->path()))
                            drives.push_back(drive->path());
                }
                else
                    drives.push_back(it->path());
            }
        }
        for (const fs::path& drive : drives)
            Place(search, drive / "Emulation" / "roms" / "xbox360", 3);
        for (const fs::path& drive : drives)
            Place(search, drive, 5);
        Log("game: searched %zu folder entries in %.1f s%s: %zu found", search.entries,
            std::chrono::duration<double>(Clock::now() - start).count(), search.Exhausted() ? " (stopped at the limit)" : "",
            search.found.size());
        return search.found;
    }

    fs::path PickGame(const std::vector<fs::path>& candidates, const std::string& note)
    {
        SDL_SetMainReady();
        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            Log("game: error: no window for the picker: %s", SDL_GetError());
            return {};
        }
        bool pads = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        Picker picker;
        picker.candidates = &candidates;
        picker.note = note;
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
        if (settings::GetWindowMode() == settings::WindowMode::Borderless)
            flags |= SDL_WINDOW_FULLSCREEN;
        if (!SDL_CreateWindowAndRenderer("roan-xenon", 1280, 720, flags, &picker.window, &picker.renderer))
        {
            Log("game: error: no window for the picker: %s", SDL_GetError());
            if (pads)
                SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return {};
        }
        SDL_SetWindowTitle(picker.window, "Naruto: Rise of a Ninja - choose the game");
        SDL_SetRenderVSync(picker.renderer, 1);
        Log("game: the picker shows %zu game%s", candidates.size(), candidates.size() == 1 ? "" : "s");

        // ROAN_PICK=<n>[@<seconds>], for scripted tests: the n-th game listed (0: quit) is chosen that long
        // (default 3 s) after the picker opened, as if pressed.
        int scriptedPick = -1;
        uint64_t scriptedAt = 0;
        if (const char* pick = std::getenv("ROAN_PICK"); pick != nullptr && *pick != '\0')
        {
            char* end = nullptr;
            scriptedPick = int(std::strtol(pick, &end, 10));
            double seconds = end != nullptr && *end == '@' ? std::strtod(end + 1, nullptr) : 3.0;
            scriptedAt = SDL_GetTicks() + uint64_t(std::max(0.0, seconds) * 1000.0);
            Log("game: ROAN_PICK: game %d of the list after %.1f s", scriptedPick, seconds);
        }

        std::vector<SDL_Gamepad*> gamepads;
        fs::path chosen;
        bool done = false;
        int stickDirection = 0;
        int64_t stickRepeatAt = 0;
        auto choose = [&](int index) {
            if (index >= 0 && index < int(candidates.size()))
            {
                chosen = candidates[size_t(index)];
                done = true;
            }
            else if (candidates.empty())
                done = true;
        };
        while (!done)
        {
            picker.Draw();
            SDL_Event event;
            if (!SDL_WaitEventTimeout(&event, 50))
                event.type = SDL_EVENT_FIRST; // a timeout: the stick's repeat below
            do
            {
                switch (event.type)
                {
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    done = true;
                    break;
                case SDL_EVENT_KEY_DOWN:
                    if (event.key.key == SDLK_UP || event.key.key == SDLK_W)
                        picker.Move(-1);
                    else if (event.key.key == SDLK_DOWN || event.key.key == SDLK_S)
                        picker.Move(1);
                    else if (!event.key.repeat && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER ||
                                                   event.key.key == SDLK_SPACE))
                        choose(picker.selected);
                    else if (!event.key.repeat && event.key.key == SDLK_ESCAPE)
                        done = true;
                    break;
                case SDL_EVENT_GAMEPAD_ADDED:
                    if (SDL_Gamepad* gamepad = SDL_OpenGamepad(event.gdevice.which))
                        gamepads.push_back(gamepad);
                    break;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                    switch (event.gbutton.button)
                    {
                    case SDL_GAMEPAD_BUTTON_DPAD_UP: picker.Move(-1); break;
                    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: picker.Move(1); break;
                    case SDL_GAMEPAD_BUTTON_SOUTH:
                    case SDL_GAMEPAD_BUTTON_START: choose(picker.selected); break;
                    case SDL_GAMEPAD_BUTTON_EAST:
                    case SDL_GAMEPAD_BUTTON_BACK: done = true; break;
                    default: break;
                    }
                    break;
                case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                    if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY)
                    {
                        int direction = event.gaxis.value < -16000 ? -1 : event.gaxis.value > 16000 ? 1 : 0;
                        if (direction != stickDirection)
                        {
                            stickDirection = direction;
                            picker.Move(direction);
                            stickRepeatAt = int64_t(SDL_GetTicks()) + 400;
                        }
                    }
                    break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (event.button.button == SDL_BUTTON_LEFT && event.button.which != SDL_TOUCH_MOUSEID)
                        choose(candidates.empty() ? -1 : picker.RowAt(event.button.x, event.button.y));
                    break;
                case SDL_EVENT_FINGER_DOWN:
                {
                    int width = 0, height = 0;
                    SDL_GetWindowSize(picker.window, &width, &height);
                    choose(candidates.empty() ? -1 : picker.RowAt(event.tfinger.x * float(width), event.tfinger.y * float(height)));
                    break;
                }
                default:
                    break;
                }
            } while (!done && SDL_PollEvent(&event));
            if (stickDirection != 0 && int64_t(SDL_GetTicks()) >= stickRepeatAt)
            {
                picker.Move(stickDirection);
                stickRepeatAt = int64_t(SDL_GetTicks()) + 120;
            }
            if (scriptedPick >= 0 && !done && SDL_GetTicks() >= scriptedAt)
            {
                if (scriptedPick == 0 || candidates.empty())
                    done = true;
                else
                {
                    picker.selected = std::clamp(scriptedPick - 1, 0, int(candidates.size()) - 1);
                    choose(picker.selected);
                }
                scriptedPick = -1;
            }
        }
        for (SDL_Gamepad* gamepad : gamepads)
            SDL_CloseGamepad(gamepad);
        SDL_DestroyRenderer(picker.renderer);
        SDL_DestroyWindow(picker.window);
        if (pads)
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        if (chosen.empty())
            Log("game: the picker closed without a game");
        else
            Log("game: picked %s", host::PathText(chosen).c_str());
        return chosen;
    }
}
