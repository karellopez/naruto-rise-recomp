// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// The picture in a window wider or taller than 16:9. The guest still renders 1280x720, which the
// present stretches over the window (gpu::PictureStretch). Here the game squeezes what it draws by
// the same amount, so that it comes out with its own proportions: the cameras see a wider field (a
// wide picture) or a taller one at the same width (a tall picture), and the interface's movies,
// images, texts and videos keep their shape in a 16:9 frame of the picture, except the ones made to
// span the screen, which stay stretched over it. Inside some framed movies, the shapes made to span
// the screen (a dialogue's box) go over it too (widescreen_shapes.cpp).

#include "game/widescreen.h"

#include "game/addresses.h"
#include "game/guest_call.h"
#include "game/widescreen_shapes.h"
#include "gpu/gpu.h"
#include "gpu/guest/addresses.h"
#include "kernel/kernel.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

DECLARE_ORIGINAL(JADE_CAMERA_ASSIGN);
DECLARE_ORIGINAL(JADE_INTERFACE_PLACE);
DECLARE_ORIGINAL(JADE_INTERFACE_MOVIE_DRAW);
DECLARE_ORIGINAL(JADE_INTERFACE_IMAGE_DRAW);
DECLARE_ORIGINAL(JADE_INTERFACE_TEXT_DRAW);
DECLARE_ORIGINAL(JADE_VIDEO_QUAD);
DECLARE_ORIGINAL(JADE_VERTEX_ALLOCATE);
DECLARE_ORIGINAL(JADE_RECORD_SUBMIT);
DECLARE_ORIGINAL(JADE_RECORD_DRAW);
PPC_EXTERN_FUNC(D3D_CLEAR);

namespace
{
    namespace jade = game::jade;

    // How a movie of the interface is drawn in a wide or tall picture.
    enum class Shape
    {
        Centered,  // with its own proportions, in a 16:9 frame at the middle, clipped to that frame
        Edges,     // likewise, its left half in a frame at the left edge and its right half in one at the
                   // right; in a tall picture its top half against the top edge and its bottom half against
                   // the bottom one
        Filled,    // with its own proportions, enlarged to span the picture, its top and bottom (a tall
                   // picture: its sides) cut off
        Stretched, // over the whole picture, as wide and tall as the present makes it
        Top,       // a tall picture's: as Centered, in a 16:9 frame against the picture's top edge
        Bottom,    // likewise, against its bottom edge
        Open,      // as Centered, without the frame's clip: the art the movie has past its stage shows around it
        OpenLeft,  // as Open, its frame against the picture's left edge (a wide picture's; the middle of a tall one)
        Kept,      // with its own proportions about the middle of its own placement, unclipped: an effect placed
                   // over a fighter, or over the screen, keeps its place and its shape
    };

    // A movie by its name in lower case with backslashes; a final '*' stands for any ending.
    struct Rule
    {
        std::string_view name;
        Shape shape;
    };

