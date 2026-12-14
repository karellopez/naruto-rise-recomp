// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// Pipelines of the guest draws: translation of the guest state into pipeline descriptions, the
// pipeline list file and its background creation.

#include "gpu/renderer/pipelines.h"

#include "gpu/renderer/backend.h"
#include "gpu/renderer/context.h"
#include "gpu/renderer/targets.h"
#include "host/files.h"
#include "host/paths.h"
#include "host/thread.h"
#include "log.h"


#include <algorithm>
#include <chrono>
#include <cstring>
#include <system_error>

namespace gpu
{
    namespace
    {
        // The list file: a header, then one record per pipeline (the key's bytes, the element count,
        // the elements, the stride count, the strides).
        constexpr uint32_t kListMagic = 0x4C505852; // "RXPL"
        constexpr uint32_t kListVersion = 5;
        static_assert(sizeof(PipelineKey) == 3 * 8 + 8 * 4 + 2 * 4 + DrawShared::kVertexElements * 4 + 2 * 4,
            "PipelineKey changed: bump kListVersion");
        static_assert(sizeof(VertexElement) == 8);
        constexpr uint32_t kMaxListed = 64; // elements or strides of one record

        // D3DDECLUSAGE, as the translated shaders name their inputs (the guest drops other usages).
        const char* const kSemantics[] = { "POSITION", "BLENDWEIGHT", "BLENDINDICES", "NORMAL", "PSIZE", "TEXCOORD",
            "TANGENT", "BINORMAL", "TESSFACTOR", "POSITIONT", "COLOR", "FOG", "DEPTH", "SAMPLE" };

        constexpr plume::RenderFormat kElementFormats[] = { plume::RenderFormat::R32_UINT, plume::RenderFormat::R32G32_UINT,
            plume::RenderFormat::R32G32B32_UINT, plume::RenderFormat::R32G32B32A32_UINT };

        // RB_DEPTHCONTROL fields.
        constexpr uint32_t kStencilEnable = 0x1;
        constexpr uint32_t kDepthEnable = 0x2;
        constexpr uint32_t kDepthWrite = 0x4;
        constexpr uint32_t kBackFaceStencil = 0x80;
        // PA_SU_SC_MODE_CNTL.
        constexpr uint32_t kCullFront = 0x1;
        constexpr uint32_t kCullBack = 0x2;
        constexpr uint32_t kFrontClockwise = 0x4;

        // GPU compare functions (NEVER, LESS, EQUAL, LEQUAL, GREATER, NOTEQUAL, GEQUAL, ALWAYS)
        // and stencil operations (KEEP, ZERO, REPLACE, INCR_SAT, DECR_SAT, INVERT, INCR, DECR) are
        // in the order of Plume's, after its UNKNOWN.
        plume::RenderComparisonFunction Compare(uint32_t function)
        {
            return plume::RenderComparisonFunction(function + 1);
        }

        plume::RenderStencilFaceDesc StencilFace(uint32_t fields)
        {
            plume::RenderStencilFaceDesc face;
            face.compareFunction = Compare(fields & 7);
            face.failOp = plume::RenderStencilOp(((fields >> 3) & 7) + 1);
            face.passOp = plume::RenderStencilOp(((fields >> 6) & 7) + 1);
            face.depthFailOp = plume::RenderStencilOp(((fields >> 9) & 7) + 1);
            return face;
        }

        // GPU blend factors. The constant alpha factors (14, 15) take the blend color, which the
        // draw sets to its alpha when they are used. In the alpha factors, a color factor stands for
        // its alpha.
        plume::RenderBlend BlendFactor(uint32_t factor, bool alpha)
        {
            switch (factor)
            {
            case 0: return plume::RenderBlend::ZERO;
            case 1: return plume::RenderBlend::ONE;
            case 4: return alpha ? plume::RenderBlend::SRC_ALPHA : plume::RenderBlend::SRC_COLOR;
            case 5: return alpha ? plume::RenderBlend::INV_SRC_ALPHA : plume::RenderBlend::INV_SRC_COLOR;
            case 6: return plume::RenderBlend::SRC_ALPHA;
            case 7: return plume::RenderBlend::INV_SRC_ALPHA;
            case 8: return alpha ? plume::RenderBlend::DEST_ALPHA : plume::RenderBlend::DEST_COLOR;
            case 9: return alpha ? plume::RenderBlend::INV_DEST_ALPHA : plume::RenderBlend::INV_DEST_COLOR;
            case 10: return plume::RenderBlend::DEST_ALPHA;
            case 11: return plume::RenderBlend::INV_DEST_ALPHA;
            case 12: case 14: return plume::RenderBlend::BLEND_FACTOR;
            case 13: case 15: return plume::RenderBlend::INV_BLEND_FACTOR;
            case 16: return plume::RenderBlend::SRC_ALPHA_SAT;
            default:
                LOG_ONCE("gpu: blend factor %u is not covered; it blends as ONE", factor);
                return plume::RenderBlend::ONE;
            }
        }

