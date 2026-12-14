// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// The shapes of the interface's movies that reach the edges of a wide or tall picture.
//
// widescreen.cpp draws most movies in a 16:9 frame at the middle of the picture, clipped to it. GFx
// draws a movie shape by shape through the game's renderer (docs/development/plans/wide-interface/
// study.md): SetMatrix and SetVertexData, then DrawIndexedTriList for each fill. For the movies of
// kRules, the shapes a rule chooses are drawn with their matrix changed so that they reach the
// picture's edges, and their records stay out of the frame's clip:
// - spread: the dialogue box, the background of the menus; stretched about the stage's middle by the
//   picture's stretch, so that the stage's width (in a tall picture: its height) covers the whole
//   picture;
// - edge bands: the side bands of the menus, the panel of a training; stretched from their inner side
//   to the picture's edge, and the art that runs past the stage over them left uncut. In a tall
//   picture, where the frame has the picture's width, every shape of those movies that spans the
//   stage's height (the bands, and the strips and panels beside them) is stretched to the picture's
//   top and bottom instead.
// A repeating bitmap keeps the size of its texels: its texture coordinates follow the new place instead
// of the shape. The other shapes, the texts and the images (DrawBitmaps) stay in the frame.
//
// The title, the main menu's background and the fight's character and stage selections (ROAN_MENU_FILL,
// widescreen.cpp) go by pieces instead, as the previous port (ReXGlue, widescreen/catalog.cpp) does: a piece is
// a character of the movie's display list by its depths from the root (GFx's display traversal, hooked below),
// and a piece with anchors gets its matrix moved for every draw it makes (shapes, texts and bitmaps alike):
// enlarged alike on both axes until the stage covers the picture (a background), widened over the picture (a
// plain fill), or moved by the margin to the picture's edge (the characters at the bottom right of the title).
// Nothing is stretched on one axis but plain fills.
//
// Threading: a movie is drawn on one thread, from BeginShapes to EndShapes; the state is that thread's.

#include "game/widescreen_shapes.h"

#include "game/addresses.h"
#include "game/guest_call.h"
#include "memory.h"

#include <ppc_config.h>
#include <ppc_context.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

DECLARE_ORIGINAL(GFX_RENDERER_SET_MATRIX);
DECLARE_ORIGINAL(GFX_SPRITE_DISPLAY);
DECLARE_ORIGINAL(GFX_SHAPE_DISPLAY);
DECLARE_ORIGINAL(GFX_TEXT_DISPLAY);
DECLARE_ORIGINAL(GFX_BUTTON_DISPLAY);
DECLARE_ORIGINAL(GFX_RENDERER_SET_VERTICES);
DECLARE_ORIGINAL(GFX_RENDERER_DRAW_SHAPE);

namespace
{
    namespace gfx = game::jade::gfx_renderer;

    // GFx's units: twips, 20 to a pixel of the 1280x720 stage. The movies of kRules have that stage,
    // placed over the whole screen (GFx's frame 0..25600 by 0..14400 twips), so the stage's middle is
    // the picture's.
    constexpr float kTwips = 20.0f;
    constexpr float kStageWidth = 1280.0f * kTwips;
    constexpr float kStageHeight = 720.0f * kTwips;
    constexpr float kStageMiddle = kStageWidth / 2;
    constexpr float kStageMiddleY = kStageHeight / 2;
    // How far inside the stage a shape's side may stop and still count as against the stage's edge.
    constexpr float kEdgeSlack = 4.0f * kTwips;
    // A character's depth in its parent's display list (GFx).
    constexpr uint32_t kDisplayDepth = 24;
    // How far past the picture's edge a band's outer side goes: GFx's anti-aliased fringe along it, a
    // pixel of the stage before, would show as a fade at the picture's edge once the band is stretched.
    // The same for its ends in a tall picture.
    constexpr float kBandOvershoot = 8.0f * kTwips;

    enum class Kind
    {
        Spread,    // fills with a texture at least minWidth wide whose top is minTop or lower (stage pixels)
        EdgeBands, // fills with a texture as tall as the stage against one side of it, not both; the
                   // ones that run past a side are only left out of the clip
    };

