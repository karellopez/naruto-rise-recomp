// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// Counts of the packets handed to the Jade render thread and drawn by it, and the hold of its drawing
// (render_packets.h).

#include "game/render_packets.h"

#include "game/addresses.h"
#include "game/guest_call.h"
#include "game/widescreen.h"
#include "kernel/kernel.h"
#include "log.h"
#include "memory.h"

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>

DECLARE_ORIGINAL(JADE_HAND_PACKET);
DECLARE_ORIGINAL(JADE_DRAW_PACKET);
DECLARE_ORIGINAL(JADE_DEVICE_LOCK);
DECLARE_ORIGINAL(JADE_DEVICE_UNLOCK);
DECLARE_ORIGINAL(JADE_PACKET_INIT);
PPC_EXTERN_FUNC(JADE_RECORD_INIT);

namespace game
{
    namespace
    {
        // JADE_RECORD_INIT's guest stack (it uses none): below the hook caller's frame.
        constexpr uint32_t kInitStackGap = 256;
        std::atomic<uint64_t> g_handed{ 0 };
        std::atomic<uint64_t> g_read{ 0 };
        std::atomic<uint64_t> g_drawn{ 0 };
        std::atomic<bool> g_hold{ false };
        std::atomic<kernel::GuestThread*> g_renderThread{ nullptr }; // the thread that draws the packets
        std::atomic<kernel::GuestThread*> g_handThread{ nullptr };   // the thread that handed the last packet
        // The thread inside JADE_HAND_PACKET, else null. The render thread can start the packet before
        // the hand-off returns and g_handed counts it, so a hand-off in progress counts as pending.
        std::atomic<kernel::GuestThread*> g_handing{ nullptr };
        std::atomic<bool> g_driftLogged{ false };
        std::mutex g_mutex; // pairs with g_readChanged, g_drawnChanged and g_holdChanged
        std::condition_variable g_readChanged;
        std::condition_variable g_drawnChanged;
        std::condition_variable g_holdChanged;

        // The draw records of a packet. The game gives each of the two packets an array of 3200 records
        // (224 bytes each), and its record allocator (820FBCE0) takes the next one without testing the
        // array's end: a frame of more than 3200 draws writes its last records past the array, over the
        // heap blocks that follow it (the scene manager's nodes, game objects, their modifiers), and the
        // render thread then draws records that their blocks' owners rewrote. The console's frames stayed
        // under it; here a picture wider or taller than 16:9 puts more of the world in view, and the first
        // frames after a load draw more still (seen: 3388 records in a 16:10 picture; the game's code then
        // called address 0, or a heap address, one or two frames later). Each packet gets an array of
        // kRecordCapacity records instead, made and initialized as the game makes its own; the game's
        // array stays allocated and unused (given back before a second initialization of the packet, so
        // the game frees its own block). ROAN_RECORD_ARRAYS=0: the game's 3200, as before.
        constexpr uint32_t kRecordCapacity = 16384;

        struct RecordArrays
        {
            uint32_t packet = 0;
            uint32_t game = 0; // the game's array (records, after its header)
            uint32_t ours = 0; // ours
        };
        std::mutex g_recordMutex;
        std::array<RecordArrays, 4> g_recordArrays{};
        std::atomic<uint32_t> g_recordsLogged{ jade::packet::kGameRecordCapacity };

