// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#pragma once

// The port's settings (port menus, phases 1 and 2): one TOML file in the user folder,
// data/user/settings.toml, with an environment variable as an override for one run on some of them.
//
// Every setting is one entry of the option table in settings.cpp: its TOML table and key, its
// variable, its kind, its default and its comment. The reader, the override, the writer and later the
// menu pages walk that table; callers only use the accessors below.
//
// Each setting has a stored value (the file's, what Save writes) and an effective one (the stored
// value, or the variable's when it is set: what the accessors return). Load runs on the main thread
// before any other thread exists. Afterwards the values change through the setters, on the main
// thread (the window's as it moves, the others from the menu pages). The window's values and the text
// values are read on the main thread only; the numbers (bool, rate, integer, choice, keys, height, level) may be read
// from any thread. A setter changes the stored value, and the effective one unless the option applies
// at the next start; it does not apply the change: the caller tells the value's owner. Before Load the
// accessors return the defaults.

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace settings
{
    enum class Language : uint8_t
    {
        English,
        French,
        Spanish,
        Italian,
        German,
    };

    enum class WindowMode : uint8_t
    {
        Windowed,
        Borderless, // fullscreen on the window's monitor, without a display mode change
    };

    // How the picture fills the window (video.image_fit: in the file only, no longer in the port menu).
    enum class ImageFit : uint8_t
    {
        Aspect,  // the largest rectangle of its shape, with bars
        Stretch, // the whole window
        Integer, // the largest whole multiple of its size that fits, else as Aspect
    };

    // The shape of the picture (video.aspect_ratio).
    enum class AspectRatio : uint8_t
    {
        Auto,      // the window's shape, from 4:3 to 32:9: wider than 16:9 shows more on the sides, taller more
                   // above and below
        Ratio16x9, // the game's own
        Ratio16x10,
        Ratio21x9, // the shapes of the screens sold as 21:9, by the resolution (gpu::PictureStretch)
        Ratio32x9,
    };

    // The display the game is told it shows on (VdGetCurrentDisplayGamma), for which its gamma ramp
    // is made.
    enum class DisplayGamma : uint8_t
    {
        Tv,   // BT.709, an HDTV: the console's usual display
        Srgb, // sRGB, a computer monitor
    };

    // The pad inputs the keyboard can drive, in the order of the [keyboard] table.
    enum class PadInput : uint8_t
    {
        A, B, X, Y, Start, Back, LeftShoulder, RightShoulder, LeftThumb, RightThumb,
        LeftTrigger, RightTrigger, DpadUp, DpadDown, DpadLeft, DpadRight,
        LeftStickUp, LeftStickDown, LeftStickLeft, LeftStickRight,
        RightStickUp, RightStickDown, RightStickLeft, RightStickRight,
        Count,
    };

    // The window's rectangle in windowed mode, in SDL window coordinates.
    struct WindowRect
    {
        int32_t x = 0, y = 0;
        int32_t width = 0, height = 0;
        bool centerX = false, centerY = false; // "center": centred on the primary monitor
    };

    // Reads the file, applies the environment, and writes the file back when it was missing,
    // invalid or lacked a key (a file of a newer version is never written). Logs the values that are
    // not at their defaults. Main thread, once, before the window, the renderer and the guest start.
    void Load(const std::filesystem::path& file);
    // The defaults with the environment applied, without a file (never written): for a replay, whose
    // images must not depend on the user's settings. Main thread, once, in place of Load.
    void LoadDefaults();

    // The settings of earlier builds that the shape of the window decided: video.ultrawide and
    // video.fill_taller (now video.aspect_ratio), video.resolution_scale (now video.resolution, a height). When
    // Load found a file without the new keys, they are chosen here, once, so that the window the game starts
    // in shows the same picture as before, and the file is written without the old keys. Main thread, after
    // the window is made and before the renderer and the guest start; the window's size in pixels.
    void MigrateWindowShape(uint32_t width, uint32_t height);

    // Writes the stored values to the file given to Load, keeping the keys this build does not know.
    // Main thread. False when nothing was written (logged).
    bool Save();
    // Save, when a setter changed a value since the last write. Main thread.
    bool SaveIfChanged();

    // Where FrameRate finds the monitor's refresh rate for "display" (millihertz, 0: unknown). Main
    // thread, before the guest starts.
    void SetDisplayRefreshSource(uint32_t (*millihertz)());

    // video.vsync: wait for the vertical blank when presenting.
    bool VSync();
    // video.frame_rate: 0 for the game's own rate, else the state interpolation rate (31 to 240).
    // "display" gives the monitor's rate at the time of the call.
    uint32_t FrameRate();
    // video.adapter: the graphics adapter as named in the log; empty for the default one.
    const std::string& Adapter();
    // video.resolution: the height of the internal picture in pixels, its width following the aspect
    // ratio (kMinResolution to kMaxResolution); 0 for "auto" (the size the picture is shown at).
    uint32_t Resolution();
    constexpr uint32_t kMinResolution = 360;
    constexpr uint32_t kMaxResolution = 4320;
    // video.msaa: the sample count in place of the title's multisampled ones (1, 2, 4, 8); 0 for the
    // title's.
    uint32_t Multisampling();
    // video.anisotropy: the anisotropic filter of the title's trilinear fetches (1, 2, 4, 8, 16); 0
    // for the title's.
    uint32_t Anisotropy();
    // video.transparency_aa: alpha to coverage for the alpha-tested draws into multisampled targets.
    bool TransparencyAa();
    // video.aspect_ratio.
    AspectRatio GetAspectRatio();
    // video.image_fit.
    ImageFit GetImageFit();
    // video.display_gamma: the display the game makes its gamma ramp for. Applies at the next start.
    DisplayGamma GetDisplayGamma();

    // window.*: main thread only.
    WindowMode GetWindowMode();
    WindowRect GetWindowRect();
    bool WindowMaximized();
    void SetWindowMode(WindowMode mode);
    void SetWindowRect(int32_t x, int32_t y, int32_t width, int32_t height);
    void SetWindowMaximized(bool maximized);

    // audio.volume: 0 to 100.
    uint32_t Volume();
    // audio.device: the playback device as named in the log; empty for the system's default.
    const std::string& AudioDevice();
    // audio.mute_in_background.
    bool MuteInBackground();

    // gamepad.dead_zone: percent of full deflection, 0 to 50.
    uint32_t DeadZone();
    // keyboard.*: the SDL scancodes of a pad input, 0 for an empty slot.
    std::array<uint16_t, 2> KeyboardKeys(PadInput input);

    // game.language.
    Language GameLanguage();
    // game.intro_videos: false skips the logo videos at the start (game/intro_videos.cpp). Applies at the next
    // start.
    bool IntroVideos();
    // The XDK language of game.language: the answer to ExGetXConfigSetting(3, 9).
    uint32_t XdkLanguage();
    // game.dlc_full_license: every installed DLC pack is reported as fully licensed, whatever license
    // its header records (kernel/content.cpp). Read when the game opens a pack.
    bool DlcFullLicense();
    // game.path: the game the picker gave at an earlier start (main.cpp); empty when none. Main thread.
    // Stored and written to the file at once (with a migrated file, when MigrateWindowShape writes it).
    const std::string& GamePath();
    void RememberGamePath(const std::string& path);

    // ---- The menu pages (phase 6). Main thread. ----

    // The options the pages change, besides the window's and the keyboard's.
    enum class Setting : uint8_t
    {
        VSync,
        FrameRate,
        Adapter,
        Resolution,
        Multisampling,
        Anisotropy,
        TransparencyAa,
        AspectRatio,
        Volume,
        AudioDevice,
        MuteInBackground,
        DeadZone,
        Language,
        IntroVideos,
    };
    // Whether the option's environment variable sets it for this run, and the variable's name (null
    // for an option without one).
    bool IsOverridden(Setting setting);
    const char* OverrideVariable(Setting setting);
    // Whether a change applies only at the next start (the accessors keep this run's value).
    bool AppliesAtRestart(Setting setting);
    void ResetToDefault(Setting setting);

    void SetVSync(bool vsync);
    // video.frame_rate as stored: 0 "game", -1 "display", or 31 to 240.
    int32_t FrameRateSetting();
    void SetFrameRateSetting(int32_t rate);
    // The stored adapter and language: what the next start uses.
    const std::string& StoredAdapter();
    void SetAdapter(const std::string& adapter);
    // 0 for "auto"; otherwise clamped to kMinResolution to kMaxResolution.
    void SetResolution(uint32_t height);
    // 0 for the title's; a value that is not a level is ignored.
    void SetMultisampling(uint32_t samples);
    void SetAnisotropy(uint32_t anisotropy);
    void SetTransparencyAa(bool on);
    void SetAspectRatio(AspectRatio ratio);
    Language StoredGameLanguage();
    void SetGameLanguage(Language language);
    // The stored game.intro_videos: what the next start does.
    bool StoredIntroVideos();
    void SetIntroVideos(bool show);
    void SetVolume(uint32_t volume);
    void SetAudioDevice(const std::string& device);
    void SetMuteInBackground(bool mute);
    void SetDeadZone(uint32_t percent);
    void SetKeyboardKeys(PadInput input, std::array<uint16_t, 2> keys);
    std::array<uint16_t, 2> DefaultKeyboardKeys(PadInput input);
}