    // A movie by its name in lower case with backslashes, as widescreen.cpp's rules write it; a final '*'
    // stands for any ending. The first rule that matches is the movie's.
    struct Rule
    {
        std::string_view movie;
        Kind kind;
        float minTop = 0.0f;
        float minWidth = 0.0f;
        bool tall = true; // also in a picture taller than 16:9
    };

    constexpr Rule kRules[] = {
        // The dialogue: the box, the spiral strip on top of it and the band of three tiles under it. The
        // portrait, the text and its mask and the button stay. In a tall picture the box already spans
        // the frame's width, and all of it stays.
        { "plv_text_system", Kind::Spread, 540.0f, 500.0f, false },
        // The paper behind the pause menu, the options and the saves: an image a little wider than the
        // stage. The inner panel stays.
        { "menu\\menu_ingamebackground", Kind::Spread, -std::numeric_limits<float>::infinity(), 1280.0f },
        // The pause menu, the options and the saves: a band against each side. The thin strips and the
        // dark panel beside them stay. In a tall picture only the pause menu and the saves, over the paper
        // above; the menus before a game have their own art above and below the stage (16:9 with bars).
        { "menu\\menu_pause", Kind::EdgeBands },
        { "menu\\menu_savegame", Kind::EdgeBands },
        { "menu\\menu_*", Kind::EdgeBands, 0.0f, 0.0f, false },
        // A training's panel against the left side.
        { "training\\training_*", Kind::EdgeBands, 0.0f, 0.0f, false },
    };

    // The pieces of the movies that go by pieces (ROAN_MENU_FILL), from the previous port's catalog
    // (widescreen/catalog.cpp, measured on the movies' stages; the depths are those of Naruto_clip.SRA's display
    // lists). A piece's rule covers everything under it; the longest matching path wins.
    enum Anchor : uint8_t
    {
        kAnchorLeft = 1,    // moved by the margin to the picture's left edge
        kAnchorRight = 2,
        kAnchorTop = 4,
        kAnchorBottom = 8,
        kAnchorCover = 16,  // enlarged alike on both axes about the stage's middle until the stage covers the picture
        kAnchorExtend = 32, // widened about the stage's middle to the picture's width (plain fills only)
        kAnchorFill = 64,   // widened and heightened to the picture (plain fills only)
    };
    constexpr size_t kMaxPath = 6;
    struct Piece
    {
        uint16_t path[kMaxPath] = {};
        uint8_t length = 0;
        uint8_t anchors = 0;
    };
    constexpr Piece P(std::initializer_list<uint16_t> path, uint8_t anchors)
    {
        Piece piece;
        for (uint16_t depth : path)
            if (piece.length < kMaxPath)
                piece.path[piece.length++] = depth;
        piece.anchors = anchors;
        return piece;
    }
    // The title and the main menu's background: the sky (one bitmap), the overlay over its right half and the
    // two strips of clouds that scroll across the stage cover the picture; the plain overlay fills it; the hill
    // and the characters at the bottom right go to the picture's bottom and right edges.
    constexpr Piece kPressStart[] = {
        P({ 1 }, kAnchorCover), P({ 35 }, kAnchorCover), P({ 2 }, kAnchorCover), P({ 4 }, kAnchorCover),
        P({ 7 }, kAnchorCover), P({ 36 }, kAnchorFill), P({ 10 }, kAnchorRight | kAnchorBottom),
        P({ 11 }, kAnchorRight | kAnchorBottom), P({ 12 }, kAnchorRight | kAnchorBottom),
        P({ 13 }, kAnchorRight | kAnchorBottom),
    };
    constexpr Piece kMainMenuBackground[] = {
        P({ 1 }, kAnchorCover), P({ 19 }, kAnchorCover), P({ 2 }, kAnchorCover), P({ 4 }, kAnchorCover),
        P({ 7 }, kAnchorCover), P({ 20 }, kAnchorFill), P({ 10 }, kAnchorRight | kAnchorBottom),
        P({ 11 }, kAnchorRight | kAnchorBottom), P({ 12 }, kAnchorRight | kAnchorBottom),
        P({ 13 }, kAnchorRight | kAnchorBottom),
    };
    // The character selection: a radial gradient and a turning bitmap behind everything cover the picture, the
    // black banner of the names (one plain shape) spans its width, and each player's jutsu, stats and name
    // panels go to their side's edge.
    constexpr Piece kCharacterSelection[] = {
        P({ 1 }, kAnchorCover), P({ 2 }, kAnchorCover), P({ 5 }, kAnchorExtend),
        P({ 28 }, kAnchorLeft), P({ 134 }, kAnchorLeft), P({ 196 }, kAnchorLeft),
        P({ 81 }, kAnchorRight), P({ 163 }, kAnchorRight), P({ 198 }, kAnchorRight), P({ 204 }, kAnchorRight),
    };
    // The stage selection: the same gradient and turning bitmap.
    constexpr Piece kArenaSelection[] = { P({ 1 }, kAnchorCover), P({ 2 }, kAnchorCover) };
    // The paper of the pause menu, the saves and the options: its plain fill over the picture (the swirl on it
    // keeps its size).
    constexpr Piece kInGameBackground[] = { P({ 1 }, kAnchorFill) };
    // The pause menu, the options and the saves: the banner and the borders against the picture's sides, the
    // left column (the list, its cursor and button) at its distance from the left border.
    constexpr Piece kPause[] = {
        P({ 1 }, kAnchorLeft), P({ 13 }, kAnchorLeft), P({ 14 }, kAnchorLeft), P({ 12 }, kAnchorRight),
        P({ 33 }, kAnchorRight), P({ 34 }, kAnchorLeft), P({ 62 }, kAnchorLeft), P({ 60 }, kAnchorLeft),
    };
    constexpr Piece kOptions[] = {
        P({ 7 }, kAnchorLeft), P({ 18 }, kAnchorLeft), P({ 19 }, kAnchorLeft), P({ 17 }, kAnchorRight),
        P({ 20 }, kAnchorRight), P({ 1 }, kAnchorLeft), P({ 21 }, kAnchorLeft), P({ 62 }, kAnchorLeft),
        P({ 55 }, kAnchorLeft), P({ 79 }, kAnchorLeft),
    };
    constexpr Piece kSaveGame[] = {
        P({ 1 }, kAnchorLeft), P({ 17 }, kAnchorLeft), P({ 18 }, kAnchorLeft), P({ 16 }, kAnchorRight),
        P({ 21 }, kAnchorRight), P({ 11 }, kAnchorLeft), P({ 22 }, kAnchorLeft), P({ 48 }, kAnchorLeft),
        P({ 82 }, kAnchorLeft),
    };