        plume::RenderBlendOperation BlendOperation(uint32_t operation)
        {
            switch (operation)
            {
            case 0: return plume::RenderBlendOperation::ADD;
            case 1: return plume::RenderBlendOperation::SUBTRACT;
            case 2: return plume::RenderBlendOperation::MIN;
            case 3: return plume::RenderBlendOperation::MAX;
            case 4: return plume::RenderBlendOperation::REV_SUBTRACT;
            default:
                LOG_ONCE("gpu: blend operation %u is not covered; it blends as ADD", operation);
                return plume::RenderBlendOperation::ADD;
            }
        }

        // RB_BLENDCONTROL: color source, operation and destination at bits 0, 5 and 8; alpha at
        // 16, 21 and 24.
        plume::RenderBlendDesc Blend(uint32_t control, uint32_t colorMask)
        {
            plume::RenderBlendDesc blend;
            blend.srcBlend = BlendFactor(control & 0x1F, false);
            blend.blendOp = BlendOperation((control >> 5) & 7);
            blend.dstBlend = BlendFactor((control >> 8) & 0x1F, false);
            blend.srcBlendAlpha = BlendFactor((control >> 16) & 0x1F, true);
            blend.blendOpAlpha = BlendOperation((control >> 21) & 7);
            blend.dstBlendAlpha = BlendFactor((control >> 24) & 0x1F, true);
            // ONE, ADD, ZERO for both: no blending.
            blend.blendEnabled = (control & 0x1FFF1FFF) != 0x00010001;
            blend.renderTargetWriteMask = uint8_t(colorMask);
            return blend;
        }

        // The stage of a shader's SPIR-V: its first entry point's execution model (0 vertex, 4 fragment), or
        // -1 when it has none.
        int SpirvStage(const std::vector<uint8_t>& code)
        {
            constexpr uint32_t kOpEntryPoint = 15;
            const size_t words = code.size() / 4;
            for (size_t i = 5; i < words;)
            {
                uint32_t word;
                memcpy(&word, code.data() + i * 4, 4);
                const uint32_t count = word >> 16;
                if (count == 0)
                    break;
                if ((word & 0xFFFF) == kOpEntryPoint && i + 1 < words)
                {
                    uint32_t model;
                    memcpy(&model, code.data() + (i + 1) * 4, 4);
                    return int(model);
                }
                i += count;
            }
            return -1;
        }

        // A library key's target formats and sample count: the pipeline key's.
        constexpr uint64_t Combo(uint32_t samples, uint32_t targets) { return uint64_t(samples & 0xFF) | uint64_t(targets & 0xFF) << 8; }
        constexpr uint32_t ComboSamples(uint64_t combo) { return uint32_t(combo & 0xFF); }
        constexpr uint32_t ComboTargets(uint64_t combo) { return uint32_t(combo >> 8 & 0xFF); }
        constexpr bool ComboAlphaToCoverage(uint64_t combo) { return (combo >> 16 & 1) != 0; }

        // The input slots and elements of a vertex input; false when an element is not covered.
        bool InputLayout(const VertexInput& input, std::vector<plume::RenderInputSlot>& slots,
            std::vector<plume::RenderInputElement>& elements)
        {
            for (uint32_t i = 0; i < input.strides.size(); i++)
                slots.emplace_back(i, input.strides[i]);
            for (uint32_t i = 0; i < input.elements.size(); i++)
            {
                const VertexElement& element = input.elements[i];
                if (element.usage >= std::size(kSemantics) || element.dwords == 0 || element.dwords > 4 ||
                    element.stream >= input.strides.size())
                    return false;
                elements.emplace_back(kSemantics[element.usage], element.usageIndex, i, kElementFormats[element.dwords - 1],
                    element.stream, element.offset);
            }
            return true;
        }

        // Background threads: a few, leaving the game's threads most of the CPU.
        unsigned WorkerCount()
        {
            unsigned cores = std::max(std::thread::hardware_concurrency(), 1u);
            return std::clamp(cores / 4, 1u, 4u);
        }
    }

    size_t Pipelines::KeyHash::operator()(const PipelineKey& key) const
    {
        // Over the key's bytes eight at a time: the key has no padding.
        static_assert(sizeof(PipelineKey) % 8 == 0);
        uint64_t words[sizeof(PipelineKey) / 8];
        memcpy(words, &key, sizeof(key));
        uint64_t hash = 0;
        for (uint64_t word : words)
            hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
        return size_t(hash ^ (hash >> 32));
    }