        bool RecordArraysOn()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_RECORD_ARRAYS");
                bool enabled = value == nullptr || std::strcmp(value, "0") != 0;
                if (!enabled)
                    Log("render packets: the game's draw record arrays (ROAN_RECORD_ARRAYS=0)");
                return enabled;
            }();
            return on;
        }

        // The packet's array, made as 820FB088 makes the game's: the header's count, then each record's
        // fields as its loop sets them and JADE_RECORD_INIT.
        uint32_t MakeRecordArray(PPCContext& ctx, uint8_t* base)
        {
            using namespace jade::packet;
            uint32_t block = mem::Alloc(mem::Heap::Virtual, kRecordArrayHeader + kRecordCapacity * kRecordSize, 128);
            if (block == 0)
                return 0;
            mem::Store32(block, kRecordCapacity);
            uint32_t records = block + kRecordArrayHeader;
            game::GuestCall call(ctx, kInitStackGap, 0);
            for (uint32_t i = 0; i < kRecordCapacity; i++)
            {
                uint32_t record = records + i * kRecordSize;
                for (uint32_t offset : { 28u, 32u, 36u, 40u, 44u, 164u, 168u })
                    mem::Store32(record + offset, 0);
                mem::Store32(record + 4, 0xFFFFFFFFu);
                mem::Store16(record + 48, 0);
                mem::Store16(record + 50, 0);
                mem::Store8(record + 54, 0);
                mem::Store16(record + 52, 0xFFFF);
                PPCContext& init = call.Context();
                init.r3.u64 = record;
                JADE_RECORD_INIT(init, base);
            }
            return records;
        }

        // On the render thread: a packet is being drawn, from the draw until the device lock is
        // released at the end of the render loop's iteration.
        thread_local bool t_drawing = false;

        // Render thread: waits while the drawing is held.
        void WaitWhileHeld()
        {
            std::unique_lock lock(g_mutex);
            if (!g_holdChanged.wait_for(lock, kDrawingHoldLimit, [] { return !g_hold.load(std::memory_order_acquire); }))
                LOG_ONCE("render packets: the render thread was held for %lld ms and draws anyway",
                    (long long)kDrawingHoldLimit.count());
        }
    }

    uint64_t PacketsHanded()
    {
        return g_handed.load(std::memory_order_acquire);
    }

    uint64_t PacketsRead()
    {
        return g_read.load(std::memory_order_acquire);
    }

    uint64_t PacketsDrawn()
    {
        return g_drawn.load(std::memory_order_acquire);
    }

    bool WaitForPacketsRead(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(g_mutex);
        // A hand-off in progress may add one packet; if it ends without one, its count is the target.
        uint64_t target = PacketsHanded() + (g_handing.load(std::memory_order_acquire) != nullptr ? 1 : 0);
        return g_readChanged.wait_for(lock, timeout, [&] {
            uint64_t reachable = PacketsHanded() + (g_handing.load(std::memory_order_acquire) != nullptr ? 1 : 0);
            return PacketsRead() >= std::min(target, reachable);
        });
    }

    bool WaitForPacketsDrawn(std::chrono::milliseconds timeout)
    {
        uint64_t handed = PacketsHanded();
        std::unique_lock lock(g_mutex);
        return g_drawnChanged.wait_for(lock, timeout, [&] { return PacketsDrawn() >= handed; });
    }

    bool OnRenderThread()
    {
        kernel::GuestThread* thread = kernel::CurrentThread();
        return thread != nullptr && thread == g_renderThread.load(std::memory_order_acquire);
    }

    bool WorldPacketPending()
    {
        kernel::GuestThread* main = kernel::MainThread();
        if (g_handing.load(std::memory_order_acquire) == main)
            return true;
        return PacketsRead() < PacketsHanded() && g_handThread.load(std::memory_order_acquire) == main;
    }

    void HoldDrawing()
    {
        g_hold.store(true, std::memory_order_release);
    }

    void ReleaseDrawing()
    {
        {
            std::lock_guard lock(g_mutex);
            g_hold.store(false, std::memory_order_release);
        }
        g_holdChanged.notify_all();
    }
}

// Hand-off of a packet (main thread, and the loading screen's thread): waits until the render thread
// is idle, flips the packet index, stores whether the packet is to be drawn in kPacketPending, wakes
// the render thread and waits until it read that word. Hooked to count the packets to be drawn and
// who handed them; the word is not written again before the next hand-off. The render thread draws
// a packet only when it read 1 there, so every read packet was counted here.
PPC_FUNC(JADE_HAND_PACKET)
{
    kernel::GuestThread* thread = kernel::CurrentThread();
    // The records of the packet handed (the one being built): a frame past the game's 3200 is logged, once per
    // new most.
    if (uint32_t renderer = mem::Load32(game::jade::kRenderer); renderer != 0)
    {
        uint32_t index = mem::Load32(renderer + game::jade::renderer::kBuiltPacket);
        if (index < game::jade::renderer::kPacketCount)
        {
            uint32_t packet = renderer + game::jade::renderer::kPacketSize * index;
            uint32_t records = mem::Load32(packet + game::jade::packet::kNextRecord);
            uint32_t capacity = mem::Load32(packet + game::jade::packet::kRecordLimit);
            uint32_t logged = game::g_recordsLogged.load(std::memory_order_relaxed);
            if (records > logged && game::g_recordsLogged.compare_exchange_strong(logged, records, std::memory_order_relaxed))
                Log("render packets: a frame of %u draw records, the most so far (the game's arrays hold %u, these %u)%s",
                    records, game::jade::packet::kGameRecordCapacity, capacity,
                    records > capacity ? ": past the end, the heap after the array is overwritten" : "");
        }
    }
    game::g_handing.store(thread, std::memory_order_release);
    ORIGINAL(JADE_HAND_PACKET)(ctx, base);
    game::widescreen::PacketHanded();
    {
        std::lock_guard guard(game::g_mutex);
        if (mem::Load32(game::jade::kPacketPending) == 1)
        {
            game::g_handThread.store(thread, std::memory_order_release);
            game::g_handed.fetch_add(1, std::memory_order_acq_rel);
        }
        game::g_handing.store(nullptr, std::memory_order_release);
    }
    game::g_readChanged.notify_all();
    // Every read packet was counted here first (checked after this one's count), so more read than
    // handed is a drift that would turn the destruction waits off.
    if (game::PacketsRead() > game::PacketsHanded() && !game::g_driftLogged.exchange(true))
        Log("render packets: more packets read (%llu) than handed (%llu)", (unsigned long long)game::PacketsRead(),
            (unsigned long long)game::PacketsHanded());
}