    struct PieceRule
    {
        std::string_view movie;
        std::span<const Piece> pieces;
    };
    constexpr PieceRule kPieceRules[] = {
        { "menu\\pressstart", kPressStart },
        { "menu\\mainmenu_background", kMainMenuBackground },
        { "menu\\menu_characterselection", kCharacterSelection },
        { "menu\\menu_arenaselection", kArenaSelection },
        { "menu\\menu_ingamebackground", kInGameBackground },
        { "menu\\menu_pause", kPause },
        { "menu\\menu_option", kOptions },
        { "menu\\menu_savegame", kSaveGame },
    };

    // The guest stack the renderer's SetMatrix runs on when a hook calls it (GuestCall): this far below
    // the hook caller's frame, with the matrix it is handed above its own frame.
    constexpr uint32_t kStackGap = 256;
    constexpr uint32_t kScratch = 128;

    // A 2x3 matrix as GFx writes it: x' = a x + b y + c, y' = d x + e y + f.
    struct Affine
    {
        float a = 1.0f, b = 0.0f, c = 0.0f;
        float d = 0.0f, e = 1.0f, f = 0.0f;
    };

    // p after q.
    Affine Compose(const Affine& p, const Affine& q)
    {
        return { p.a * q.a + p.b * q.d, p.a * q.b + p.b * q.e, p.a * q.c + p.b * q.f + p.c,
            p.d * q.a + p.e * q.d, p.d * q.b + p.e * q.e, p.d * q.c + p.e * q.f + p.f };
    }

    // The inverse; the identity for a matrix that flattens the shape.
    Affine Inverse(const Affine& m)
    {
        float det = m.a * m.e - m.b * m.d;
        if (det == 0.0f)
            return {};
        return { m.e / det, -m.b / det, (m.b * m.f - m.c * m.e) / det, -m.d / det, m.a / det, (m.c * m.d - m.a * m.f) / det };
    }

    // The horizontal map that takes stage x from to to and from2 to to2.
    Affine MapX(float from, float to, float from2, float to2)
    {
        float scale = (to2 - to) / (from2 - from);
        return { scale, 0.0f, to - scale * from, 0.0f, 1.0f, 0.0f };
    }