    size_t Pipelines::LibraryKeyHash::operator()(const LibraryKey& key) const
    {
        uint64_t hash = (key.a ^ 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull;
        hash = (hash ^ key.b) * 0x94D049BB133111EBull;
        return size_t(hash ^ (hash >> 31));
    }

    DynamicDrawState DrawStateOf(const RenderState& state, bool depthTarget, float slopeScale)
    {
        // The values Pipelines::Create gives Plume for the same state.
        DynamicDrawState draw;
        if ((state.cullControl & kCullFront) != 0)
            draw.cullMode = plume::RenderCullMode::FRONT;
        else if ((state.cullControl & kCullBack) != 0)
            draw.cullMode = plume::RenderCullMode::BACK;
        else
            draw.cullMode = plume::RenderCullMode::NONE;
        draw.frontFace = (state.cullControl & kFrontClockwise) != 0 ? plume::RenderFrontFace::CLOCKWISE
                                                                     : plume::RenderFrontFace::COUNTER_CLOCKWISE;
        draw.depthBias = float(state.depthBias);
        draw.slopeScaledDepthBias = state.depthBiasSlope * slopeScale;
        draw.depthBiasEnabled = state.depthBias != 0 || draw.slopeScaledDepthBias != 0.0f;
        if (depthTarget)
        {
            draw.depthEnabled = (state.depthControl & kDepthEnable) != 0;
            draw.depthWriteEnabled = (state.depthControl & kDepthWrite) != 0;
            draw.depthFunction = Compare((state.depthControl >> 4) & 7);
            draw.stencilEnabled = (state.depthControl & kStencilEnable) != 0;
            if (draw.stencilEnabled)
            {
                draw.stencilReadMask = (state.stencilMasks >> 8) & 0xFF;
                draw.stencilWriteMask = (state.stencilMasks >> 16) & 0xFF;
                draw.stencilFrontFace = StencilFace(state.depthControl >> 8);
                draw.stencilBackFace = (state.depthControl & kBackFaceStencil) != 0 ? StencilFace(state.depthControl >> 20)
                                                                                     : draw.stencilFrontFace;
            }
        }
        return draw;
    }

    Pipelines::Pipelines(Context& context, const plume::RenderPipelineLayout& layout, float slopeScale,
        std::filesystem::path listFile, std::filesystem::path cacheFile, bool dynamicState, bool libraries)
        : context_(context), device_(context.Device()), layout_(layout), cache_(ShaderFormat(device_)),
          slopeScale_(slopeScale), dynamic_(dynamicState), libraries_(dynamicState && libraries)
    {
        if (!cacheFile.empty() && KeepsPipelineCache(device_))
        {
            cacheFile_ = std::move(cacheFile);
            LoadCache();
        }
        if (!listFile.empty())
            ReadList(listFile);
        if (!queue_.empty())
            Log("gpu: %zu pipelines in the list, created in the background", queue_.size());
        if (libraries_)
            QueueLibraries();
        // The threads stay for the pipelines the draws link libraries for.
        if (!queue_.empty() || libraries_)
            for (unsigned i = 0; i < WorkerCount(); i++)
                workers_.emplace_back([this] { WorkerMain(); });
    }

    Pipelines::~Pipelines()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        work_.notify_all();
        for (std::thread& worker : workers_)
            worker.join();
        if (list_ != nullptr)
            std::fclose(list_);
    }

    void Pipelines::ReadList(const std::filesystem::path& listFile)
    {
        if (std::FILE* file = host::OpenFile(listFile, "rb"))
        {
            uint32_t header[2] = {};
            bool valid = std::fread(header, sizeof(header), 1, file) == 1 && header[0] == kListMagic &&
                header[1] == kListVersion;
            while (valid)
            {
                PipelineKey key;
                uint32_t count = 0;
                if (std::fread(&key, sizeof(key), 1, file) != 1 || std::fread(&count, 4, 1, file) != 1 || count > kMaxListed)
                    break;
                auto input = std::make_shared<VertexInput>();
                input->elements.resize(count);
                if (count != 0 && std::fread(input->elements.data(), sizeof(VertexElement), count, file) != count)
                    break;
                if (std::fread(&count, 4, 1, file) != 1 || count > kMaxListed)
                    break;
                input->strides.resize(count);
                if (count != 0 && std::fread(input->strides.data(), 4, count, file) != count)
                    break;
                input->id = key.input;
                // A key whose shaders the cache lost (another shader database) is left out.
                if (!cache_.Has(key.vertexShader) || (key.pixelShader != 0 && !cache_.Has(key.pixelShader)))
                    continue;
                if (entries_.try_emplace(key, Entry{ State::Queued, std::move(input), nullptr }).second)
                    queue_.push_back(key);
            }
            std::fclose(file);
        }

        // The list is written again with the records kept: a list of another version, a damaged
        // tail, duplicates and keys the cache lost all go.
        std::error_code error;
        std::filesystem::create_directories(listFile.parent_path(), error);
        list_ = host::OpenFile(listFile, "wb");
        if (list_ == nullptr)
        {
            Log("gpu: cannot write the pipeline list %s; pipelines are not remembered", host::PathText(listFile).c_str());
            return;
        }
        const uint32_t header[2] = { kListMagic, kListVersion };
        std::fwrite(header, sizeof(header), 1, list_);
        for (const PipelineKey& key : queue_)
            AppendToList(key, *entries_.at(key).input);
        std::fflush(list_);
    }

    void Pipelines::LoadCache()
    {
        std::vector<uint8_t> file = host::ReadWholeFile(cacheFile_);
        if (LoadPipelineCache(device_, file, cache_.Hash()))
            loadedCache_ = std::move(file);
    }

