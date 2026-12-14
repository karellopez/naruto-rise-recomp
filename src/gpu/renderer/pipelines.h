// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#pragma once

#include "gpu/renderer/backend.h"
#include "gpu/renderer/renderer.h"
#include "gpu/renderer/shader_cache.h"

#include <plume_render_interface.h>

#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <memory>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gpu
{
    class Context;

    // Everything a pipeline of a guest draw depends on. Plain data without padding, hashed, compared
    // and stored in the pipeline list as bytes: a change of its layout, or of what a field means,
    // needs a new kListVersion.
    struct PipelineKey
    {
        uint64_t vertexShader = 0;
        uint64_t pixelShader = 0; // 0: depth only
        uint64_t input = 0;       // VertexInput::id
        RenderState state;
        uint32_t samples = 0;
        uint32_t targets = 0; // bit 0: color, bit 1: depth-stencil
        // The fetch descriptor of each vertex element (SharedConstants::vertexFetch) that the vertex shader
        // is specialized for (shader_common.h, ids 1 to 16; Vulkan only), zero for an element it reads from
        // the shared constants. ROAN_PERF_VFETCH=0: all zero, every descriptor read per draw.
        uint32_t vertexFetch[DrawShared::kVertexElements] = {};
        // Whether the draws have user clip planes, which the vertex shader is specialized for
        // (shader_common.h, id 17; Vulkan only), with kSpecialized; 0: the planes read per draw.
        // ROAN_PERF_CLIP=0: always 0.
        uint32_t clipPlanes = 0;
        uint32_t reserved = 0;
        static constexpr uint32_t kSpecialized = 0x80000000;

        bool operator==(const PipelineKey&) const = default;
    };

    // The draw state that the pipelines take from the command list when they are made with dynamic state
    // (Pipelines::DynamicState): what Create would bake into a pipeline of the key's state, for a draw with or
    // without a depth-stencil target. slopeScale: as Pipelines'.
    DynamicDrawState DrawStateOf(const RenderState& state, bool depthTarget, float slopeScale);

    // The pipelines of the guest draws, by key. The list file remembers every pipeline created, and
    // at the next start a few background threads create the listed ones again before the draws ask
    // for them, so the frame that first uses a pipeline seldom waits for the driver. Where the
    // application keeps the driver's pipeline cache (Vulkan, KeepsPipelineCache), the cache file is
    // loaded before them and written once they are done, so that the next start finds the listed
    // pipelines compiled; a pipeline first created at a draw is listed, compiled by the next start's
    // threads and in the cache from then on.
    //
    //
    // With dynamic state (ROAN_PERF_DYNAMIC, where the device has it) the cull mode, the depth bias and the
    // depth and stencil state are not in the pipelines: the draws set them on the command list
    // (DrawStateOf), and the keys leave them out (Draws), so the draws that differ only there share a
    // pipeline.
    //
    // Get runs on the owner thread; the background threads only create pipelines. A pipeline lives
    // as long as this object, which joins its threads before the device goes.
    class Pipelines
    {
    public:
        // slopeScale: the factor of the slope-scaled depth bias (Scale::Slope), by which the slope of
        // every pipeline is multiplied; the keys keep the title's slope, so that the list serves
        // every scale. listFile: the pipeline list, read now and appended to (empty: no list).
        // cacheFile: the pipeline cache file, read now and written when the listed pipelines are
        // created (empty: none). dynamicState: the draws' pipelines are made with dynamic state (the
        // device must have it: HasDynamicDrawState).
        Pipelines(Context& context, const plume::RenderPipelineLayout& layout, float slopeScale,
            std::filesystem::path listFile, std::filesystem::path cacheFile, bool dynamicState);
        ~Pipelines();

        // The pipeline of a key: ready, waited for while a background thread creates it, or created
        // here (then added to the list). Null when its shaders are missing or the driver refuses it
        // (logged once per key). A new key keeps a copy of input. Owner thread only.
        const plume::RenderPipeline* Get(const PipelineKey& key, const VertexInput& input);
        // The factor of the slope-scaled depth bias from now on. A pipeline with a slope made for
        // another factor is made again when a draw next asks for it (the old one retired). Owner
        // thread only.
        void SetSlopeScale(float slopeScale);

    private:
        struct KeyHash
        {
            size_t operator()(const PipelineKey& key) const;
        };
        enum class State
        {
            Queued,   // listed, no thread has taken it yet
            Creating, // a thread is creating it
            Ready,    // created (the pipeline is null when that failed)
        };
        struct Entry
        {
            State state = State::Queued;
            std::shared_ptr<const VertexInput> input;
            std::unique_ptr<plume::RenderPipeline> pipeline;
            float slopeScale = 0.0f; // what the pipeline was made with
        };

        // Get without lastPipeline_. Owner thread only.
        const plume::RenderPipeline* Find(const PipelineKey& key, const VertexInput& input);
        // The shader of a cache key, or null when the cache has none (logged once per key). Any thread.
        const plume::RenderShader* Shader(uint64_t key);
        // Creates a pipeline. Any thread.
        std::unique_ptr<plume::RenderPipeline> Create(const PipelineKey& key, const VertexInput& input, float slopeScale);
        // Whether a ready entry's pipeline was made for another factor of the slope. Under mutex_.
        bool Outdated(const PipelineKey& key, const Entry& entry) const;
        void ReadList(const std::filesystem::path& listFile);
        void AppendToList(const PipelineKey& key, const VertexInput& input);
        void WorkerMain();
        // Loads the pipeline cache file into the device's cache. Before any pipeline is created.
        void LoadCache();
        // Writes the device's pipeline cache to the cache file, unless it is what was loaded. Any
        // thread; once.
        void SaveCache();

        Context& context_;
        plume::RenderDevice& device_;
        const plume::RenderPipelineLayout& layout_;
        ShaderCache cache_;

        std::mutex shaderMutex_;
        std::unordered_map<uint64_t, std::unique_ptr<plume::RenderShader>> shaders_;

        std::mutex mutex_; // the entries, the queue, slopeScale_, stopping_, busy_ and reported_
        float slopeScale_;
        std::condition_variable created_;
        std::unordered_map<PipelineKey, Entry, KeyHash> entries_;
        std::deque<PipelineKey> queue_;
        bool stopping_ = false;
        unsigned busy_ = 0;     // threads creating a listed pipeline
        bool reported_ = false; // the time the list took is logged
        const bool dynamic_;    // the pipelines are made with dynamic state
        std::vector<std::thread> workers_;

        std::FILE* list_ = nullptr; // owner thread

        // The key and pipeline of the last Get, which the next Get of the same key returns without the
        // lock: a ready pipeline is replaced only by Get, and SetSlopeScale forgets it. Owner thread;
        // lastPipeline_ null: none.
        PipelineKey lastKey_;
        const plume::RenderPipeline* lastPipeline_ = nullptr;

        std::filesystem::path cacheFile_; // empty: the cache is not kept
        std::vector<uint8_t> loadedCache_; // the cache file as read (SaveCache's thread after the constructor)

        // What Get cost the draws (owner thread): pipelines created there and waits for a background
        // thread still creating one, logged per 10 s window that had any, and each one over 20 ms.
        struct DrawCost
        {
            uint32_t created = 0, waited = 0;
            double createdMs = 0, waitedMs = 0, maxMs = 0;
            std::chrono::steady_clock::time_point since{};
        };
        DrawCost cost_;
        void NoteDrawCost(bool created, double ms, const PipelineKey& key);
    };
}
