// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#pragma once

// The shapes of the interface's movies that reach the edges of a wide or tall picture
// (widescreen_shapes.cpp), for the movies widescreen.cpp centers.

#include "gpu/gpu.h"

#include <string_view>

namespace game::widescreen
{
    // A movie is about to be drawn in the 16:9 frame at the middle of a picture stretched that much:
    // until EndShapes, the shapes its rules choose are drawn over the whole picture instead, and with
    // `pieces` (ROAN_MENU_FILL) a movie that goes by pieces has the matrices of its anchored pieces moved. The
    // thread that draws the movie only.
    void BeginShapes(std::string_view movie, const gpu::Stretch& stretch, bool pieces = false);
    void EndShapes();

    // ROAN_KEEP_SHAPES (default on; =0: as before): nothing with art of its own is stretched on one axis: the
    // shape rules move only plain fills and repeating bitmaps (widescreen.cpp has the movies' side of it). Any
    // thread.
    bool KeepShapes();

    // True while such a shape is drawn on this thread: the records it submits stay out of the frame's
    // clip.
    bool DrawingWideShape();
}