    void Pipelines::SaveCache()
    {
        if (cacheFile_.empty())
            return;
        // Twice at most (after the list, after the libraries), from two threads maybe.
        std::lock_guard saveLock(saveMutex_);
        std::vector<uint8_t> file = SavePipelineCache(device_, cache_.Hash());
        if (file.empty() || file == loadedCache_)
            return;
        // Written beside it and renamed over it: the process may end in the middle of the write.
        std::filesystem::path temporary = cacheFile_;
        temporary += ".tmp";
        std::error_code error;
        std::filesystem::create_directories(cacheFile_.parent_path(), error);
        std::FILE* stream = host::OpenFile(temporary, "wb");
        bool written = stream != nullptr && std::fwrite(file.data(), 1, file.size(), stream) == file.size();
        if (stream != nullptr)
            written = std::fclose(stream) == 0 && written;
        if (written)
            std::filesystem::rename(temporary, cacheFile_, error);
        if (!written || error)
        {
            Log("gpu: cannot write the pipeline cache %s", host::PathText(cacheFile_).c_str());
            return;
        }
        Log("gpu: pipeline cache of %zu KB written", file.size() >> 10);
        loadedCache_ = std::move(file);
    }

    void Pipelines::AppendToList(const PipelineKey& key, const VertexInput& input)
    {
        if (list_ == nullptr)
            return;
        uint32_t elements = uint32_t(input.elements.size());
        uint32_t strides = uint32_t(input.strides.size());
        if (elements > kMaxListed || strides > kMaxListed)
            return;
        std::fwrite(&key, sizeof(key), 1, list_);
        std::fwrite(&elements, 4, 1, list_);
        std::fwrite(input.elements.data(), sizeof(VertexElement), elements, list_);
        std::fwrite(&strides, 4, 1, list_);
        std::fwrite(input.strides.data(), 4, strides, list_);
        // Flushed per record: the process may end without running destructors.
        std::fflush(list_);
    }

    const plume::RenderPipeline* Pipelines::Get(const PipelineKey& key, const VertexInput& input)
    {
        if (lastPipeline_ != nullptr && key == lastKey_)
            return lastPipeline_;
        const plume::RenderPipeline* pipeline = Find(key, input);
        if (pipeline != nullptr)
        {
            lastKey_ = key;
            lastPipeline_ = pipeline;
        }
        return pipeline;
    }