// Draw of a handed packet, on the render thread (its only caller is the render thread's loop, which
// takes the device lock before it and runs more of the frame, 820F0A80 and 820EED48, before it
// releases the lock: device fences and the swap, which do not read game objects). Hooked to know the
// render thread, to mark the drawing, and to count the packet as read when it returns.
PPC_FUNC(JADE_DRAW_PACKET)
{
    game::g_renderThread.store(kernel::CurrentThread(), std::memory_order_release);
    game::t_drawing = true;
    ORIGINAL(JADE_DRAW_PACKET)(ctx, base);
    {
        std::lock_guard guard(game::g_mutex);
        game::g_read.fetch_add(1, std::memory_order_acq_rel);
    }
    game::g_readChanged.notify_all();
}

// The D3D device lock (every thread that touches the device). Hooked to hold the render thread
// before it starts a packet (HoldDrawing): the outermost lock of its loop's iteration.
PPC_FUNC(JADE_DEVICE_LOCK)
{
    if (game::g_hold.load(std::memory_order_acquire) && !game::t_drawing && game::OnRenderThread())
        game::WaitWhileHeld();
    ORIGINAL(JADE_DEVICE_LOCK)(ctx, base);
}

// The release of the device lock. Hooked to count a packet as drawn when the render thread releases
// the lock it held for the whole iteration: from then on it only waits for the next packet.
PPC_FUNC(JADE_DEVICE_UNLOCK)
{
    // Read before the release: the count is this thread's while it owns the lock, and another thread
    // can take the lock right after.
    bool outermost = game::t_drawing && mem::Load32(ctx.r3.u32 + game::jade::device_lock::kCount) == 1;
    ORIGINAL(JADE_DEVICE_UNLOCK)(ctx, base);
    if (outermost)
    {
        game::t_drawing = false;
        {
            std::lock_guard guard(game::g_mutex);
            game::g_drawn.fetch_add(1, std::memory_order_acq_rel);
        }
        game::g_drawnChanged.notify_all();
    }
}

// A packet's initialization (820FB088, r3 the packet): its lists, then its array of 3200 draw records from
// the engine's allocator. Hooked to give the packet an array of kRecordCapacity records (above).
PPC_FUNC(JADE_PACKET_INIT)
{
    using namespace game::jade::packet;
    uint32_t packet = ctx.r3.u32;
    game::RecordArrays* slot = nullptr;
    {
        std::lock_guard lock(game::g_recordMutex);
        for (game::RecordArrays& arrays : game::g_recordArrays)
            if (arrays.packet == packet || (slot == nullptr && arrays.packet == 0))
                slot = &arrays;
    }
    // A second initialization frees the array it finds: give it back the game's own.
    if (slot != nullptr && slot->packet == packet && mem::Load32(packet + kRecordArray) == slot->ours)
    {
        mem::Store32(packet + kRecordArray, slot->game);
        mem::Store32(packet + kRecordLimit, kGameRecordCapacity);
    }
    ORIGINAL(JADE_PACKET_INIT)(ctx, base);
    if (!game::RecordArraysOn() || slot == nullptr)
        return;
    uint32_t gameRecords = mem::Load32(packet + kRecordArray);
    if (gameRecords == 0 || mem::Load32(packet + kRecordLimit) != kGameRecordCapacity ||
        mem::Load32(packet + kNextRecord) != 0)
    {
        Log("render packets: packet %08X: its record array is not the game's 3200 (%08X, %u); left as it is", packet,
            gameRecords, mem::Load32(packet + kRecordLimit));
        return;
    }
    if (slot->packet == packet && slot->ours != 0)
    {
        // Ours is still there from the first initialization; the game made a new array of its own.
        {
            std::lock_guard lock(game::g_recordMutex);
            slot->game = gameRecords;
        }
        mem::Store32(packet + kRecordArray, slot->ours);
        mem::Store32(packet + kRecordLimit, game::kRecordCapacity);
        return;
    }
    uint32_t records = game::MakeRecordArray(ctx, base);
    if (records == 0)
    {
        Log("render packets: packet %08X: no memory for %u draw records; the game's %u kept", packet,
            game::kRecordCapacity, kGameRecordCapacity);
        return;
    }
    {
        std::lock_guard lock(game::g_recordMutex);
        *slot = { packet, gameRecords, records };
    }
    mem::Store32(packet + kRecordArray, records);
    mem::Store32(packet + kRecordLimit, game::kRecordCapacity);
    Log("render packets: packet %08X: room for %u draw records (%.1f MB; the game's array of %u stays unused)", packet,
        game::kRecordCapacity, double(kRecordArrayHeader + game::kRecordCapacity * kRecordSize) / (1 << 20),
        kGameRecordCapacity);
}
