// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#pragma once

// Entry points of the GPU layer for the kernel (src/kernel/video.cpp).

#include <cstdint>

namespace gpu
{
    class Renderer;

    // VdInitializeEngines, called by the device creation: creates the renderer on the game window.
    void InitializeEngines();
    // VdSwap, called by D3DDevice_Swap with the front buffer's texture fetch constant (6 dwords):
    // presents the texture resolved at its address and paces the game at its presentation interval,
    // or at the rate set by SetPaceRate.
    void Swap(uint32_t frontBufferFetch);

    // The rate in frames per second the Swap paces at instead of the title's presentation interval;
    // 0 gives the interval back. Set by the game's clock when it decides the frame rate (state
    // interpolation); any thread, read by the next Swap.
    void SetPaceRate(uint32_t rate);

    // How many times wider (x) and taller (y) than its own 16:9 the guest's frame is shown. At most
    // one of the two is above 1: x in a window wider than 16:9, y in a taller one.
    struct Stretch
    {
        float x = 1.0f;
        float y = 1.0f;

        bool operator==(const Stretch&) const = default;
    };
    // The narrowest wide picture, so that a window a few pixels off 16:9 stays 16:9, and the widest:
    // 32:9, twice the guest's 16:9.
    constexpr float kMinWideStretch = 1.01f;
    constexpr float kMaxWideStretch = 2.0f;
    // The same for a window taller than 16:9: the tallest is 4:3, 4/3 of the guest's 16:9 height
    // (16:10, the Steam Deck's screen, is 10/9).
    constexpr float kMinTallStretch = 1.01f;
    constexpr float kMaxTallStretch = 4.0f / 3.0f;
    // The stretch of the guest's frame: with the setting video.aspect_ratio "auto" the window's shape
    // over 16:9, wider from kMinWideStretch to kMaxWideStretch, taller from kMinTallStretch to
    // kMaxTallStretch, none for a window closer to 16:9 or no window; with a fixed aspect ratio, that
    // ratio's over 16:9 (the present shows it with bars where the window's shape differs). The guest
    // always renders 1280x720: the Swap stretches the front buffer by this, and the game squeezes what
    // it draws by the same amount (game/widescreen.cpp). Any thread.
    Stretch PictureStretch();
    // The scale of the internal resolution the frames are drawn at, over the guest's 1280x720, on the
    // axis the picture is not stretched along (Renderer::UnstretchedScale), as of the last Swap; 1
    // before the first and without a renderer. It changes once a change of the window or of the
    // setting has settled. Any thread.
    float RenderScale();
    // A part of a viewport, as shares of its width from its left side and of its height from its top.
    struct DrawClip
    {
        float left = 0.0f;
        float right = 1.0f;
        float top = 0.0f;
        float bottom = 1.0f;

        bool operator==(const DrawClip&) const = default;
    };
    // Clips the draws the calling thread makes from now on to a part of their viewport (the whole of
    // it at the start), on top of the title's own scissor. For the interface items the game squeezes
    // into a 16:9 frame of a wide or tall picture (game/widescreen.cpp), whose art runs past that frame.
    void SetDrawClip(const DrawClip& clip);

    // MmFreePhysicalMemory, before the memory is freed: releases the host textures of that memory.
    void FreePhysicalMemory(uint32_t address, uint32_t size);

    // Null before InitializeEngines or when the renderer could not be created.
    Renderer* ActiveRenderer();
}