    const plume::RenderPipeline* Pipelines::Find(const PipelineKey& key, const VertexInput& input)
    {
        std::unique_lock lock(mutex_);
        auto it = entries_.find(key);
        bool inserted = it == entries_.end();
        if (inserted)
            it = entries_.emplace(key, Entry{ State::Creating, std::make_shared<const VertexInput>(input), nullptr }).first;
        Entry& entry = it->second;
        if (!inserted)
        {
            if (entry.state == State::Ready && !Outdated(key, entry))
            {
                // The whole pipeline replaces the linked one; the draws recorded before may still use it.
                if (entry.linked)
                    context_.Retire(std::shared_ptr<plume::RenderPipeline>(std::move(entry.linked)));
                return entry.pipeline.get();
            }
            if (entry.linked)
                return entry.linked.get();
            if (libraries_ && entry.state != State::Ready)
            {
                // Listed and not made yet, or being made by a background thread: linked from libraries
                // now, and the whole pipeline made first of all.
                auto start = std::chrono::steady_clock::now();
                std::unique_ptr<plume::RenderPipeline> linked = Link(lock, key, entry.input);
                if (linked)
                {
                    entry.linked = std::move(linked);
                    if (entry.state == State::Queued)
                    {
                        urgent_.push_back(key);
                        work_.notify_one();
                    }
                    const plume::RenderPipeline* result = entry.linked.get();
                    lock.unlock();
                    NoteDrawCost(2, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), key);
                    return result;
                }
                // The entry may have changed while the lock was released.
                if (entry.state == State::Ready && !Outdated(key, entry))
                    return entry.pipeline.get();
            }
            if (entry.state == State::Creating)
            {
                auto start = std::chrono::steady_clock::now();
                created_.wait(lock, [&] { return entry.state == State::Ready; });
                // Logged outside the lock: the background threads take it to finish their pipelines.
                lock.unlock();
                NoteDrawCost(0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), key);
                lock.lock();
            }
            if (entry.state == State::Ready && !Outdated(key, entry))
                return entry.pipeline.get();
            // Listed but not taken yet, or made for another slope factor: created here instead (the
            // threads skip it).
            entry.state = State::Creating;
        }
        else
        {
            if (libraries_)
            {
                // A new key: linked from libraries now, the whole pipeline made in the background first of all.
                auto start = std::chrono::steady_clock::now();
                std::unique_ptr<plume::RenderPipeline> linked = Link(lock, key, entry.input);
                if (linked)
                {
                    entry.linked = std::move(linked);
                    entry.state = State::Queued;
                    urgent_.push_back(key);
                    work_.notify_one();
                    const plume::RenderPipeline* result = entry.linked.get();
                    std::shared_ptr<const VertexInput> entryInput = entry.input;
                    lock.unlock();
                    AppendToList(key, *entryInput);
                    NoteDrawCost(2, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), key);
                    return result;
                }
            }
        }
        std::shared_ptr<const VertexInput> entryInput = entry.input;
        float slopeScale = slopeScale_;
        lock.unlock();

        auto start = std::chrono::steady_clock::now();
        std::unique_ptr<plume::RenderPipeline> pipeline = Create(key, *entryInput, slopeScale);
        NoteDrawCost(1, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), key);
        if (inserted && pipeline)
            AppendToList(key, *entryInput);

        lock.lock();
        // The draws recorded before may still use the one it replaces.
        if (entry.pipeline)
            context_.Retire(std::shared_ptr<plume::RenderPipeline>(std::move(entry.pipeline)));
        if (entry.linked)
            context_.Retire(std::shared_ptr<plume::RenderPipeline>(std::move(entry.linked)));
        entry.pipeline = std::move(pipeline);
        entry.slopeScale = slopeScale;
        entry.state = State::Ready;
        created_.notify_all();
        return entry.pipeline.get();
    }

    bool Pipelines::Outdated(const PipelineKey& key, const Entry& entry) const
    {
        return key.state.depthBiasSlope != 0 && entry.slopeScale != slopeScale_;
    }

    void Pipelines::SetSlopeScale(float slopeScale)
    {
        std::lock_guard lock(mutex_);
        slopeScale_ = slopeScale;
        lastPipeline_ = nullptr;
    }

    void Pipelines::NoteDrawCost(int kind, double ms, const PipelineKey& key)
    {
        auto now = std::chrono::steady_clock::now();
        if (cost_.since == std::chrono::steady_clock::time_point{})
            cost_.since = now;
        (kind == 1 ? cost_.created : kind == 2 ? cost_.linked : cost_.waited)++;
        (kind == 1 ? cost_.createdMs : kind == 2 ? cost_.linkedMs : cost_.waitedMs) += ms;
        cost_.maxMs = std::max(cost_.maxMs, ms);
        static uint32_t slow = 0;
        if (ms > 20.0 && slow < 64)
        {
            slow++;
            Log("gpu: a draw %s pipeline %016llX/%016llX for %.1f ms", kind == 1 ? "created" : kind == 2 ? "linked" : "waited for",
                (unsigned long long)key.vertexShader, (unsigned long long)key.pixelShader, ms);
        }
        std::chrono::duration<double> window = now - cost_.since;
        if (window.count() >= 10.0)
        {
            if (libraries_)
                Log("gpu: %.1f s: pipelines created at draws %u (%.1f ms), linked %u (%.1f ms), waited for %u (%.1f ms), longest %.1f ms",
                    window.count(), cost_.created, cost_.createdMs, cost_.linked, cost_.linkedMs, cost_.waited, cost_.waitedMs,
                    cost_.maxMs);
            else
                Log("gpu: %.1f s: pipelines created at draws %u (%.1f ms), waited for %u (%.1f ms), longest %.1f ms",
                    window.count(), cost_.created, cost_.createdMs, cost_.waited, cost_.waitedMs, cost_.maxMs);
            cost_ = {};
            cost_.since = now;
        }
    }

    void Pipelines::WorkerMain()
    {
        host::SetCurrentThreadName("gpu pipelines");
        host::LowerCurrentThreadPriority();
        auto start = std::chrono::steady_clock::now();
        std::unique_lock lock(mutex_);
        for (;;)
        {
            if (stopping_)
                return;
            // The whole pipelines of the keys the draws linked a pipeline for, then the listed ones.
            const bool urgent = !urgent_.empty();
            if (urgent || !queue_.empty())
            {
                std::deque<PipelineKey>& queue = urgent ? urgent_ : queue_;
                PipelineKey key = queue.front();
                queue.pop_front();
                Entry& entry = entries_.at(key);
                if (entry.state != State::Queued)
                    continue;
                entry.state = State::Creating;
                if (!urgent)
                    busy_++;
                std::shared_ptr<const VertexInput> input = entry.input;
                float slopeScale = slopeScale_;
                lock.unlock();
                std::unique_ptr<plume::RenderPipeline> pipeline = Create(key, *input, slopeScale);
                lock.lock();
                if (!urgent)
                    busy_--;
                entry.pipeline = std::move(pipeline);
                entry.slopeScale = slopeScale;
                entry.state = State::Ready;
                created_.notify_all();
                continue;
            }
            // The thread that finishes the last listed pipeline reports how long the list took and keeps
            // the pipeline cache.
            if (busy_ == 0 && !reported_)
            {
                reported_ = true;
                std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;
                Log("gpu: the pipeline list was created in %.1f s", seconds.count());
                lock.unlock();
                SaveCache();
                lock.lock();
                continue;
            }
            if (!libraryQueue_.empty())
            {
                LibraryJob job = libraryQueue_.front();
                libraryQueue_.pop_front();
                libraryBusy_++;
                RunLibraryJob(lock, job);
                libraryBusy_--;
                continue;
            }
            // Likewise for the libraries: the cache is kept again with them.
            if (libraries_ && libraryBusy_ == 0 && !librariesReported_)
            {
                librariesReported_ = true;
                std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;
                Log("gpu: %zu pipeline libraries made in %.1f s", librariesMade_, seconds.count());
                lock.unlock();
                SaveCache();
                lock.lock();
                continue;
            }
            // Wait for the next key a draw links a pipeline for.
            work_.wait(lock);
        }
    }

    const plume::RenderShader* Pipelines::Shader(uint64_t key, int* stage)
    {
        std::lock_guard lock(shaderMutex_);
        auto it = shaders_.find(key);
        if (it != shaders_.end())
        {
            if (stage != nullptr)
                *stage = shaderStages_[key];
            return it->second.get();
        }
        std::vector<uint8_t> code = cache_.Code(key);
        std::unique_ptr<plume::RenderShader> shader;
        shaderStages_[key] = SpirvStage(code);
        if (stage != nullptr)
            *stage = shaderStages_[key];
        if (!code.empty())
            shader = device_.createShader(code.data(), code.size(), "main", ShaderFormat(device_));
        else
            Log("gpu: shader %016llX is not in the shader cache; its draws are skipped", (unsigned long long)key);
        return shaders_.emplace(key, std::move(shader)).first->second.get();
    }

    std::unique_ptr<plume::RenderPipeline> Pipelines::Create(const PipelineKey& key, const VertexInput& input,
        float slopeScale)
    {
        const plume::RenderShader* vertexShader = Shader(key.vertexShader);
        const plume::RenderShader* pixelShader = key.pixelShader != 0 ? Shader(key.pixelShader) : nullptr;
        if (vertexShader == nullptr || (key.pixelShader != 0 && pixelShader == nullptr))
            return nullptr;

        std::vector<plume::RenderInputSlot> slots;
        std::vector<plume::RenderInputElement> elements;
        if (!InputLayout(input, slots, elements))
            return nullptr;

        const RenderState& state = key.state;
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = &layout_;
        desc.vertexShader = vertexShader;
        desc.pixelShader = pixelShader;
        desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
        desc.inputSlots = slots.data();
        desc.inputSlotsCount = uint32_t(slots.size());
        desc.inputElements = elements.data();
        desc.inputElementsCount = uint32_t(elements.size());
        desc.multisampling.sampleCount = plume::RenderSampleCounts(key.samples);
        desc.alphaToCoverageEnabled = state.alphaToCoverage != 0;
        desc.depthClipEnabled = true;
        if ((state.cullControl & kCullFront) != 0)
            desc.cullMode = plume::RenderCullMode::FRONT;
        else if ((state.cullControl & kCullBack) != 0)
            desc.cullMode = plume::RenderCullMode::BACK;
        else
            desc.cullMode = plume::RenderCullMode::NONE;
        desc.frontFace = (state.cullControl & kFrontClockwise) != 0 ? plume::RenderFrontFace::CLOCKWISE
                                                                      : plume::RenderFrontFace::COUNTER_CLOCKWISE;
        desc.depthBias = state.depthBias;
        // The slope is per guest pixel (Scale::Slope).
        desc.slopeScaledDepthBias = state.depthBiasSlope * slopeScale;
        // The blend color and the stencil reference are set per draw (Draws::Draw). On every draw
        // pipeline alike, so that a value set on the list outlives a change of pipeline on Vulkan.
        desc.dynamicBlendConstantsEnabled = true;
        desc.dynamicStencilReferenceEnabled = true;
        // With dynamic state the cull mode, the depth bias and the depth and stencil state below are not used:
        // the draws set them (DrawStateOf).
        desc.dynamicRasterDepthStencilEnabled = dynamic_;
        // The vertex shader specialized for the fetch descriptors of the key: each vfetch compiles to its
        // element's format alone, instead of a branch over every format that the shader runs per vertex.
        plume::RenderSpecConstant specConstants[DrawShared::kVertexElements + 1];
        uint32_t specConstantCount = 0;
        for (uint32_t i = 0; i < DrawShared::kVertexElements && i < input.elements.size(); i++)
            if (key.vertexFetch[i] != 0)
                specConstants[specConstantCount++] = plume::RenderSpecConstant(1 + i, key.vertexFetch[i]);
        // The vertex shader specialized for draws without user clip planes: it computes and exports no clip
        // distance (each was zero, which clips nothing).
        if ((key.clipPlanes & PipelineKey::kSpecialized) != 0)
            specConstants[specConstantCount++] = plume::RenderSpecConstant(17, key.clipPlanes & ~PipelineKey::kSpecialized);
        desc.specConstants = specConstants;
        desc.specConstantsCount = specConstantCount;
        if ((key.targets & 1) != 0)
        {
            desc.renderTargetFormat[0] = Targets::kColorFormat;
            desc.renderTargetBlend[0] = Blend(state.blendControl, state.colorMask);
            desc.renderTargetCount = 1;
        }
        if ((key.targets & 2) != 0)
        {
            desc.depthTargetFormat = Targets::kDepthFormat;
            desc.depthEnabled = (state.depthControl & kDepthEnable) != 0;
            desc.depthWriteEnabled = (state.depthControl & kDepthWrite) != 0;
            desc.depthFunction = Compare((state.depthControl >> 4) & 7);
            desc.stencilEnabled = (state.depthControl & kStencilEnable) != 0;
            if (desc.stencilEnabled)
            {
                // The pipeline's reference stays 0: Plume's D3D12 backend sets it only when it
                // differs from the last pipeline's, so it never overrides the draw's.
                desc.stencilReadMask = (state.stencilMasks >> 8) & 0xFF;
                desc.stencilWriteMask = (state.stencilMasks >> 16) & 0xFF;
                desc.stencilFrontFace = StencilFace(state.depthControl >> 8);
                desc.stencilBackFace = (state.depthControl & kBackFaceStencil) != 0
                    ? StencilFace(state.depthControl >> 20)
                    : desc.stencilFrontFace;
            }
        }
        std::unique_ptr<plume::RenderPipeline> pipeline = device_.createGraphicsPipeline(desc);
        if (!IsCreated(pipeline.get()))
        {
            Log("gpu: cannot create the pipeline of shaders %016llX and %016llX; their draws are skipped",
                (unsigned long long)key.vertexShader, (unsigned long long)key.pixelShader);
            return nullptr;
        }
        return pipeline;
    }

    Pipelines::LibraryKey Pipelines::LibraryKeyOf(uint32_t part, const PipelineKey& key) const
    {
        const uint64_t combo = Combo(key.samples, key.targets);
        const uint64_t alphaToCoverage = key.state.alphaToCoverage != 0 ? 1ull << 16 : 0;
        switch (part)
        {
        case kVertexInput:
            return { key.input, 0 };
        case kVertexShader:
            return { key.vertexShader, combo };
        case kPixelShader:
            return { key.pixelShader, combo | alphaToCoverage };
        default:
            return { uint64_t(key.state.blendControl) | uint64_t(key.state.colorMask) << 32, combo | alphaToCoverage };
        }
    }

    std::unique_ptr<plume::RenderPipeline> Pipelines::CreateLibrary(uint32_t part, const LibraryKey& key, const VertexInput* input)
    {
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = &layout_;
        desc.libraryParts = 1u << part;
        desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
        desc.depthClipEnabled = true;
        desc.dynamicBlendConstantsEnabled = true;
        desc.dynamicStencilReferenceEnabled = true;
        desc.dynamicRasterDepthStencilEnabled = true;
        // The vertex input has no render target state; the other parts have the key's (their render passes must
        // be compatible), and the pixel shader and blending parts the same multisampling.
        if (part != kVertexInput)
        {
            desc.multisampling.sampleCount = plume::RenderSampleCounts(ComboSamples(key.b));
            desc.alphaToCoverageEnabled = part != kVertexShader && ComboAlphaToCoverage(key.b);
            if ((ComboTargets(key.b) & 1) != 0)
            {
                desc.renderTargetFormat[0] = Targets::kColorFormat;
                desc.renderTargetCount = 1;
            }
            if ((ComboTargets(key.b) & 2) != 0)
                desc.depthTargetFormat = Targets::kDepthFormat;
        }
        std::vector<plume::RenderInputSlot> slots;
        std::vector<plume::RenderInputElement> elements;
        switch (part)
        {
        case kVertexInput:
            if (input == nullptr || !InputLayout(*input, slots, elements))
                return nullptr;
            desc.inputSlots = slots.data();
            desc.inputSlotsCount = uint32_t(slots.size());
            desc.inputElements = elements.data();
            desc.inputElementsCount = uint32_t(elements.size());
            break;
        case kVertexShader:
            // Not specialized: the fetch descriptors and the clip planes are read per draw.
            desc.vertexShader = Shader(key.a);
            if (desc.vertexShader == nullptr)
                return nullptr;
            break;
        case kPixelShader:
            if (key.a != 0)
            {
                desc.pixelShader = Shader(key.a);
                if (desc.pixelShader == nullptr)
                    return nullptr;
            }
            break;
        default:
            if (desc.renderTargetCount != 0)
                desc.renderTargetBlend[0] = Blend(uint32_t(key.a), uint32_t(key.a >> 32));
            break;
        }
        std::unique_ptr<plume::RenderPipeline> library = device_.createGraphicsPipeline(desc);
        if (!IsCreated(library.get()))
        {
            Log("gpu: cannot create the pipeline library %u of %016llX/%llX", part, (unsigned long long)key.a,
                (unsigned long long)key.b);
            return nullptr;
        }
        return library;
    }

    std::unique_ptr<plume::RenderPipeline> Pipelines::Link(std::unique_lock<std::mutex>& lock, const PipelineKey& key,
        const std::shared_ptr<const VertexInput>& input)
    {
        const plume::RenderPipeline* parts[kLibraryParts] = {};
        // The vertex shader's library first: when it is not ready the draw does not link (making it here would
        // take longer than the whole pipeline); the threads make it first of all.
        static constexpr uint32_t kOrder[] = { kVertexShader, kVertexInput, kPixelShader, kBlending };
        for (uint32_t part : kOrder)
        {
            const LibraryKey libraryKey = LibraryKeyOf(part, key);
            auto [it, inserted] = libraryMaps_[part].try_emplace(libraryKey);
            Library& library = it->second; // stays where it is: the map's nodes do not move
            // A vertex shader whose library exists for other formats or another sample count has that library made
            // here: the driver reuses the compiled shader for color targets (a fraction of a millisecond; depth-only
            // targets take a compile, about 12 ms on RADV).
            if (part == kVertexShader && library.state != State::Ready && !vertexShadersMade_.contains(key.vertexShader))
            {
                if (library.state == State::Queued)
                {
                    libraryQueue_.push_front({ part, libraryKey });
                    work_.notify_one();
                }
                return nullptr;
            }
            if (library.state == State::Creating)
                created_.wait(lock, [&] { return library.state == State::Ready; });
            else if (library.state == State::Queued)
            {
                library.state = State::Creating;
                lock.unlock();
                std::unique_ptr<plume::RenderPipeline> made = CreateLibrary(part, libraryKey, input.get());
                lock.lock();
                if (part == kVertexShader && made)
                    vertexShadersMade_.insert(key.vertexShader);
                library.library = std::move(made);
                library.state = State::Ready;
                librariesMade_++;
                created_.notify_all();
            }
            if (!library.library)
                return nullptr;
            parts[part] = library.library.get();
        }
        lock.unlock();
        plume::RenderGraphicsPipelineDesc desc;
        desc.pipelineLayout = &layout_;
        desc.libraries = parts;
        desc.librariesCount = kLibraryParts;
        desc.multisampling.sampleCount = plume::RenderSampleCounts(key.samples);
        if ((key.targets & 1) != 0)
        {
            desc.renderTargetFormat[0] = Targets::kColorFormat;
            desc.renderTargetCount = 1;
        }
        if ((key.targets & 2) != 0)
            desc.depthTargetFormat = Targets::kDepthFormat;
        std::unique_ptr<plume::RenderPipeline> linked = device_.createGraphicsPipeline(desc);
        lock.lock();
        if (!IsCreated(linked.get()))
        {
            LOG_ONCE("gpu: a pipeline could not be linked from its libraries; such draws make their whole pipeline");
            return nullptr;
        }
        return linked;
    }

    void Pipelines::QueueLibraries()
    {
        // The listed keys' formats and sample counts, the most used first, and their shaders' libraries.
        std::unordered_map<uint64_t, uint32_t> combos;
        for (const PipelineKey& key : queue_)
            combos[Combo(key.samples, key.targets)]++;
        for (const auto& [combo, count] : combos)
            listedCombos_.push_back(uint32_t(combo));
        std::sort(listedCombos_.begin(), listedCombos_.end(),
            [&](uint32_t a, uint32_t b) { return combos[a] != combos[b] ? combos[a] > combos[b] : a < b; });
        // None listed: the scene's targets, both, at the most samples a guest surface has (4).
        if (listedCombos_.empty())
            listedCombos_.push_back(uint32_t(Combo(4, 3)));
        auto queue = [&](uint32_t part, const LibraryKey& key) {
            if (libraryMaps_[part].try_emplace(key).second)
                libraryQueue_.push_back({ part, key });
        };
        for (const PipelineKey& key : queue_)
            queue(kVertexShader, LibraryKeyOf(kVertexShader, key));
        for (const PipelineKey& key : queue_)
            queue(kPixelShader, LibraryKeyOf(kPixelShader, key));
        // Then every shader of the cache: its stage is found out by the thread that takes it.
        for (uint64_t shader : cache_.Keys())
            libraryQueue_.push_back({ kLibraryParts, { shader, 0 } });
        Log("gpu: pipeline libraries of %zu shaders made in the background (%zu target combinations listed)",
            cache_.Keys().size(), listedCombos_.size());
    }

    void Pipelines::RunLibraryJob(std::unique_lock<std::mutex>& lock, const LibraryJob& job)
    {
        if (job.part == kLibraryParts)
        {
            // A shader of the cache: its library for the most used formats and sample count. A draw with other
            // formats makes its own there: in a fraction of a millisecond for a vertex shader the driver has
            // compiled for color targets (its compiled code is reused), about a millisecond for a pixel shader.
            lock.unlock();
            int stage = -1;
            const bool made = Shader(job.key.a, &stage) != nullptr;
            lock.lock();
            const uint32_t part = stage == 0 ? kVertexShader : stage == 4 ? kPixelShader : kLibraryParts;
            if (!made || part == kLibraryParts)
                return;
            const LibraryKey key{ job.key.a, listedCombos_.front() };
            if (libraryMaps_[part].try_emplace(key).second)
                libraryQueue_.push_front({ part, key });
            return;
        }
        Library& library = libraryMaps_[job.part][job.key];
        if (library.state != State::Queued)
            return;
        library.state = State::Creating;
        lock.unlock();
        std::unique_ptr<plume::RenderPipeline> made = CreateLibrary(job.part, job.key, nullptr);
        lock.lock();
        if (job.part == kVertexShader && made)
            vertexShadersMade_.insert(job.key.a);
        library.library = std::move(made);
        library.state = State::Ready;
        librariesMade_++;
        created_.notify_all();
    }
}
