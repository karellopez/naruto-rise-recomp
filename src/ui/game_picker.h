// Copyright (C) 2026 karellopez
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#pragma once

// Finding the game's files when no path is given (main.cpp), and the picker: a window of its own, before
// the game's, listing what was found, driven by a pad, the keyboard, a mouse or a touch screen. It draws
// with SDL's renderer and its built-in font, so it needs neither the game's files nor a dialog program
// (which Steam's Game Mode may not show).
//
// Main thread, before the game's window exists.

#include <filesystem>
#include <string>
#include <vector>

namespace vfs
{
    class Source;
}

namespace ui
{
    // Whether a mounted source is Naruto: Rise of a Ninja: its default.xex has the game's title ID.
    bool IsTheGame(const vfs::Source& source);

    // The game folders (default.xex inside) and disc images or ZArchives (.iso, .zar) of the game in
    // folder itself, each mounted and checked with IsTheGame.
    std::vector<std::filesystem::path> FindGamesIn(const std::filesystem::path& folder);
    // The same in the usual places, a few folders deep: the home folder, its Games, Downloads, Desktop,
    // Documents, ROMs and Emulation folders (EmuDeck's roms/xbox360 first), and the drives under
    // /run/media, /media and /mnt (SD cards, USB drives). Bounded in time and in folders read.
    std::vector<std::filesystem::path> FindGames();

    // Shows the picker over the candidates (none: the window says where to put the game); note, when not
    // empty, is a line shown above them (the game picked last time, missing). The path chosen, or empty when
    // the player quits, closes the window or no window can be made (logged).
    std::filesystem::path PickGame(const std::vector<std::filesystem::path>& candidates, const std::string& note);
}