    // The vertical one, for stage y.
    Affine MapY(float from, float to, float from2, float to2)
    {
        float scale = (to2 - to) / (from2 - from);
        return { 1.0f, 0.0f, 0.0f, 0.0f, scale, to - scale * from };
    }

    float LoadFloat(uint32_t address)
    {
        return std::bit_cast<float>(mem::Load32(address));
    }

    void StoreFloat(uint32_t address, float value)
    {
        mem::Store32(address, std::bit_cast<uint32_t>(value));
    }

    // The bitmap's texture coordinates of the renderer, as two rows of a matrix.
    Affine LoadTexture(uint32_t renderer)
    {
        return { LoadFloat(renderer + gfx::kTextureU[0]), LoadFloat(renderer + gfx::kTextureU[1]),
            LoadFloat(renderer + gfx::kTextureU[2]), LoadFloat(renderer + gfx::kTextureV[0]),
            LoadFloat(renderer + gfx::kTextureV[1]), LoadFloat(renderer + gfx::kTextureV[2]) };
    }

    void StoreTexture(uint32_t renderer, const Affine& m)
    {
        const float row[6] = { m.a, m.b, m.c, m.d, m.e, m.f };
        for (int i = 0; i < 3; i++)
        {
            StoreFloat(renderer + gfx::kTextureU[i], row[i]);
            StoreFloat(renderer + gfx::kTextureV[i], row[3 + i]);
        }
    }

    bool Matches(std::string_view pattern, std::string_view movie)
    {
        bool prefix = pattern.ends_with('*');
        return prefix ? movie.starts_with(pattern.substr(0, pattern.size() - 1)) : movie == pattern;
    }

    // What the movie being drawn on this thread has handed its renderer so far.
    struct State
    {
        const Rule* rule = nullptr; // none: the movie has no rule, or nothing is being drawn
        gpu::Stretch stretch;
        bool hasMatrix = false;     // a SetMatrix since BeginShapes...
        Affine matrix;              // ...and the last one
        uint32_t vertices = 0;      // the last SetVertexData: guest address, count and stride
        uint32_t vertexCount = 0;
        uint32_t vertexStride = 0;
        bool drawingWide = false;
        // A movie that goes by pieces: its pieces, and GFx's display traversal: the sprite level (0 outside the
        // movie's root, 1 inside _level0) and the depths of the characters being displayed from the root down
        // (past kMaxPath they keep counting, unrecorded).
        std::span<const Piece> pieces;
        int level = 0;
        int length = 0;
        uint16_t path[kMaxPath] = {};
    };
    thread_local State t_state;

    // The rule of the piece being displayed: the longest whose path starts the current one; null for none.
    const Piece* CurrentPiece(const State& state)
    {
        const Piece* best = nullptr;
        size_t length = size_t(std::min<int>(state.length, int(kMaxPath)));
        for (const Piece& piece : state.pieces)
        {
            if (piece.length == 0 || piece.length > length || (best != nullptr && piece.length <= best->length))
                continue;
            if (std::equal(piece.path, piece.path + piece.length, state.path))
                best = &piece;
        }
        return best;
    }

    void EnterPiece(State& state, uint32_t depth)
    {
        if (state.length < int(kMaxPath))
            state.path[state.length] = uint16_t(depth);
        state.length++;
    }

    // A piece's matrix (stage twips) moved by its anchors in a picture of that stretch: the stage is the 16:9
    // frame in the middle of a picture 1280 * stretch.x by 720 * stretch.y stage pixels.
    Affine Anchored(Affine m, uint8_t anchors, const gpu::Stretch& stretch)
    {
        auto scaleX = [&](float k) {
            m.a *= k;
            m.b *= k;
            m.c = m.c * k + kStageMiddle * (1.0f - k);
        };
        auto scaleY = [&](float k) {
            m.d *= k;
            m.e *= k;
            m.f = m.f * k + kStageMiddleY * (1.0f - k);
        };
        if ((anchors & kAnchorCover) != 0)
        {
            float k = std::max(stretch.x, stretch.y);
            scaleX(k);
            scaleY(k);
            return m;
        }
        if ((anchors & (kAnchorExtend | kAnchorFill)) != 0)
            scaleX(stretch.x);
        if ((anchors & kAnchorFill) != 0)
            scaleY(stretch.y);
        // The margin beside or above and below the frame, in twips.
        float marginX = kStageMiddle * (stretch.x - 1.0f);
        float marginY = kStageMiddleY * (stretch.y - 1.0f);
        if ((anchors & kAnchorLeft) != 0)
            m.c -= marginX;
        if ((anchors & kAnchorRight) != 0)
            m.c += marginX;
        if ((anchors & kAnchorTop) != 0)
            m.f -= marginY;
        if ((anchors & kAnchorBottom) != 0)
            m.f += marginY;
        return m;
    }

