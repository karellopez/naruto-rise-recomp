// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// Guest draws: recording of each draw over its pipeline, with its constants, vertices and indices.

#include "gpu/renderer/draws.h"

#include "gpu/renderer/backend.h"
#include "gpu/renderer/buffers.h"
#include "gpu/renderer/constant_ring.h"
#include "gpu/renderer/context.h"
#include "gpu/renderer/descriptors.h"
#include "gpu/renderer/targets.h"
#include "gpu/renderer/textures.h"
#include "log.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>

namespace gpu
{
    namespace
    {
        // RB_DEPTHCONTROL: stencil test on.
        constexpr uint32_t kStencilEnable = 0x1;
        // RB_BLENDCONTROL's color fields (source factor, operation, destination factor): ONE, ADD,
        // ZERO is no blending.
        constexpr uint32_t kColorBlendMask = 0x1FFF;
        constexpr uint32_t kOpaqueColorBlend = 0x0001;

        // The blend color of a draw: its constant color, or its alpha for the constant alpha factors.
        bool UsesBlendColor(uint32_t control, bool& alphaOnly)
        {
            bool color = false;
            bool alpha = false;
            for (uint32_t factor : { control & 0x1F, (control >> 8) & 0x1F, (control >> 16) & 0x1F, (control >> 24) & 0x1F })
            {
                color |= factor == 12 || factor == 13;
                alpha |= factor == 14 || factor == 15;
            }
            if (color && alpha)
                LOG_ONCE("gpu: a blend uses both the constant color and the constant alpha; the color is used");
            alphaOnly = alpha && !color;
            return color || alpha;
        }

        // A draw that leaves out one target of the framebuffer the last draw bound is drawn in that
        // framebuffer (Draws::Draw). ROAN_PERF_KEEP=0: in a framebuffer of its own targets, as before.
        bool KeepTargets()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_KEEP");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        // The vertex shaders of the draws specialized for their fetch descriptors (Vulkan): the translated
        // vfetch decodes each element by its descriptor, a branch over every vertex format run per vertex
        // (about 16 KB of code a vertex shader, which every change of shader fetches again). Each pipeline is
        // made for the descriptors of its draws, so a shader takes only its elements' formats. The same
        // decoding of the same descriptors. ROAN_PERF_VFETCH=0: the descriptors read per draw, as before.
        bool SpecializeFetch()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_VFETCH");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        // The vertex shaders of the draws specialized for whether the draws have user clip planes (Vulkan):
        // every translated vertex shader computes six clip distances from the planes read per draw and
        // exports them, though nearly every draw has none (all zero, which clips nothing). ROAN_PERF_CLIP=0:
        // the planes read per draw, as before.
        bool SpecializeClip()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_CLIP");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        // The cull mode, the depth bias and the depth and stencil state of the draws set on the command list
        // (dynamic state) instead of held by their pipelines, so that draws which differ only there share a
        // pipeline: fewer pipelines to make, and their parts can be libraries made ahead (Pipelines). The same
        // values. ROAN_PERF_DYNAMIC=0: in the pipelines, as before (and no pipeline libraries).
        bool DynamicState()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_DYNAMIC");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        // Pipeline libraries (Pipelines), on top of dynamic state: a draw whose pipeline is not ready links one
        // from libraries made ahead instead of waiting for the driver to compile it. ROAN_PERF_LIBRARIES=0: a
        // draw makes its whole pipeline, as before.
        bool PipelineLibraries()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_LIBRARIES");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        bool Same(const VertexStreams& a, const VertexStreams& b)
        {
            if (a.count != b.count)
                return false;
            for (uint32_t i = 0; i < a.count; i++)
                if (a.views[i].buffer != b.views[i].buffer || a.views[i].size != b.views[i].size ||
                    a.slots[i].stride != b.slots[i].stride)
                    return false;
            return true;
        }

