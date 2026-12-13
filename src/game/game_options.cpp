// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// The game's own options through its option store (game_options.h).

#include "game/game_options.h"

#include "game/addresses.h"
#include "game/guest_call.h"
#include "loader.h"
#include "log.h"
#include "memory.h"

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

DECLARE_ORIGINAL(AI_OPTIONS_LOAD);
PPC_EXTERN_FUNC(AI_OPTION_GET);
PPC_EXTERN_FUNC(AI_OPTION_SET);
PPC_EXTERN_FUNC(AI_OPTIONS_SAVE);
PPC_EXTERN_FUNC(AI_OPTION_APPLY);
// The same procedures in the revisions of AI2C.dll of the DLC packs (addresses.h).
#define DECLARE_REVISION(n)                \
    DECLARE_ORIGINAL(AI##n##_OPTIONS_LOAD); \
    PPC_EXTERN_FUNC(AI##n##_OPTION_GET);    \
    PPC_EXTERN_FUNC(AI##n##_OPTION_SET);    \
    PPC_EXTERN_FUNC(AI##n##_OPTIONS_SAVE);  \
    PPC_EXTERN_FUNC(AI##n##_OPTION_APPLY)
#ifdef ROAN_AI2C_REVISION_1
DECLARE_REVISION(1);
#endif
#ifdef ROAN_AI2C_REVISION_2
DECLARE_REVISION(2);
#endif
#ifdef ROAN_AI2C_REVISION_3
DECLARE_REVISION(3);
#endif

namespace game::options
{
    namespace
    {
        // The guest stack the procedures run on (GuestCall): this far below the main step's frame,
        // with a scratch area for their results above their own frames.
        constexpr uint32_t kStackGap = 1024;
        constexpr uint32_t kScratch = 512;
        // XN_SYS_UI 0 puts back the vibration switch the game saved when it paused (game-side-findings.md
        // section 7): a vibration set while paused is applied again this many steps after the resume.
        constexpr int kResumeSteps = 3;

        // The option store's procedures in each revision of AI2C.dll (0: AI2C.dll, n: AI2C@n.dll of a
        // DLC pack); null for a revision not recompiled in.
        struct StoreProcedures
        {
            PPCFunc* get;
            PPCFunc* set;
            PPCFunc* save;
            PPCFunc* apply;
        };
#define REVISION_PROCEDURES(n) { AI##n##_OPTION_GET, AI##n##_OPTION_SET, AI##n##_OPTIONS_SAVE, AI##n##_OPTION_APPLY }
        const StoreProcedures kProcedures[] = {
            { AI_OPTION_GET, AI_OPTION_SET, AI_OPTIONS_SAVE, AI_OPTION_APPLY },
#ifdef ROAN_AI2C_REVISION_1
            REVISION_PROCEDURES(1),
#else
            {},
#endif
#ifdef ROAN_AI2C_REVISION_2
            REVISION_PROCEDURES(2),
#else
            {},
#endif
#ifdef ROAN_AI2C_REVISION_3
            REVISION_PROCEDURES(3),
#else
            {},
#endif
        };
#undef REVISION_PROCEDURES

        // The store's instance, as the game passes it to its load (thread of the AI scripts), and the
        // revision of AI2C.dll whose load it was.
        std::atomic<uint32_t> g_store{ 0 };
        std::atomic<int> g_revision{ 0 };
        std::atomic<bool> g_loaded{ false };
        std::array<std::atomic<int32_t>, kShown> g_values{};
        // Per option, the writes queued and not yet made: a publish leaves those values alone.
        std::array<std::atomic<int>, kShown> g_pending{};
        std::atomic<bool> g_watching{ false };
        std::atomic<bool> g_published{ false }; // the values were published since Watch(true)
        std::atomic<bool> g_japaneseOffered{ false };
        std::atomic<bool> g_askJapanese{ false }; // ask once per Watch(true)

        std::mutex g_queueMutex;
        std::vector<std::pair<int, int32_t>> g_queue;
        std::vector<std::pair<int, int>> g_applyLater; // (index, steps left), thread of the AI scripts
        std::atomic<bool> g_saveRequested{ false };
        std::atomic<uint32_t> g_saves{ 0 }; // saves made (or tried)
        std::atomic<bool> g_reapplyVibration{ false };
        bool g_changed = false;           // host main thread
        bool g_vibrationSet = false;      // host main thread: since Watch(true)
    }

    void Watch(bool watching)
    {
        if (watching)
        {
            g_published.store(false, std::memory_order_release);
            g_askJapanese.store(true, std::memory_order_release);
            g_vibrationSet = false;
        }
        g_watching.store(watching, std::memory_order_release);
    }

    bool Loaded()
    {
        return g_loaded.load(std::memory_order_acquire);
    }

    bool Ready()
    {
        return Loaded() && g_published.load(std::memory_order_acquire);
    }

    int32_t Value(int index)
    {
        return index >= 0 && index < kShown ? g_values[index].load(std::memory_order_relaxed) : 0;
    }

    void Set(int index, int32_t value)
    {
        if (index < 0 || index >= kShown || !Ready())
            return;
        g_values[index].store(value, std::memory_order_relaxed);
        g_pending[index].fetch_add(1, std::memory_order_acq_rel);
        g_changed = true;
        if (index == kVibration)
            g_vibrationSet = true;
        std::lock_guard lock(g_queueMutex);
        g_queue.emplace_back(index, value);
    }

    bool Changed()
    {
        return g_changed;
    }

    void RequestSave()
    {
        g_changed = false;
        g_saveRequested.store(true, std::memory_order_release);
    }

    bool SaveBeforeQuit(double seconds)
    {
        if (!g_changed || !Loaded())
            return true;
        uint32_t saves = g_saves.load(std::memory_order_acquire);
        RequestSave();
        auto limit = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (g_saves.load(std::memory_order_acquire) == saves)
        {
            if (std::chrono::steady_clock::now() >= limit)
            {
                Log("game options: warning: not saved before quitting (the game did not step)");
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return true;
    }

    void ReapplyAfterResume()
    {
        if (g_vibrationSet)
            g_reapplyVibration.store(true, std::memory_order_release);
    }

    bool JapaneseVoicesOffered()
    {
        return g_japaneseOffered.load(std::memory_order_relaxed);
    }

    void MainStep(PPCContext& ctx, uint8_t* base)
    {
        uint32_t store = g_store.load(std::memory_order_acquire);
        if (store == 0 || !g_loaded.load(std::memory_order_acquire))
            return;
        const int revision = g_revision.load(std::memory_order_acquire);
        const StoreProcedures& procedures = kProcedures[revision];
        std::vector<std::pair<int, int32_t>> queue;
        {
            std::lock_guard lock(g_queueMutex);
            queue.swap(g_queue);
        }
        if (g_reapplyVibration.exchange(false, std::memory_order_acq_rel))
            g_applyLater.emplace_back(kVibration, kResumeSteps);
        bool save = g_saveRequested.exchange(false, std::memory_order_acquire);
        bool watching = g_watching.load(std::memory_order_acquire);
        if (queue.empty() && g_applyLater.empty() && !save && !watching)
            return;

        GuestCall guest(ctx, kStackGap, kScratch);
        PPCContext& call = guest.Context();
        const uint32_t scratch = guest.Scratch();
        // fn_Option_SetValue (store, int* changed, index, value): clamps, stores and applies.
        for (auto [index, value] : queue)
        {
            call.r3.u64 = store;
            call.r4.u64 = scratch;
            call.r5.u64 = uint32_t(index);
            call.r6.u64 = uint32_t(value);
            procedures.set(call, base);
            g_pending[index].fetch_sub(1, std::memory_order_acq_rel);
        }
        // fn_Option_Apply (store, index): the value as it is, applied again.
        for (auto it = g_applyLater.begin(); it != g_applyLater.end();)
        {
            if (--it->second > 0)
            {
                ++it;
                continue;
            }
            call.r3.u64 = store;
            call.r4.u64 = uint32_t(it->first);
            procedures.apply(call, base);
            it = g_applyLater.erase(it);
        }
        if (save)
        {
            call.r3.u64 = store;
            call.r4.u64 = scratch;
            mem::Store32(scratch, 0);
            procedures.save(call, base);
            uint32_t ok = mem::Load32(scratch);
            Log("game options: %s", ok != 0 ? "saved to the profile" : "not saved (the profile is not ready)");
            g_saves.fetch_add(1, std::memory_order_acq_rel);
        }
        if (watching)
        {
            // fni_Option_GetValue (store, int* out, index); a value with a write still queued keeps
            // the one the menu set.
            for (int index = 0; index < kShown; index++)
            {
                call.r3.u64 = store;
                call.r4.u64 = scratch;
                call.r5.u64 = uint32_t(index);
                procedures.get(call, base);
                if (g_pending[index].load(std::memory_order_acquire) == 0)
                    g_values[index].store(int32_t(mem::Load32(scratch)), std::memory_order_relaxed);
            }
            // What the Options track asks once before it shows the Japanese voices' row.
            if (g_askJapanese.exchange(false, std::memory_order_acq_rel))
            {
                uint32_t native = mem::Load32(ai::kRevisionSlots[revision].japaneseVoicesNative);
                if (PPCFunc* offered = FindGuestFunction(native))
                {
                    call.r3.u64 = 1;
                    offered(call, base);
                    g_japaneseOffered.store(call.r3.u32 != 0, std::memory_order_relaxed);
                }
                static bool logged = false;
                if (!logged)
                {
                    logged = true;
                    Log("game options: Japanese voices %s, set to %s (native %08X, AI2C revision %d)",
                        g_japaneseOffered.load(std::memory_order_relaxed) ? "offered" : "not offered",
                        g_values[kJapaneseVoices].load(std::memory_order_relaxed) != 0 ? "yes" : "no", native,
                        revision);
                }
            }
            g_published.store(true, std::memory_order_release);
        }
    }
}

using namespace game;

// The store's load (the Press Start track, and again on a profile change): its instance is recorded,
// and its values are the game's from then on. original is the load of the AI2C.dll that runs
// (revision: 0, or n for AI2C@n.dll).
static void OptionsLoad(PPCContext& ctx, uint8_t* base, PPCFunc* original, int revision)
{
    uint32_t store = ctx.r3.u32;
    original(ctx, base);
    options::g_revision.store(revision, std::memory_order_release);
    options::g_store.store(store, std::memory_order_release);
    if (!options::g_loaded.exchange(true, std::memory_order_acq_rel))
        Log("game options: the store is loaded (%08X, AI2C revision %d)", store, revision);
}

PPC_FUNC(AI_OPTIONS_LOAD) { OptionsLoad(ctx, base, ORIGINAL(AI_OPTIONS_LOAD), 0); }
#ifdef ROAN_AI2C_REVISION_1
PPC_FUNC(AI1_OPTIONS_LOAD) { OptionsLoad(ctx, base, ORIGINAL(AI1_OPTIONS_LOAD), 1); }
#endif
#ifdef ROAN_AI2C_REVISION_2
PPC_FUNC(AI2_OPTIONS_LOAD) { OptionsLoad(ctx, base, ORIGINAL(AI2_OPTIONS_LOAD), 2); }
#endif
#ifdef ROAN_AI2C_REVISION_3
PPC_FUNC(AI3_OPTIONS_LOAD) { OptionsLoad(ctx, base, ORIGINAL(AI3_OPTIONS_LOAD), 3); }
#endif