    // A leaf of the display traversal (a shape, an edit text, a button: r3 the character, its depth at +24): the
    // last depth of its path.
    void DisplayLeaf(PPCContext& ctx, uint8_t* base, PPCFunc* original)
    {
        State& state = t_state;
        if (state.pieces.empty() || state.level < 1)
        {
            original(ctx, base);
            return;
        }
        EnterPiece(state, mem::Load32(ctx.r3.u32 + kDisplayDepth));
        original(ctx, base);
        state.length--;
    }

    // A shape's extent on the stage, in twips.
    struct Extent
    {
        float left = std::numeric_limits<float>::max();
        float right = std::numeric_limits<float>::lowest();
        float top = std::numeric_limits<float>::max();
        float bottom = std::numeric_limits<float>::lowest();
    };

    // The extent of vertices first..first + count with the current matrix.
    Extent Measure(const State& state, uint32_t first, uint32_t count)
    {
        Extent extent;
        uint32_t end = std::min(first + count, state.vertexCount);
        for (uint32_t i = first; i < end; i++)
        {
            uint32_t vertex = state.vertices + i * state.vertexStride;
            float x = int16_t(mem::Load16(vertex)), y = int16_t(mem::Load16(vertex + 2));
            float stageX = state.matrix.a * x + state.matrix.b * y + state.matrix.c;
            float stageY = state.matrix.d * x + state.matrix.e * y + state.matrix.f;
            extent.left = std::min(extent.left, stageX);
            extent.right = std::max(extent.right, stageX);
            extent.top = std::min(extent.top, stageY);
            extent.bottom = std::max(extent.bottom, stageY);
        }
        return extent;
    }

    // Where on the stage the shape the renderer is about to draw (vertices first..first + count) goes,
    // as a map of the stage; none when the movie's rule leaves it in the frame. Only fills with a
    // texture are moved, and only with the matrix the movie handed the renderer, which can be put back.
    std::optional<Affine> WidePlace(const State& state, uint32_t renderer, uint32_t first, uint32_t count)
    {
        uint32_t fill = mem::Load32(renderer + gfx::kFillMode);
        bool textured = (fill == gfx::kFillBitmap || fill == gfx::kFillGouraud) && mem::Load32(renderer + gfx::kTexture) != 0;
        bool tallPicture = state.stretch.y > 1.0f;
        // In a tall picture, the strips and panels of plain color beside a menu's bands span the stage's
        // height as well, and go to the picture's top and bottom with them.
        if (!textured && !(tallPicture && state.rule->kind == Kind::EdgeBands))
            return std::nullopt;
        // A bitmap that does not repeat would be stretched: it stays in the frame (ROAN_KEEP_SHAPES).
        if (textured && game::widescreen::KeepShapes() && mem::Load32(renderer + gfx::kWrap) != gfx::kWrapRepeat)
            return std::nullopt;
        if (!state.hasMatrix || state.vertices == 0 || first >= state.vertexCount)
            return std::nullopt;
        Extent extent = Measure(state, first, count);
        // The picture's edges on the stage.
        float pictureLeft = kStageMiddle - kStageMiddle * state.stretch.x;
        float pictureRight = kStageMiddle + kStageMiddle * state.stretch.x;
        float pictureTop = kStageMiddleY - kStageMiddleY * state.stretch.y;
        float pictureBottom = kStageMiddleY + kStageMiddleY * state.stretch.y;
        switch (state.rule->kind)
        {
        case Kind::Spread:
            if (extent.top / kTwips < state.rule->minTop || (extent.right - extent.left) / kTwips < state.rule->minWidth)
                return std::nullopt;
            return tallPicture ? MapY(0.0f, pictureTop, kStageHeight, pictureBottom)
                               : MapX(0.0f, pictureLeft, kStageWidth, pictureRight);
        case Kind::EdgeBands:
        {
            bool atLeft = extent.left <= kEdgeSlack, atRight = extent.right >= kStageWidth - kEdgeSlack;
            bool tall = extent.top <= kEdgeSlack && extent.bottom >= kStageHeight - kEdgeSlack;
            if (tallPicture)
            {
                if (tall)
                    return MapY(extent.top, pictureTop - kBandOvershoot, extent.bottom, pictureBottom + kBandOvershoot);
                return std::nullopt;
            }
            if (tall && atLeft && !atRight)
                return MapX(extent.left, pictureLeft - kBandOvershoot, extent.right, extent.right);
            if (tall && atRight && !atLeft)
                return MapX(extent.left, extent.left, extent.right, pictureRight + kBandOvershoot);
            // Art that runs past the stage's side over a band (a training's title stroke) shows its own
            // end instead of the frame's cut.
            if (extent.left < -kEdgeSlack || extent.right > kStageWidth + kEdgeSlack)
                return Affine{};
            return std::nullopt;
        }
        }
        return std::nullopt;
    }