        bool Same(const plume::RenderIndexBufferView& a, const plume::RenderIndexBufferView& b)
        {
            return a.buffer == b.buffer && a.size == b.size && a.format == b.format;
        }
    }

    Draws::Draws(Context& context, Targets& targets, Descriptors& descriptors, Textures& textures, Buffers& buffers,
        const ConstantRing& vertexRing, const ConstantRing& pixelRing, Scale scale, bool transparencyAa,
        const std::filesystem::path& pipelineList, const std::filesystem::path& pipelineCache)
        : context_(context), targets_(targets), descriptors_(descriptors), textures_(textures), buffers_(buffers),
          vertexRing_(vertexRing), pixelRing_(pixelRing), scale_(scale), transparencyAa_(transparencyAa)
    {
        layout_ = CreateDrawLayout(context.Device(), descriptors.SetLayouts(), Descriptors::kSetCount);
        specializeFetch_ = SpecializeFetch() && ShaderFormat(context.Device()) == plume::RenderShaderFormat::SPIRV;
        specializeClip_ = SpecializeClip() && ShaderFormat(context.Device()) == plume::RenderShaderFormat::SPIRV;
        dynamicState_ = DynamicState() && HasDynamicDrawState(context.Device());
        const bool libraries = dynamicState_ && PipelineLibraries() && HasPipelineLibraries(context.Device());
        Log("gpu: draw state %s, pipeline libraries %s", dynamicState_ ? "dynamic" : "in the pipelines", libraries ? "on" : "off");
        pipelines_ = std::make_unique<Pipelines>(context, *layout_, scale.Slope(), pipelineList, pipelineCache, dynamicState_,
            libraries);
    }

    Draws::~Draws() = default;

    void Draws::SetScale(const Scale& scale)
    {
        scale_ = scale;
        pipelines_->SetSlopeScale(scale.Slope());
    }

    plume::RenderBufferReference Draws::Shared(const SharedConstants& shared)
    {
        // SharedConstants has no padding (its size is asserted), so equal values have equal bytes.
        if (shared_.submission != context_.OpenSubmission() || memcmp(&shared_.values, &shared, sizeof(shared)) != 0)
        {
            constexpr uint64_t kBytes = (sizeof(SharedConstants) + Context::kConstantAlignment - 1) & ~(Context::kConstantAlignment - 1);
            shared_.upload = context_.Allocate(kBytes, Context::kConstantAlignment);
            memcpy(shared_.upload.data, &shared, sizeof(shared));
            shared_.values = shared;
            shared_.submission = context_.OpenSubmission();
        }
        return shared_.upload.Reference();
    }

    plume::RenderBufferReference Draws::Constants(ConstantUpload& last, const ConstantRing& ring, const ConstantRange& range)
    {
        // Only the range is copied: the draw's shaders read no register past it, except through a
        // relative index past the end of an array (ShaderInfo::constantRegisters). The upload still
        // spans the whole register file, so that such a read stays inside the buffer.
        if (range.position != last.position || last.submission != context_.OpenSubmission())
        {
            last.upload = context_.Allocate(kConstantRegisters * kConstantRegisterBytes, Context::kConstantAlignment);
            memcpy(last.upload.data, ring.Data(range), range.bytes);
            last.position = range.position;
            last.submission = context_.OpenSubmission();
        }
        return last.upload.Reference();
    }