    // The movies that are not centered. Everything else is: menus, dialogues, portraits, messages,
    // the rest of the HUD.
    constexpr Rule kRules[] = {
        // Covers of the whole screen, which have no shape to keep.
        { "black_fade", Shape::Stretched },
        { "blackscreen", Shape::Stretched },
        { "fadeinout", Shape::Stretched },
        { "fadetoblack", Shape::Stretched },
        { "white_fade", Shape::Stretched },
        { "white_flash", Shape::Stretched },
        { "wipe_*", Shape::Stretched },
        { "speedlines_*", Shape::Stretched },
        { "damage", Shape::Stretched },
        { "scriptedevent\\blackstripes", Shape::Stretched },
        { "rage\\rageblackoverlay", Shape::Stretched },
        { "kosystem\\ko_flash", Shape::Stretched },
        // The start of a fight and its pause: bands and a shade drawn from one edge of the screen to
        // the other, around art that sits against them.
        { "hud_fight_start_*", Shape::Stretched },
        { "menu\\menu_fightpause", Shape::Stretched },
        // Placed by the scripts on a fighter's position on the screen, which is already the squeezed one.
        { "hud_handseals", Shape::Stretched },
        { "chakracharge", Shape::Stretched },
        // The open world's button panel, at the right edge of the screen.
        { "controlpanel", Shape::Edges },
        // The pictures of a jutsu: flashes and drawings over the whole screen, in front of the scene
        // or behind the fighters.
        { "8trigrams64palms_*", Shape::Filled },
        { "armorofsand", Shape::Filled },
        { "chidori_*", Shape::Filled },
        { "death_forseeing", Shape::Filled },
        { "fireball_*", Shape::Filled },
        { "gaara_transition", Shape::Filled },
        { "haku_*", Shape::Filled },
        { "kakashi_transition*", Shape::Filled },
        { "kiba_*", Shape::Filled },
        { "orochimaru_transition", Shape::Filled },
        { "sexy_*", Shape::Filled },
        { "shadowrep_*", Shape::Filled },
        { "sharingan_*", Shape::Filled },
        { "summoning", Shape::Filled },
        { "zabuza_transition", Shape::Filled },
        // The same for the characters of the downloadable packs.
        { "choji_transition", Shape::Filled },
        { "jiraiya_needle", Shape::Filled },
        { "sarutobi_transition", Shape::Filled },
        { "shikamaru_transition", Shape::Filled },
        { "temari_transition", Shape::Filled },
    };

    // The movies whose shape differs in a picture taller than 16:9 from kRules'. The frame has the
    // picture's width there, so the HUD's bands still go from side to side.
    constexpr Rule kTallRules[] = {
        // The start of a fight and its pause: their bands and shade cover the picture, and the art
        // against them keeps its shape, a little larger, with the picture's sides cut off.
        { "hud_fight_start_*", Shape::Filled },
        { "menu\\menu_fightpause", Shape::Filled },
        // The status HUDs (the open world's and the fighters'), whose effects run down from the bars,
        // and the open world's button panel, at the top; its map, at the bottom right corner.
        { "hud53", Shape::Top },
        { "controlpanel", Shape::Top },
        { "minimap", Shape::Bottom },
    };

    // ROAN_MENU_FILL (default on; =0: as before): the movies of the title, the menus and the loading screens in a
    // picture wider or taller than 16:9, as the previous port (ReXGlue) shows them, nothing stretched: their art
    // past the stage around the 16:9 frame, the backgrounds enlarged alike on both axes to cover the picture and
    // some pieces moved to its edges (widescreen_shapes.cpp), the menus' panels against the left edge of a wide
    // picture.
    bool MenuFill()
    {
        static const bool on = [] {
            const char* value = std::getenv("ROAN_MENU_FILL");
            return value == nullptr || std::strcmp(value, "0") != 0;
        }();
        return on;
    }

    constexpr Rule kFillRules[] = {
        { "menu\\loadingnoloc", Shape::Open },
        { "menu\\pressstart", Shape::Open },
        { "menu\\mainmenu_background", Shape::Open },
        { "menu\\menu", Shape::OpenLeft },
        { "menu\\menu_singleplayer", Shape::OpenLeft },
        { "menu\\menu_fightmode", Shape::OpenLeft },
        { "menu\\menu_fightoptionmenu", Shape::OpenLeft },
        { "menu\\menu_playerselection", Shape::OpenLeft },
        { "menu\\menu_characterselection", Shape::Open },
        { "menu\\menu_arenaselection", Shape::Open },
        { "menu\\genericwindow", Shape::Open },
        { "loading_*", Shape::Open },
        // The pause menu, the saves and the game's options over their paper: legacy shows their bands' and
        // paper's own art past the stage, and the paper's plain fill over the picture.
        { "menu\\menu_ingamebackground", Shape::Open },
        { "menu\\menu_pause", Shape::Open },
        { "menu\\menu_savegame", Shape::Open },
        { "menu\\menu_option", Shape::Open },
    };