    // Hands the renderer a matrix through its own SetMatrix, called from the hook with context ctx; the
    // call hands the floating-point mode it leaves back to ctx before returning.
    void SetMatrix(PPCContext& ctx, uint8_t* base, uint32_t renderer, const Affine& m)
    {
        game::GuestCall call(ctx, kStackGap, kScratch);
        const float words[6] = { m.a, m.b, m.c, m.d, m.e, m.f };
        for (int i = 0; i < 6; i++)
            StoreFloat(call.Scratch() + 4 * i, words[i]);
        PPCContext& callCtx = call.Context();
        callCtx.r3.u64 = renderer;
        callCtx.r4.u64 = call.Scratch();
        ORIGINAL(GFX_RENDERER_SET_MATRIX)(callCtx, base);
    }
}

void game::widescreen::BeginShapes(std::string_view movie, const gpu::Stretch& stretch, bool pieces)
{
    t_state = {};
    // A movie drawn whole (ROAN_MENU_FILL) goes by pieces or as it is: never by the shape rules below.
    if (pieces)
    {
        for (const PieceRule& rule : kPieceRules)
            if (rule.movie == movie)
            {
                t_state.pieces = rule.pieces;
                t_state.stretch = stretch;
            }
        return;
    }
    for (const Rule& rule : kRules)
        if (Matches(rule.movie, movie))
        {
            if (rule.tall || stretch.y <= 1.0f)
                t_state.rule = &rule;
            break;
        }
    t_state.stretch = stretch;
}

void game::widescreen::EndShapes()
{
    t_state = {};
}