    void Draws::Draw(const DrawOp& op)
    {
        PipelineKey key;
        key.vertexShader = op.vertexShader;
        key.pixelShader = op.pixelShader;
        key.input = op.input->id;
        key.state = op.state;
        key.samples = targets_.HostSamples(op.color.key != 0 ? op.color.samples : op.depth.samples);
        key.targets = (op.color.key != 0 ? 1 : 0) | (op.depth.key != 0 ? 2 : 0);
        if (specializeFetch_)
            for (size_t i = 0; i < op.input->elements.size() && i < DrawShared::kVertexElements; i++)
                key.vertexFetch[i] = op.shared.vertexFetch[i];
        if (specializeClip_)
        {
            // The planes' bytes: a plane with any bit set (-0 too) counts.
            static const float kNoPlanes[DrawShared::kClipPlaneCount][4] = {};
            const bool planes = memcmp(op.shared.clipPlanes, kNoPlanes, sizeof(kNoPlanes)) != 0;
            key.clipPlanes = PipelineKey::kSpecialized | (planes ? 1 : 0);
        }
        // Without a depth-stencil target the depth and stencil state does not reach the pipeline.
        if (op.depth.key == 0)
        {
            key.state.depthControl = 0;
            key.state.stencilMasks = 0;
            key.state.depthBias = 0;
            key.state.depthBiasSlope = 0;
        }
        // Transparency anti-aliasing: an alpha-tested draw of opaque color into a multisampled target
        // spreads its cut-out edge over the samples (alpha to coverage of the shader's sharpened
        // alpha) instead of the test. A blended draw keeps the test: its alpha weighs the color, and
        // the sharpened alpha would turn soft sprites into solid quads.
        const bool alphaToCoverage = transparencyAa_ && op.color.key != 0 && key.samples > 1 &&
            (op.shared.specConstants & kSpecAlphaTest) != 0 &&
            (op.state.blendControl & kColorBlendMask) == kOpaqueColorBlend;
        if (alphaToCoverage)
            key.state.alphaToCoverage = 1;
        // The title alternates draws with both targets, draws without the depth-stencil (depth and
        // stencil off) and depth-only draws (no color target) on the same surfaces, and a framebuffer
        // of other targets ends the render pass, with a barrier that waits for the GPU's draws so far.
        // A draw that leaves out the depth-stencil or the color target of the last draw's framebuffer
        // (the same size and sample count) is drawn in that framebuffer instead: without the depth
        // and stencil test, or with no color written (a depth-only draw has no pixel shader of its own
        // to write one, and no alpha to coverage, which would take a coverage from it), it writes what
        // it writes alone.
        SurfaceDesc color = op.color;
        SurfaceDesc depth = op.depth;
        if (KeepTargets() && targets_.HasLastDraw())
        {
            const SurfaceDesc& lastColor = targets_.LastColor();
            const SurfaceDesc& lastDepth = targets_.LastDepth();
            if (op.color.key != 0 && op.depth.key == 0 && lastColor == op.color && lastDepth.key != 0 &&
                lastDepth.width == op.color.width && lastDepth.height == op.color.height &&
                targets_.HostSamples(lastDepth.samples) == key.samples)
            {
                depth = lastDepth;
                key.targets |= 2;
            }
            else if (op.color.key == 0 && op.depth.key != 0 && lastDepth == op.depth && lastColor.key != 0 &&
                lastColor.width == op.depth.width && lastColor.height == op.depth.height &&
                targets_.HostSamples(lastColor.samples) == key.samples && key.state.alphaToCoverage == 0)
            {
                color = lastColor;
                key.targets |= 1;
                key.state.colorMask = 0;
                key.state.blendControl = 0x00010001; // no blending: the mask writes nothing either way
            }
        }
        // With dynamic state the key leaves out what the draw sets on the command list.
        DynamicDrawState drawState;
        if (dynamicState_)
        {
            drawState = DrawStateOf(key.state, (key.targets & 2) != 0, scale_.Slope());
            key.state.depthControl = 0;
            key.state.stencilMasks = 0;
            key.state.cullControl = 0;
            key.state.depthBias = 0;
            key.state.depthBiasSlope = 0;
        }
        const plume::RenderPipeline* pipeline = pipelines_->Get(key, *op.input);
        if (pipeline == nullptr)
            return;
        const SurfaceDesc& target = op.color.key != 0 ? op.color : op.depth;
        const Rect guestScissor = Intersect(op.scissor, { 0, 0, int32_t(target.width), int32_t(target.height) });
        if (guestScissor.Empty())
            return;
        const Rect scissor = scale_.Map(guestScissor);
        plume::RenderCommandList& list = context_.Commands();

        // The state the last draw set stays unless the command list changed or another pass claimed
        // the graphics state in between.
        if (!context_.ClaimGraphicsState(this))
            state_ = ListState();

        // Vertex streams and indices: the copied ones from the upload buffers, the hosted ones from their
        // host copies; a draw whose host copy is missing is skipped.
        Context::Upload vertices;
        if (!op.vertices.empty())
        {
            vertices = context_.Allocate(op.vertices.size(), 16);
            memcpy(vertices.data, op.vertices.data(), op.vertices.size());
        }
        const VertexInput& input = *op.input;
        VertexStreams streams;
        streams.count = uint32_t(input.strides.size());
        for (uint32_t i = 0; i < streams.count; i++)
        {
            const HostedStream& hosted = op.hosted[i];
            if (hosted.bytes == 0)
            {
                uint32_t end = i + 1 < streams.count ? op.streamOffsets[i + 1] : uint32_t(op.vertices.size());
                streams.views[i] = plume::RenderVertexBufferView(
                    plume::RenderBufferReference(vertices.buffer, vertices.offset + op.streamOffsets[i]), end - op.streamOffsets[i]);
            }
            else if (plume::RenderBuffer* buffer = buffers_.Bind(list, BufferKey{ hosted.address, hosted.bytes }))
            {
                streams.views[i] = plume::RenderVertexBufferView(plume::RenderBufferReference(buffer, hosted.offset), hosted.size);
            }
            else
            {
                LOG_ONCE("gpu: a draw reads a vertex buffer the host has no copy of; it is skipped");
                return;
            }
            streams.slots[i] = plume::RenderInputSlot(i, input.strides[i]);
        }
        const HostedIndices& hostedIndices = op.hostedIndices;
        plume::RenderIndexBufferView indexView;
        if (hostedIndices.key.bytes != 0)
        {
            plume::RenderBuffer* buffer = buffers_.Bind(list, hostedIndices.key);
            if (buffer == nullptr)
            {
                LOG_ONCE("gpu: a draw reads an index buffer the host has no copy of; it is skipped");
                return;
            }
            bool index32 = hostedIndices.key.format == BufferFormat::Index32;
            indexView = plume::RenderIndexBufferView(plume::RenderBufferReference(buffer, 0),
                hostedIndices.key.bytes & (index32 ? ~3u : ~1u), index32 ? plume::RenderFormat::R32_UINT : plume::RenderFormat::R16_UINT);
        }
        else
        {
            Context::Upload indices = context_.Allocate(op.indices.size() * 4, 4);
            memcpy(indices.data, op.indices.data(), op.indices.size() * 4);
            indexView = plume::RenderIndexBufferView(indices.Reference(), uint32_t(op.indices.size() * 4),
                plume::RenderFormat::R32_UINT);
        }

        // A slot the last draw bound to the same texture keeps its descriptors and its barrier, unless
        // a texture was uploaded, released, resolved or read back since. A fresh state holds the
        // binding of no texture in every slot, which is what binding one gives.
        if (uint64_t changes = textures_.Changes(); state_.textureChanges != changes)
        {
            state_.textures = {};
            state_.bindings = {};
            state_.textureSlots = 0;
            state_.textureChanges = changes;
        }
        // The draw's shared constants: the capture's part, then the descriptor indices of its textures.
        SharedConstants& shared = drawShared_;
        shared.draw = op.shared;
        if (alphaToCoverage)
            shared.draw.specConstants = (shared.draw.specConstants & ~kSpecAlphaTest) | kSpecAlphaToCoverage;
        // A slot with no texture in the draw nor in the state has the binding of none in both, so only
        // the slots with a texture on either side are compared.
        static const DrawTexture kNoTexture;
        for (uint32_t slots = op.textureSlots | state_.textureSlots; slots != 0; slots &= slots - 1)
        {
            const uint32_t slot = uint32_t(std::countr_zero(slots));
            const DrawTexture& texture = (op.textureSlots & (1u << slot)) != 0 ? op.textures[slot] : kNoTexture;
            if (state_.textures[slot] != texture)
            {
                state_.bindings[slot] = textures_.Bind(list, texture);
                state_.textures[slot] = texture;
            }
        }
        state_.textureSlots = op.textureSlots;
        for (uint32_t slot = 0; slot < SharedConstants::kFetchSlots; slot++)
        {
            const TextureBinding& binding = state_.bindings[slot];
            shared.texture2D[slot] = binding.texture2D;
            shared.textureCube[slot] = binding.textureCube;
            shared.sampler[slot] = binding.sampler;
        }
        targets_.BindForDraw(list, color, depth);

        DrawConstants constants;
        constants.vertex = Constants(vertexConstants_, vertexRing_, op.vertexConstants);
        constants.pixel = Constants(pixelConstants_, pixelRing_, op.pixelConstants);
        constants.shared = Shared(shared);

        if (!state_.layoutSet)
        {
            list.setGraphicsPipelineLayout(layout_.get());
            descriptors_.Bind(list);
            state_.layoutSet = true;
        }
        if (pipeline != state_.pipeline)
        {
            list.setPipeline(pipeline);
            state_.pipeline = pipeline;
        }
        if (dynamicState_)
        {
            SetDynamicDrawState(list, drawState, state_.drawState);
            state_.drawState = drawState;
        }
        BindDrawConstants(list, constants, state_.constants);
        state_.constants = constants;

        bool alphaOnly = false;
        if (op.color.key != 0 && UsesBlendColor(op.state.blendControl, alphaOnly))
        {
            std::array<float, 4> color = op.blendColor;
            if (alphaOnly)
                std::fill(color.begin(), color.begin() + 3, op.blendColor[3]);
            if (!state_.blendFactor || *state_.blendFactor != color)
            {
                SetBlendConstants(list, color);
                state_.blendFactor = color;
            }
        }
        if (op.depth.key != 0 && (op.state.depthControl & kStencilEnable) != 0 && state_.stencilReference != op.stencilReference)
        {
            SetStencilReference(list, op.stencilReference);
            state_.stencilReference = op.stencilReference;
        }

        // Each edge alone, as the scissor and the targets' sizes are mapped.
        const float left = scale_.CoordinateX(op.viewport[0]);
        const float top = scale_.CoordinateY(op.viewport[1]);
        const plume::RenderViewport viewport(left, top, scale_.CoordinateX(op.viewport[0] + op.viewport[2]) - left,
            scale_.CoordinateY(op.viewport[1] + op.viewport[3]) - top, op.viewport[4], op.viewport[5]);
        if (!state_.viewport || *state_.viewport != viewport)
        {
            list.setViewports(&viewport, 1);
            state_.viewport = viewport;
        }
        if (!state_.scissor || *state_.scissor != scissor)
        {
            const plume::RenderRect rect(scissor.left, scissor.top, scissor.right, scissor.bottom);
            list.setScissors(&rect, 1);
            state_.scissor = scissor;
        }
        if (!state_.streams || !Same(*state_.streams, streams))
        {
            list.setVertexBuffers(0, streams.views.data(), streams.count, streams.slots.data());
            state_.streams = streams;
        }
        if (!state_.indices || !Same(*state_.indices, indexView))
        {
            list.setIndexBuffer(&indexView);
            state_.indices = indexView;
        }
        if (hostedIndices.key.bytes != 0)
            list.drawIndexedInstanced(hostedIndices.count, 1, hostedIndices.first, hostedIndices.baseVertex, 0);
        else
            list.drawIndexedInstanced(uint32_t(op.indices.size()), 1, 0, 0, 0);
    }
}