    // ROAN_KEEP_SHAPES (default on; =0: as before): no movie with art of its own is stretched on one axis. The
    // covers of the whole screen that are art (a flash, the wipes) are enlarged alike on both axes to cover the
    // picture (as the previous port does), the effects placed over the screen or a fighter keep their shape about
    // their own middle (as the previous port draws them), the start of a fight and its pause cover a wide picture
    // as a tall one, and the fighters' HUDs of a wide picture go to its edges in halves; widescreen_shapes.cpp
    // moves only plain fills and repeating bitmaps. Only the plain covers (fades, black screens, the cutscenes'
    // black stripes) are still spread over the picture.
    constexpr Rule kKeptRules[] = {
        { "white_flash", Shape::Filled },
        { "wipe_*", Shape::Filled },
        { "speedlines_*", Shape::Kept },
        { "damage", Shape::Kept },
        { "kosystem\\ko_flash", Shape::Kept },
        { "hud_handseals", Shape::Kept },
        { "chakracharge", Shape::Kept },
        { "hud_fight_start_*", Shape::Filled },
        { "menu\\menu_fightpause", Shape::Filled },
    };

    // The HUD with the portrait and the bars, on a band that runs to the edge of the screen. The open
    // world shows one, which goes to the picture's edges; a fight shows one per fighter, with bands
    // from edge to edge, so those stay stretched in a wide picture (kTallRules has a tall one's).
    constexpr std::string_view kStatusHud = "hud53";
    constexpr uint32_t kFightHuds = 2;

    // A part of the screen, in shares of its width and height: what a placement of the interface holds.
    struct Frame
    {
        float left = 0.0f;
        float top = 0.0f;
        float width = 1.0f;
        float height = 1.0f;
    };

    // What the item being drawn on this thread still has to get.
    struct Item
    {
        bool framed = false;         // the next placement goes inside frame
        Frame frame;
        bool unlessCovering = false; // ...unless that placement spans the screen's width
        bool clipped = false;        // the records submitted are marked with clip
        gpu::DrawClip clip;
        bool kept = false;           // the next placement keeps its proportions about its own middle in a picture
        gpu::Stretch keptStretch;    // of that stretch, instead of going inside frame
    };

    // The draw records of a packet that are clipped: ranges of addresses, in the order they were filled.
    struct Marks
    {
        struct Range
        {
            uint32_t begin = 0;
            uint32_t end = 0;
            gpu::DrawClip clip;
            bool blackOutside = false; // the target is cleared to black outside clip before the draw
        };
        std::vector<Range> ranges;
    };

    // The render target the interface and the videos are drawn into, in the guest's pixels.
    constexpr int32_t kTargetWidth = 1280;
    constexpr int32_t kTargetHeight = 720;
    // ClearF's flag for render target 0.
    constexpr uint32_t kClearTarget0 = 1;
    // The guest stack ClearF runs on when JADE_RECORD_DRAW's hook calls it (GuestCall): this far below
    // the hook caller's frame, with its rectangle and color above its own frame.
    constexpr uint32_t kStackGap = 256;
    constexpr uint32_t kScratch = 128;

    thread_local Item t_item;
    // Inside JADE_VIDEO_QUAD: the vertices it allocated.
    thread_local bool t_videoQuad = false;
    thread_local uint32_t t_videoVertices = 0;

    // One per packet of the renderer. A packet's marks are written by the thread that builds it and
    // read by the render thread once it is handed over, never at the same time.
    Marks g_marks[jade::renderer::kPacketCount];
    // The stretch the packet being built is drawn for: gpu::PictureStretch at the last hand-off, so
    // that the camera and every item of a packet agree while the window is being resized.
    std::atomic<gpu::Stretch> g_stretch{ gpu::Stretch{} };

    bool IsStretched(const gpu::Stretch& stretch)
    {
        return stretch != gpu::Stretch{};
    }

    float LoadFloat(uint32_t address)
    {
        return std::bit_cast<float>(mem::Load32(address));
    }

    void StoreFloat(uint32_t address, float value)
    {
        mem::Store32(address, std::bit_cast<uint32_t>(value));
    }

