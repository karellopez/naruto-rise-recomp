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
#include <unordered_set>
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
    // pipeline. With pipeline libraries (ROAN_PERF_LIBRARIES, on top of dynamic state, where the device links
    // libraries quickly) a draw never waits for the driver to compile a whole pipeline when its parts are
    // ready: the vertex input, the vertex shader with the rasterization state, the pixel shader with the depth
    // and stencil state, and the blending, each a library. The background threads make the vertex and pixel
    // shader libraries of every shader in the shader cache ahead of the draws (the listed keys' shaders first,
    // in their own target formats and sample counts, then every shader in the most used ones); a draw whose
    // pipeline is not ready links its libraries into one (a fraction of a millisecond; the vertex input, pixel
    // shader and blending libraries, and a compiled vertex shader's library for other targets, are made there
    // if missing), and the background threads make its whole pipeline first of all, which replaces the linked
    // one when it is ready. The linked pipeline's vertex shader is not specialized (it reads the fetch
    // descriptors and clip planes per draw), the same decoding of the same values as the specialized one.
    //
    // Get runs on the owner thread; the background threads only create pipelines and libraries. A pipeline
    // lives as long as this object, which joins its threads before the device goes.
    class Pipelines
    {
    public:
        // slopeScale: the factor of the slope-scaled depth bias (Scale::Slope), by which the slope of
        // every pipeline is multiplied; the keys keep the title's slope, so that the list serves
        // every scale. listFile: the pipeline list, read now and appended to (empty: no list).
        // cacheFile: the pipeline cache file, read now and written when the listed pipelines are
        // created (empty: none). dynamicState: the draws' pipelines are made with dynamic state (the
        // device must have it: HasDynamicDrawState). libraries: pipeline libraries (with dynamicState; the
        // device must have them: HasPipelineLibraries).
        Pipelines(Context& context, const plume::RenderPipelineLayout& layout, float slopeScale,
            std::filesystem::path listFile, std::filesystem::path cacheFile, bool dynamicState, bool libraries);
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
            // Linked from libraries for the draws while the whole pipeline is made (null: none). Retired by
            // the owner thread once the whole one is ready.
            std::unique_ptr<plume::RenderPipeline> linked;
        };

        // The parts of a pipeline that libraries hold, and a library's key within its part: the vertex input
        // (a: VertexInput::id), the vertex shader (a: shader, b: target formats and sample count), the pixel
        // shader (a: shader or 0, b: as the vertex shader's and alpha to coverage) and the blending (a: blend
        // control and color mask, b: as the pixel shader's).
        enum LibraryPart : uint32_t
        {
            kVertexInput,
            kVertexShader,
            kPixelShader,
            kBlending,
            kLibraryParts,
        };
        struct LibraryKey
        {
            uint64_t a = 0;
            uint64_t b = 0;
            bool operator==(const LibraryKey&) const = default;
        };
        struct LibraryKeyHash
        {
            size_t operator()(const LibraryKey& key) const;
        };
        struct Library
        {
            State state = State::Queued;
            std::unique_ptr<plume::RenderPipeline> library; // null when it failed
        };
        // A job of the background threads: a pipeline library to make, or a shader of the cache whose stage is
        // to be found out first (part kLibraryParts: key.a is the shader; its libraries go to the queue).
        struct LibraryJob
        {
            uint32_t part = kLibraryParts;
            LibraryKey key;
        };

        // Get without lastPipeline_. Owner thread only.
        const plume::RenderPipeline* Find(const PipelineKey& key, const VertexInput& input);
        // The shader of a cache key, or null when the cache has none (logged once per key). Any thread.
        // stage: set to the shader's SPIR-V stage (SpirvStage) when the shader is made here, else left.
        const plume::RenderShader* Shader(uint64_t key, int* stage = nullptr);
        // Creates a pipeline. Any thread.
        std::unique_ptr<plume::RenderPipeline> Create(const PipelineKey& key, const VertexInput& input, float slopeScale);
        // The library keys of a pipeline key.
        LibraryKey LibraryKeyOf(uint32_t part, const PipelineKey& key) const;
        // Creates a library (input: for the vertex input part). Any thread.
        std::unique_ptr<plume::RenderPipeline> CreateLibrary(uint32_t part, const LibraryKey& key, const VertexInput* input);
        // Links the key's libraries into a pipeline, making the vertex input, pixel shader and blending libraries
        // that are missing; null (nothing linked) when the vertex shader's library is not ready or a library
        // failed. Owner thread, under mutex_ (released while it makes libraries and links).
        std::unique_ptr<plume::RenderPipeline> Link(std::unique_lock<std::mutex>& lock, const PipelineKey& key,
            const std::shared_ptr<const VertexInput>& input);
        // Queues the vertex and pixel shader libraries of the shader cache (the listed shaders first). In the
        // constructor, after ReadList.
        void QueueLibraries();
        // Makes one library job; under mutex_ (released while it works). Worker threads.
        void RunLibraryJob(std::unique_lock<std::mutex>& lock, const LibraryJob& job);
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
        std::unordered_map<uint64_t, int> shaderStages_; // SpirvStage of each shader in shaders_

        std::mutex mutex_; // the entries, the queue, slopeScale_, stopping_, busy_ and reported_
        float slopeScale_;
        std::condition_variable created_;
        std::condition_variable work_; // a key in urgent_, or stopping_
        unsigned libraryBusy_ = 0;     // threads running a library job
        std::mutex saveMutex_;         // SaveCache
        std::unordered_map<PipelineKey, Entry, KeyHash> entries_;
        std::deque<PipelineKey> queue_;
        // Keys a draw linked a pipeline for: their whole pipelines are made before anything else.
        std::deque<PipelineKey> urgent_;
        bool stopping_ = false;
        unsigned busy_ = 0;     // threads creating a listed pipeline
        bool reported_ = false; // the time the list took is logged
        const bool dynamic_;    // the pipelines are made with dynamic state
        const bool libraries_;  // pipeline libraries (with dynamic_)
        std::unordered_map<LibraryKey, Library, LibraryKeyHash> libraryMaps_[kLibraryParts];
        std::deque<LibraryJob> libraryQueue_;
        std::vector<uint32_t> listedCombos_; // the target formats and sample counts of the listed keys, most used first
        std::unordered_set<uint64_t> vertexShadersMade_; // shaders with a vertex shader library
        size_t librariesMade_ = 0;
        bool librariesReported_ = false;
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
            uint32_t created = 0, waited = 0, linked = 0;
            double createdMs = 0, waitedMs = 0, linkedMs = 0, maxMs = 0;
            std::chrono::steady_clock::time_point since{};
        };
        DrawCost cost_;
        // kind: 0 waited for, 1 created, 2 linked.
        void NoteDrawCost(int kind, double ms, const PipelineKey& key);
    };
}