bool game::widescreen::KeepShapes()
{
    static const bool on = [] {
        const char* value = std::getenv("ROAN_KEEP_SHAPES");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    return on;
}

bool game::widescreen::DrawingWideShape()
{
    return t_state.drawingWide;
}

// GFxSprite::Display (r3 the sprite, its depth at +24). Hooked, for a movie that goes by pieces, to follow the
// depths of the characters being displayed: a child of _level0 is a root piece, its children the next depths.
PPC_FUNC(GFX_SPRITE_DISPLAY)
{
    State& state = t_state;
    if (state.pieces.empty())
    {
        ORIGINAL(GFX_SPRITE_DISPLAY)(ctx, base);
        return;
    }
    bool piece = state.level >= 1;
    if (piece)
        EnterPiece(state, mem::Load32(ctx.r3.u32 + kDisplayDepth));
    state.level++;
    ORIGINAL(GFX_SPRITE_DISPLAY)(ctx, base);
    state.level--;
    if (piece)
        state.length--;
}

PPC_FUNC(GFX_SHAPE_DISPLAY) { DisplayLeaf(ctx, base, ORIGINAL(GFX_SHAPE_DISPLAY)); }
PPC_FUNC(GFX_TEXT_DISPLAY) { DisplayLeaf(ctx, base, ORIGINAL(GFX_TEXT_DISPLAY)); }
PPC_FUNC(GFX_BUTTON_DISPLAY) { DisplayLeaf(ctx, base, ORIGINAL(GFX_BUTTON_DISPLAY)); }

// The renderer's SetMatrix (825E8490; r3 the renderer, r4 the shape's matrix to the stage). Hooked to
// keep the matrix of a movie with rules, which DrawIndexedTriList's hook measures the shape with; and for a
// movie that goes by pieces, to move the matrix of a piece with anchors for this call (every draw of the
// piece follows it), its draws over the whole picture.
PPC_FUNC(GFX_RENDERER_SET_MATRIX)
{
    if (!t_state.pieces.empty())
    {
        const Piece* piece = CurrentPiece(t_state);
        uint32_t m = ctx.r4.u32;
        t_state.drawingWide = piece != nullptr && piece->anchors != 0 && m != 0;
        if (!t_state.drawingWide)
        {
            ORIGINAL(GFX_RENDERER_SET_MATRIX)(ctx, base);
            return;
        }
        float saved[6];
        for (int i = 0; i < 6; i++)
            saved[i] = LoadFloat(m + 4 * i);
        Affine moved = Anchored({ saved[0], saved[1], saved[2], saved[3], saved[4], saved[5] }, piece->anchors,
            t_state.stretch);
        const float words[6] = { moved.a, moved.b, moved.c, moved.d, moved.e, moved.f };
        for (int i = 0; i < 6; i++)
            StoreFloat(m + 4 * i, words[i]);
        ORIGINAL(GFX_RENDERER_SET_MATRIX)(ctx, base);
        for (int i = 0; i < 6; i++)
            StoreFloat(m + 4 * i, saved[i]);
        return;
    }
    if (t_state.rule != nullptr)
    {
        uint32_t m = ctx.r4.u32;
        t_state.matrix = { LoadFloat(m), LoadFloat(m + 4), LoadFloat(m + 8), LoadFloat(m + 12), LoadFloat(m + 16), LoadFloat(m + 20) };
        t_state.hasMatrix = true;
    }
    ORIGINAL(GFX_RENDERER_SET_MATRIX)(ctx, base);
}

// The renderer's SetVertexData (825E9130; r3 the renderer, r4 the vertices, r5 their count, r6 the
// format). Hooked to keep where the vertices of a movie with rules are: GFx's own copy, which stays
// while the shapes that use it are drawn.
PPC_FUNC(GFX_RENDERER_SET_VERTICES)
{
    if (t_state.rule != nullptr)
    {
        uint32_t format = ctx.r6.u32;
        t_state.vertices = ctx.r4.u32;
        t_state.vertexCount = ctx.r5.u32;
        t_state.vertexStride = format == gfx::kVertexXY ? 4 : format == gfx::kVertexXYColor ? 8 : format == gfx::kVertexXYColorFactor ? 12 : 0;
        if (t_state.vertexStride == 0)
            t_state.vertices = 0;
    }
    ORIGINAL(GFX_RENDERER_SET_VERTICES)(ctx, base);
}

// The renderer's DrawIndexedTriList (825E8060; r3 the renderer, r4 the base vertex, r5 the first, r6
// the count, r7 the first index, r8 the triangles): one fill of a shape, with the last SetMatrix. Hooked
// to draw a chosen shape at its place in the wide picture: its matrix mapped there and, for a repeating
// bitmap, texture coordinates made from that place, both put back after the draw.
PPC_FUNC(GFX_RENDERER_DRAW_SHAPE)
{
    State& state = t_state;
    uint32_t renderer = ctx.r3.u32;
    std::optional<Affine> place;
    if (state.rule != nullptr)
        place = WidePlace(state, renderer, ctx.r4.u32 + ctx.r5.u32, ctx.r6.u32);
    if (!place)
    {
        ORIGINAL(GFX_RENDERER_DRAW_SHAPE)(ctx, base);
        return;
    }
    Affine shape = state.matrix;
    bool repeats = mem::Load32(renderer + gfx::kWrap) == gfx::kWrapRepeat;
    Affine texture = LoadTexture(renderer);
    SetMatrix(ctx, base, renderer, Compose(*place, shape));
    if (repeats)
        StoreTexture(renderer, Compose(texture, Compose(Inverse(shape), Compose(*place, shape))));
    state.drawingWide = true;
    ORIGINAL(GFX_RENDERER_DRAW_SHAPE)(ctx, base);
    state.drawingWide = false;
    if (repeats)
        StoreTexture(renderer, texture);
    SetMatrix(ctx, base, renderer, shape);
}