    // The marks of a packet of the renderer; null for any other address.
    Marks* MarksOf(uint32_t packet)
    {
        uint32_t offset = packet - mem::Load32(jade::kRenderer);
        uint32_t index = offset / jade::renderer::kPacketSize;
        if (index >= jade::renderer::kPacketCount || offset % jade::renderer::kPacketSize != 0)
            return nullptr;
        return &g_marks[index];
    }

    // A movie item's name as the rules write it; empty when it has none in 8-bit characters.
    std::string MovieName(uint32_t item)
    {
        uint32_t name = item + jade::interface_item::kMovieName;
        uint32_t characters = mem::Load32(name);
        if (characters == 0 || (mem::Load32(name + jade::interface_item::kNameFlags) & jade::interface_item::kNameWide) != 0)
            return {};
        std::string text = mem::String(characters);
        for (char& c : text)
            c = c == '/' ? '\\' : (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
        return text;
    }

    // How many status HUDs the interface manager shows. Inside its draw, which holds its lock.
    uint32_t StatusHudsShown()
    {
        using namespace jade::interface_item;
        uint32_t manager = mem::Load32(jade::kEffects);
        uint32_t groups = mem::Load32(manager + jade::interface_manager::kGroups);
        uint32_t shown = 0;
        for (uint32_t g = 0, groupCount = mem::Load32(manager + jade::interface_manager::kGroupCount); g < groupCount; g++)
        {
            uint32_t group = mem::Load32(groups + 4 * g);
            if (group == 0 || (mem::Load32(group + kFlags) & kShown) != kShown)
                continue;
            uint32_t items = mem::Load32(group + kGroupItems);
            for (uint32_t i = 0, itemCount = mem::Load32(group + kGroupItemCount); i < itemCount; i++)
            {
                uint32_t item = mem::Load32(items + 4 * i);
                if (item != 0 && mem::Load32(item + kVtable) == kMovieVtable && (mem::Load32(item + kFlags) & kShown) == kShown &&
                    mem::Load32(item + kMovie) != 0 && MovieName(item) == kStatusHud)
                    shown++;
            }
        }
        return shown;
    }

    bool Matches(const Rule& rule, std::string_view movie)
    {
        bool prefix = rule.name.ends_with('*');
        std::string_view name = prefix ? rule.name.substr(0, rule.name.size() - 1) : rule.name;
        return prefix ? movie.starts_with(name) : movie == name;
    }

    // The shape of a movie about to be drawn in a picture of that stretch.
    Shape ShapeOf(std::string_view movie, const gpu::Stretch& stretch)
    {
        bool tall = stretch.y > 1.0f;
        if (MenuFill())
            for (const Rule& rule : kFillRules)
                if (Matches(rule, movie))
                    return rule.shape;
        if (tall)
            for (const Rule& rule : kTallRules)
                if (Matches(rule, movie))
                    return rule.shape;
        if (game::widescreen::KeepShapes())
            for (const Rule& rule : kKeptRules)
                if (Matches(rule, movie))
                    return rule.shape;
        if (movie == kStatusHud)
            return StatusHudsShown() >= kFightHuds && !game::widescreen::KeepShapes() ? Shape::Stretched : Shape::Edges;
        for (const Rule& rule : kRules)
            if (Matches(rule, movie))
                return rule.shape;
        return Shape::Centered;
    }

    // The 16:9 frame of a picture of that stretch, as far into the margin the picture has beside or
    // above and below one as the given shares of it: 0 at the left or top edge, 0.5 at the middle, 1
    // at the right or bottom edge.
    Frame NarrowFrame(const gpu::Stretch& stretch, float margin)
    {
        return { (1.0f - 1.0f / stretch.x) * margin, (1.0f - 1.0f / stretch.y) * margin, 1.0f / stretch.x,
            1.0f / stretch.y };
    }

    // A frame as a clip of the viewport.
    gpu::DrawClip ClipOf(const Frame& frame)
    {
        return { frame.left, frame.left + frame.width, frame.top, frame.top + frame.height };
    }

    // Whether the video quad JADE_VIDEO_QUAD wrote spans the screen (clip space, before the squeeze)
    // along the axis the picture is stretched: a video that fills the screen, as the cutscenes and the
    // memory clips do.
    bool VideoSpansScreen(bool tall)
    {
        float low = 1.0f, high = -1.0f;
        for (uint32_t i = 0; i < jade::video_quad::kVertices; i++)
        {
            float v = LoadFloat(t_videoVertices + jade::video_quad::kStride * i + (tall ? 4 : 0));
            low = std::min(low, v);
            high = std::max(high, v);
        }
        return low <= -0.99f && high >= 0.99f;
    }

    // Clears the device's render target to black outside a part of it, through the title's own ClearF:
    // what the game draws behind a video is hidden by it in a 16:9 picture, and must stay hidden beside
    // it in a wide one, or above and below it in a tall one. On the render thread, from
    // JADE_RECORD_DRAW's hook.
    void ClearOutside(PPCContext& ctx, uint8_t* base, const gpu::DrawClip& keep)
    {
        uint32_t device = mem::Load32(mem::Load32(jade::kDeviceLock) + jade::device_lock::kDevice);
        int32_t left = int32_t(std::lround(kTargetWidth * keep.left));
        int32_t right = int32_t(std::lround(kTargetWidth * keep.right));
        int32_t top = int32_t(std::lround(kTargetHeight * keep.top));
        int32_t bottom = int32_t(std::lround(kTargetHeight * keep.bottom));
        const int32_t bands[4][4] = { { 0, 0, left, kTargetHeight }, { right, 0, kTargetWidth, kTargetHeight },
            { left, 0, right, top }, { left, bottom, right, kTargetHeight } };
        game::GuestCall call(ctx, kStackGap, kScratch);
        uint32_t color = call.Scratch();
        uint32_t rect = color + 16;
        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        for (uint32_t i = 0; i < 4; i++)
            StoreFloat(color + 4 * i, black[i]);
        for (const auto& band : bands)
        {
            if (band[2] <= band[0] || band[3] <= band[1])
                continue;
            for (uint32_t i = 0; i < 4; i++)
                mem::Store32(rect + 4 * i, uint32_t(band[i]));
            PPCContext& clear = call.Context();
            clear.r3.u64 = device;
            clear.r4.u64 = kClearTarget0;
            clear.r5.u64 = rect;
            clear.r6.u64 = color;
            clear.f1.f64 = 0.0;
            clear.r8.u64 = 0;
            D3D_CLEAR(clear, base);
        }
    }

    // Draws an item inside a frame instead of the whole screen. With a clip, the draws it submits are
    // clipped to it.
    void DrawFramed(PPCContext& ctx, uint8_t* base, PPCFunc* original, const Frame& frame, bool unlessCovering = false,
        const gpu::DrawClip* clip = nullptr)
    {
        t_item = { true, frame, unlessCovering, clip != nullptr, clip != nullptr ? *clip : gpu::DrawClip{} };
        original(ctx, base);
        t_item = {};
    }
}

void game::widescreen::PacketHanded()
{
    uint32_t renderer = mem::Load32(jade::kRenderer);
    if (Marks* marks = MarksOf(renderer + jade::renderer::kPacketSize * mem::Load32(renderer + jade::renderer::kBuiltPacket)))
        marks->ranges.clear();
    g_stretch.store(gpu::PictureStretch(), std::memory_order_relaxed);
}

// CAM_AssignCameraToDevice (82584860; r3 the screen format, r4 the camera, r5 and r6 the device's width
// and height): from the screen ratio (height over width, 0.5625 for the 16:9 the game always sets) and
// the field of view, which is vertical, it writes the camera's size on the device and the factors the
// projection (820E8600), the culling and the screen positions of world points are built from. The
// view block calls it for the display's camera before each display. Hooked to narrow what the camera
// draws by the stretch: the horizontal factor, and the ratio the camera keeps for the items that size
// themselves by it, as if the screen ratio were the window's. The game's own table of ratios
// (826F50FC) would do the same, but it also shrinks the camera's size on the device to a band, and the
// interface places itself by that size. In a tall picture the vertical factor is narrowed instead, so
// that the camera keeps the horizontal field of a 16:9 screen and sees more above and below (Vert+).
PPC_FUNC(JADE_CAMERA_ASSIGN)
{
    uint32_t camera = ctx.r4.u32;
    ORIGINAL(JADE_CAMERA_ASSIGN)(ctx, base);
    gpu::Stretch stretch = g_stretch.load(std::memory_order_relaxed);
    if (!IsStretched(stretch) || (mem::Load32(camera + jade::camera::kFlags) & jade::camera::kFlagPerspective) == 0)
        return;
    StoreFloat(camera + jade::camera::kFactorX, LoadFloat(camera + jade::camera::kFactorX) / stretch.x);
    StoreFloat(camera + jade::camera::kFactorY, LoadFloat(camera + jade::camera::kFactorY) / stretch.y);
    StoreFloat(camera + jade::camera::kScreenRatio,
        LoadFloat(camera + jade::camera::kScreenRatio) * stretch.y / stretch.x);
}

// The placement of an interface item (820C3A58; r3 the result, r4 the item's own, r5 the one it is
// in): every draw of the interface starts with it, and a movie's draw calls it a second time for the
// movie inside the item. Hooked to put the first placement of a framed item inside its frame, which
// the placements inside it then follow.
PPC_FUNC(JADE_INTERFACE_PLACE)
{
    uint32_t placement = ctx.r3.u32;
    ORIGINAL(JADE_INTERFACE_PLACE)(ctx, base);
    if (!t_item.framed)
        return;
    t_item.framed = false;
    const Frame& frame = t_item.frame;
    float left = LoadFloat(placement + jade::placement::kLeft);
    float width = LoadFloat(placement + jade::placement::kWidth);
    float top = LoadFloat(placement + jade::placement::kTop);
    float height = LoadFloat(placement + jade::placement::kHeight);
    if (t_item.kept)
    {
        // Its own proportions about its own middle.
        const gpu::Stretch& stretch = t_item.keptStretch;
        StoreFloat(placement + jade::placement::kLeft, left + width * (1.0f - 1.0f / stretch.x) / 2);
        StoreFloat(placement + jade::placement::kWidth, width / stretch.x);
        StoreFloat(placement + jade::placement::kTop, top + height * (1.0f - 1.0f / stretch.y) / 2);
        StoreFloat(placement + jade::placement::kHeight, height / stretch.y);
        return;
    }
    // Spanning the screen along the axis the frame is narrower on.
    bool covering = frame.width < 1.0f ? left <= 0.0f && left + width >= 1.0f : top <= 0.0f && top + height >= 1.0f;
    if (t_item.unlessCovering && covering)
        return;
    StoreFloat(placement + jade::placement::kLeft, frame.left + frame.width * left);
    StoreFloat(placement + jade::placement::kWidth, frame.width * width);
    StoreFloat(placement + jade::placement::kTop, frame.top + frame.height * top);
    StoreFloat(placement + jade::placement::kHeight, frame.height * height);
}

// The draw of a Flash movie item (826A42B8; r3 the item, r4 the placement it is in): it places the
// item and displays its movie (826B03E0), which only draws; the movie advances in the item's update.
// Hooked to draw the movie with the shape its name asks for; a movie that goes to the edges is drawn
// twice, a half each time.
PPC_FUNC(JADE_INTERFACE_MOVIE_DRAW)
{
    gpu::Stretch stretch = g_stretch.load(std::memory_order_relaxed);
    std::string movie = !IsStretched(stretch) ? std::string() : MovieName(ctx.r3.u32);
    Shape shape = !IsStretched(stretch) ? Shape::Stretched : ShapeOf(movie, stretch);
    switch (shape)
    {
    case Shape::Stretched:
        ORIGINAL(JADE_INTERFACE_MOVIE_DRAW)(ctx, base);
        break;
    case Shape::Filled:
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_MOVIE_DRAW),
            { (1.0f - stretch.y) / 2, (1.0f - stretch.x) / 2, stretch.y, stretch.x });
        break;
    case Shape::Centered:
    {
        Frame frame = NarrowFrame(stretch, 0.5f);
        gpu::DrawClip clip = ClipOf(frame);
        game::widescreen::BeginShapes(movie, stretch);
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_MOVIE_DRAW), frame, false, &clip);
        game::widescreen::EndShapes();
        break;
    }
    case Shape::Open:
    case Shape::OpenLeft:
    {
        Frame frame = NarrowFrame(stretch, 0.5f);
        if (shape == Shape::OpenLeft)
            frame.left = 0.0f;
        game::widescreen::BeginShapes(movie, stretch, true);
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_MOVIE_DRAW), frame);
        game::widescreen::EndShapes();
        break;
    }
    case Shape::Kept:
        t_item = {};
        t_item.framed = true;
        t_item.kept = true;
        t_item.keptStretch = stretch;
        ORIGINAL(JADE_INTERFACE_MOVIE_DRAW)(ctx, base);
        t_item = {};
        break;
    case Shape::Top:
    case Shape::Bottom:
    {
        // At the top or the bottom of a tall picture (a wide one has no margin above and below).
        Frame frame = NarrowFrame(stretch, shape == Shape::Top ? 0.0f : 1.0f);
        gpu::DrawClip clip = ClipOf(frame);
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_MOVIE_DRAW), frame, false, &clip);
        break;
    }
    case Shape::Edges:
    {
        // The first half: the left one in a wide picture, the top one in a tall one.
        PPCRegister item = ctx.r3, placement = ctx.r4;
        Frame frame = NarrowFrame(stretch, 0.0f);
        gpu::DrawClip clip = ClipOf(frame);
        if (stretch.x > 1.0f)
            clip.right = frame.width / 2;
        else
            clip.bottom = frame.height / 2;
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_MOVIE_DRAW), frame, false, &clip);
        ctx.r3 = item;
        ctx.r4 = placement;
        frame = NarrowFrame(stretch, 1.0f);
        clip = ClipOf(frame);
        if (stretch.x > 1.0f)
            clip.left = 1.0f - frame.width / 2;
        else
            clip.top = 1.0f - frame.height / 2;
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_MOVIE_DRAW), frame, false, &clip);
        break;
    }
    }
}

// The draw of an image item (8264F1A0; r3 the item, r4 the placement it is in): one quad, plain or
// with a texture (a save's thumbnail). Hooked to center it, unless it spans the screen (a fade).
PPC_FUNC(JADE_INTERFACE_IMAGE_DRAW)
{
    gpu::Stretch stretch = g_stretch.load(std::memory_order_relaxed);
    if (!IsStretched(stretch))
        ORIGINAL(JADE_INTERFACE_IMAGE_DRAW)(ctx, base);
    else
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_IMAGE_DRAW), NarrowFrame(stretch, 0.5f), true);
}

// The draw of a text item (8264F768; r3 the item, r4 the placement it is in). Hooked to center it.
PPC_FUNC(JADE_INTERFACE_TEXT_DRAW)
{
    gpu::Stretch stretch = g_stretch.load(std::memory_order_relaxed);
    if (!IsStretched(stretch))
        ORIGINAL(JADE_INTERFACE_TEXT_DRAW)(ctx, base);
    else
        DrawFramed(ctx, base, ORIGINAL(JADE_INTERFACE_TEXT_DRAW), NarrowFrame(stretch, 0.5f));
}

// The frame of a Bink video as a quad (820EC008; r3 the video), from the draw of a video item
// (82650580): four vertices in clip space, from the frame's size and position in device pixels,
// written into vertex memory it takes from JADE_VERTEX_ALLOCATE and drawn by the record it submits.
// Hooked to squeeze the quad towards the middle of the screen: the record is drawn only after the
// packet is handed over, so the vertices can still be changed.
PPC_FUNC(JADE_VIDEO_QUAD)
{
    gpu::Stretch stretch = g_stretch.load(std::memory_order_relaxed);
    if (!IsStretched(stretch))
    {
        ORIGINAL(JADE_VIDEO_QUAD)(ctx, base);
        return;
    }
    t_videoQuad = true;
    t_videoVertices = 0;
    ORIGINAL(JADE_VIDEO_QUAD)(ctx, base);
    t_videoQuad = false;
    if (t_videoVertices == 0)
        return;
    for (uint32_t i = 0; i < jade::video_quad::kVertices; i++)
    {
        uint32_t x = t_videoVertices + jade::video_quad::kStride * i;
        StoreFloat(x, LoadFloat(x) / stretch.x);
        StoreFloat(x + 4, LoadFloat(x + 4) / stretch.y);
    }
}

// Room for a geometry's vertices in the frame's vertex memory (82101C00; returns its address).
// Hooked to tell JADE_VIDEO_QUAD's hook where the quad it asked for is.
PPC_FUNC(JADE_VERTEX_ALLOCATE)
{
    ORIGINAL(JADE_VERTEX_ALLOCATE)(ctx, base);
    if (t_videoQuad)
        t_videoVertices = ctx.r3.u32;
}

// The submission of the draw record being filled (820E7D40; r3 the packet): every draw the engine
// asks for ends here. Hooked to mark the records of a movie drawn in a frame, whose art runs past it,
// except the shapes widescreen_shapes.cpp draws over the whole picture; and the record of a video
// that fills the screen, to be drawn on black beside (or above and below) the 16:9 frame it is
// squeezed into.
PPC_FUNC(JADE_RECORD_SUBMIT)
{
    Marks::Range mark;
    bool marked = false;
    if (t_item.clipped && !game::widescreen::DrawingWideShape())
    {
        mark.clip = t_item.clip;
        marked = true;
    }
    else if (t_videoQuad && t_videoVertices != 0 && VideoSpansScreen(g_stretch.load(std::memory_order_relaxed).y > 1.0f))
    {
        mark.clip = ClipOf(NarrowFrame(g_stretch.load(std::memory_order_relaxed), 0.5f));
        mark.blackOutside = true;
        marked = true;
    }
    uint32_t record = marked ? mem::Load32(ctx.r3.u32 + jade::packet::kCurrentRecord) : 0;
    Marks* marks = record != 0 ? MarksOf(ctx.r3.u32) : nullptr;
    if (marks != nullptr)
    {
        Marks::Range* last = marks->ranges.empty() ? nullptr : &marks->ranges.back();
        if (last != nullptr && last->end == record && last->clip == mark.clip && last->blackOutside == mark.blackOutside)
            last->end += jade::packet::kRecordSize;
        else
        {
            mark.begin = record;
            mark.end = record + jade::packet::kRecordSize;
            marks->ranges.push_back(mark);
        }
    }
    ORIGINAL(JADE_RECORD_SUBMIT)(ctx, base);
}

// The device's draw of a record (821024A8; r3 the packet, r4 the record), on the render thread: the
// one place the engine's draws reach the device from. Hooked to clip the draws of the marked records,
// and to clear the screen beside a video to black first.
PPC_FUNC(JADE_RECORD_DRAW)
{
    const Marks* marks = MarksOf(ctx.r3.u32);
    if (marks != nullptr)
    {
        uint32_t record = ctx.r4.u32;
        for (const Marks::Range& range : marks->ranges)
        {
            if (record < range.begin || record >= range.end)
                continue;
            if (range.blackOutside)
                ClearOutside(ctx, base, range.clip);
            gpu::SetDrawClip(range.clip);
            ORIGINAL(JADE_RECORD_DRAW)(ctx, base);
            gpu::SetDrawClip({});
            return;
        }
    }
    ORIGINAL(JADE_RECORD_DRAW)(ctx, base);
}
