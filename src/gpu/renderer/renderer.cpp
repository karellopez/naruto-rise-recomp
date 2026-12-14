// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// The renderer: device creation and the owner thread that runs the posted operations.

#include "gpu/renderer/renderer.h"

#include "gpu/renderer/backend.h"
#include "gpu/renderer/buffers.h"
#include "gpu/renderer/constant_ring.h"
#include "gpu/renderer/context.h"
#include "gpu/renderer/descriptors.h"
#include "gpu/renderer/draws.h"
#include "gpu/renderer/passes.h"
#include "gpu/renderer/presenter.h"
#include "gpu/renderer/recording.h"
#include "gpu/renderer/scale.h"
#include "gpu/renderer/targets.h"
#include "gpu/renderer/textures.h"
#include "gpu/renderer/ui_pass.h"
#include "gpu/settings.h"
#include "host/thread.h"
#include "log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace gpu
{
    namespace
    {
        // The draws the owner receives together.
        constexpr size_t kDrawBatch = 32;

        // Once the open command list holds this many draws, they are submitted when the GPU has run dry
        // (after a batch), or when the owner runs out of work to record and the GPU is about to run dry
        // (at most one submission left): the GPU then draws a frame while the title is still making it,
        // instead of waiting for the title's next kick (most of a frame's draws came in one submission,
        // with the GPU idle until then). The same commands in the same order on the one queue.
        // ROAN_PERF_FLUSH=0: at the kicks only.
        constexpr uint64_t kIdleFlushDraws = 64;
        bool FlushWhenIdle()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_FLUSH");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        // The renderer starts in the stretch of the picture in the window (Settings::stretchX, stretchY),
        // so that the pipelines listed for the background threads are made for the slope of the depth
        // bias the draws use (Scale::Slope); it started at 16:9 and moved to the window's shape at the
        // first presents, which made the listed depth-bias pipelines again at their first draw in a
        // window of another shape. ROAN_PERF_SHAPE=0: from 16:9, as before.
        bool StartInWindowShape()
        {
            static const bool on = [] {
                const char* value = std::getenv("ROAN_PERF_SHAPE");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            return on;
        }

        // The adapters' names, for Renderer::AdapterNames.
        std::mutex g_adapterMutex;
        std::vector<std::string> g_adapterNames;

        // The constant ring of each stage. A frame of the heaviest scene seen (4,000 draws) hands out
        // about 2 MB of vertex constants and 0.6 MB of pixel constants, and the capture runs at most
        // about two frames ahead of the owner.
        constexpr uint64_t kConstantRingBytes = 8 << 20;

        // The surfaces' sample counts for Settings::msaa, logged with what the device lowered.
        SampleCounts ChooseSampleCounts(uint32_t msaa, plume::RenderDevice& device)
        {
            SampleCounts samples(msaa, SurfaceSampleCounts(device));
            if (msaa == 0)
                Log("gpu: multisampling as the title asks (2x as %ux, 4x as %ux)", samples.For(2), samples.For(4));
            else
                Log("gpu: multisampling %ux in place of the title's 2x and 4x (asked %ux)", samples.For(4), msaa);
            return samples;
        }

        // How long the mode the window and the settings ask for must stay the same before the targets
        // follow it: each change of scale or sample count makes the surfaces again.
        constexpr auto kShapeSettle = std::chrono::milliseconds(300);

        // The factor over the title's 1280x720 that gives a picture of that stretch (gpu::PictureStretch)
        // `height` lines: height over the title's 720 times the stretch. A factor within 1e-5 of a hundredth
        // is that hundredth, so that a height made from such a factor (the resolution_scale of earlier
        // builds, 1 to 4 to the hundredth) gives its scale back to the bit.
        float FactorForHeight(uint32_t height, Stretch stretch)
        {
            double factor = double(height) / (double(kVideoHeight) * double(stretch.y));
            double hundredths = std::round(factor * 100.0) / 100.0;
            return float(std::fabs(factor - hundredths) < 1e-5 ? hundredths : factor);
        }

        // The scale of the factor asked for in a picture stretched that much wider or taller than 16:9
        // (gpu::PictureStretch), each axis lowered so that the largest surface fits the device's textures.
        Scale ChooseScale(float resolutionScale, Stretch stretch, const plume::RenderDevice& device)
        {
            float largest = float(device.getCapabilities().maxTextureSize);
            float x = std::min(resolutionScale * stretch.x, largest / kVideoWidth);
            float y = std::min(resolutionScale * stretch.y, largest / kVideoHeight);
            if (x < resolutionScale * stretch.x || y < resolutionScale * stretch.y)
                Log("gpu: the resolution scale makes textures larger than the device's %.0f; lowered", double(largest));
            Scale scale(x, y);
            Log("gpu: internal resolution %ux%u (scale %g x %g)", scale.Width(kVideoWidth), scale.Height(kVideoHeight),
                double(x), double(y));
            return scale;
        }
    }

    class Renderer::Impl
    {
    public:
        ~Impl()
        {
            if (owner_.joinable())
            {
                {
                    std::lock_guard lock(mutex_);
                    CloseDraws();
                    stopping_ = true;
                }
                cv_.notify_all();
                roomCv_.notify_all();
                owner_.join();
            }
            if (context)
                context->WaitIdle();
        }

        void Start()
        {
            owner_ = std::thread([this] {
                host::SetCurrentThreadName("gpu owner");
                OwnerMain();
            });
        }

        // False when the owner is stopping: the task is dropped. A task queued before the stop runs,
        // after the draws posted before it.
        bool Post(std::function<void()> task)
        {
            beforePost();
            {
                std::lock_guard lock(mutex_);
                if (stopping_)
                    return false;
                CloseDraws();
                tasks_.push_back({ std::move(task), {} });
            }
            cv_.notify_one();
            return true;
        }

        std::unique_ptr<DrawOp> NewDraw()
        {
            {
                std::lock_guard lock(mutex_);
                if (!freeDraws_.empty())
                {
                    std::unique_ptr<DrawOp> op = std::move(freeDraws_.back());
                    freeDraws_.pop_back();
                    return op;
                }
            }
            return std::make_unique<DrawOp>();
        }

        // The draw joins the open batch, which is queued once it is full or before the next task. The
        // draw is dropped when the owner is stopping.
        void Draw(std::unique_ptr<DrawOp> op)
        {
            beforePost();
            {
                std::lock_guard lock(mutex_);
                if (stopping_)
                    return;
                if (openDraws_.empty())
                    openDraws_.reserve(kDrawBatch);
                openDraws_.push_back(std::move(op));
                if (openDraws_.size() < kDrawBatch)
                    return;
                CloseDraws();
            }
            cv_.notify_one();
        }

        // Hands an operation to the frame recorder, when there is one. beforePost runs first, as Post
        // and Draw would run it, so that a quad it posts is recorded before the operation, the order
        // the owner runs them in; the operation's own beforePost then has nothing left to post.
        template <typename RecordOp>
        void Record(RecordOp&& record)
        {
            if (!recorder)
                return;
            beforePost();
            record(*recorder);
        }

        std::optional<ConstantSpace> ReserveConstants(ShaderStage stage, uint32_t bytes)
        {
            ConstantRing& ring = Ring(stage);
            for (;;)
            {
                // Read before the attempt, so that a free after it ends the wait below.
                uint64_t freed = ring.Freed();
                if (std::optional<ConstantSpace> space = ring.TryReserve(bytes))
                    return space;
                LOG_ONCE("gpu: a constant ring is full; the capture waits for the owner");
                std::unique_lock lock(mutex_);
                if (stopping_)
                    return std::nullopt;
                // The open batch may hold the draws whose drawing frees the space.
                CloseDraws();
                cv_.notify_one();
                roomCv_.wait(lock, [&] { return stopping_ || ring.Freed() != freed; });
            }
        }

        // Destroyed in reverse order: the device outlives everything created on it, and the constant
        // rings outlive the draws that read them.
        ConstantRing vertexRing{ kConstantRingBytes };
        ConstantRing pixelRing{ kConstantRingBytes };
        std::unique_ptr<plume::RenderInterface> api;
        std::unique_ptr<Context> context;
        std::unique_ptr<Descriptors> descriptors;
        std::unique_ptr<Passes> passes;
        std::unique_ptr<Targets> targets;
        std::unique_ptr<Textures> textures;
        std::unique_ptr<Buffers> buffers;
        std::unique_ptr<Draws> draws;
        std::unique_ptr<UiPass> ui;
        std::unique_ptr<Presenter> presenter;
        std::unique_ptr<FrameRecorder> recorder; // Settings::recordFrames
        Renderer::BeforePost beforePost;

        // What the targets are made for (owner thread): the resolution scale and the stretch of the
        // picture (gpu::PictureStretch), each axis' scale being their product, and the sample count
        // asked for (Settings::msaa).
        struct TargetMode
        {
            float factor = 1.0f;
            Stretch stretch;
            uint32_t msaa = 0;
            bool operator==(const TargetMode&) const = default;
        };

        // The targets follow the window and the settings (owner thread): Settings::resolution and msaa
        // as last set, the mode the targets are made for, and a mode waiting to settle.
        uint32_t resolution = Settings::kAutoResolution;
        uint32_t msaa = 0;
        TargetMode mode;
        std::optional<TargetMode> pendingMode;
        std::chrono::steady_clock::time_point pendingSince;
        std::atomic<float> unstretchedScale{ 1.0f }; // the smaller of the targets' axes, for Renderer::UnstretchedScale

        // The mode the window and the settings ask for: the factor of the settings' height, or with auto
        // the height the picture of that stretch is shown at in the window (Presenter::Shown) over the
        // title's stretched by it, from 1 to 4. A window without an area keeps the current factor.
        TargetMode WantedMode(Stretch stretch) const
        {
            TargetMode wanted{ 1.0f, stretch, msaa };
            if (resolution != Settings::kAutoResolution)
            {
                wanted.factor = FactorForHeight(resolution, stretch);
                return wanted;
            }
            Presenter::Area shown = presenter->Shown(kVideoWidth, kVideoHeight, stretch);
            if (shown.height == 0)
            {
                wanted.factor = mode.factor;
                return wanted;
            }
            wanted.factor = std::clamp(float(shown.height) / (kVideoHeight * stretch.y), Settings::kMinAutoFactor,
                Settings::kMaxAutoFactor);
            return wanted;
        }

        // After a present: once another mode has been asked for for kShapeSettle (a resize drags the
        // window through many sizes, the settings page steps through the choices between), the
        // targets and the draws are made in it from the next frame on.
        void AfterPresent(Stretch stretch)
        {
            TargetMode wanted = WantedMode(stretch);
            if (wanted == mode)
            {
                pendingMode.reset();
                return;
            }
            auto now = std::chrono::steady_clock::now();
            if (pendingMode != wanted)
            {
                pendingMode = wanted;
                pendingSince = now;
                return;
            }
            if (now - pendingSince < kShapeSettle)
                return;
            if (wanted.msaa != mode.msaa)
                targets->SetSampleCounts(ChooseSampleCounts(wanted.msaa, context->Device()));
            if (wanted.factor != mode.factor || wanted.stretch != mode.stretch)
            {
                Scale scale = ChooseScale(wanted.factor, wanted.stretch, context->Device());
                targets->SetScale(scale);
                draws->SetScale(scale);
                unstretchedScale = std::min(scale.X(), scale.Y());
            }
            mode = wanted;
            pendingMode.reset();
        }

        // Presents: numbered as they are posted, and the last one the owner handed to the swap chain.
        std::atomic<uint64_t> presentsPosted{ 0 };
        std::mutex presentMutex;
        std::condition_variable presentDone;
        uint64_t presentsDone = 0; // presentMutex
        bool lastPaced = false;    // presentMutex
        std::atomic<bool> displayPaces{ false };

    private:
        using DrawBatch = std::vector<std::unique_ptr<DrawOp>>;

        // What the owner runs: an operation, or the draws of a batch in posting order.
        struct Task
        {
            std::function<void()> run;
            DrawBatch draws;
        };

        ConstantRing& Ring(ShaderStage stage)
        {
            return stage == ShaderStage::Vertex ? vertexRing : pixelRing;
        }

        // Queues the open batch of draws, if there is one. Under mutex_.
        void CloseDraws()
        {
            if (openDraws_.empty())
                return;
            tasks_.push_back({ {}, std::move(openDraws_) });
        }

        void OwnerMain()
        {
            DrawBatch drawn; // the draws of the last batch, on their way to the free ones
            // The ranges of the last draw drawn: the space before them is free once the batch is.
            std::optional<std::pair<uint64_t, uint64_t>> constantsFree;
            // The draws recorded into the open command list (openSubmission) since it began.
            uint64_t openSubmission = 0;
            uint64_t openDraws = 0;
            for (;;)
            {
                Task task;
                {
                    std::unique_lock lock(mutex_);
                    std::move(drawn.begin(), drawn.end(), std::back_inserter(freeDraws_));
                    drawn.clear();
                    // Under the lock, so that a capture waiting for room cannot miss it.
                    if (constantsFree)
                    {
                        vertexRing.Free(constantsFree->first);
                        pixelRing.Free(constantsFree->second);
                        constantsFree.reset();
                        roomCv_.notify_all();
                    }
                    if (tasks_.empty() && !stopping_ && FlushWhenIdle() && openDraws >= kIdleFlushDraws &&
                        context->OpenSubmission() == openSubmission && context->InFlight() <= 1)
                    {
                        lock.unlock();
                        context->Flush();
                        openDraws = 0;
                        continue;
                    }
                    cv_.wait(lock, [&] { return stopping_ || !tasks_.empty(); });
                    if (tasks_.empty())
                        return;
                    task = std::move(tasks_.front());
                    tasks_.pop_front();
                }
                if (task.run)
                {
                    task.run();
                    continue;
                }
                const DrawOp& last = *task.draws.back();
                constantsFree.emplace(last.vertexConstants.position, last.pixelConstants.position);
                for (std::unique_ptr<DrawOp>& op : task.draws)
                {
                    draws->Draw(*op);
                    // A new draw in the same memory, for NewDraw.
                    op->Reset();
                }
                if (context->OpenSubmission() != openSubmission)
                {
                    openSubmission = context->OpenSubmission();
                    openDraws = 0;
                }
                openDraws += task.draws.size();
                if (FlushWhenIdle() && openDraws >= kIdleFlushDraws && context->InFlight() == 0)
                {
                    context->Flush();
                    openDraws = 0;
                }
                drawn = std::move(task.draws);
            }
        }

        std::thread owner_;
        std::mutex mutex_; // the state below
        std::condition_variable cv_;
        std::condition_variable roomCv_; // a constant ring was freed
        std::deque<Task> tasks_;
        DrawBatch openDraws_; // posted since the last task
        // Drawn DrawOps for NewDraw: as many as were ever queued at once, about two frames of draws
        // (the title waits for the previous frame before it ends one).
        DrawBatch freeDraws_;
        bool stopping_ = false;
    };

    std::unique_ptr<Renderer> Renderer::Create(void* window, const Settings& settings, Completion completion,
        BeforePost beforePost)
    {
        auto impl = std::make_unique<Impl>();
        impl->beforePost = std::move(beforePost);
        if (settings.recordFrames)
            impl->recorder = std::make_unique<FrameRecorder>();
        impl->api = CreateInterface(settings);
        if (!impl->api)
            return nullptr;
        std::vector<std::string> adapters = impl->api->getDeviceNames();
        for (const std::string& name : adapters)
            Log("gpu: adapter \"%s\"", name.c_str());
        {
            std::lock_guard lock(g_adapterMutex);
            g_adapterNames = std::move(adapters);
        }

        std::unique_ptr<plume::RenderDevice> device = impl->api->createDevice(settings.adapter);
        if (!device)
        {
            Log("gpu: error: cannot create the %s device", ApiName(settings.api));
            return nullptr;
        }
        const auto& description = device->getDescription();
        Log("gpu: device \"%s\", %llu MB", description.name.c_str(),
            (unsigned long long)(description.dedicatedVideoMemory >> 20));
        if (!PrepareDevice(*device, settings))
            return nullptr;

        impl->context = std::make_unique<Context>(std::move(device), std::move(completion));
        impl->presenter = Presenter::Create(*impl->context, window, settings);
        if (!impl->presenter)
            return nullptr;
        impl->resolution = settings.resolution;
        impl->msaa = settings.msaa;
        impl->mode = impl->WantedMode(StartInWindowShape() ? Stretch{ settings.stretchX, settings.stretchY } : Stretch{});
        const Scale scale = ChooseScale(impl->mode.factor, impl->mode.stretch, impl->context->Device());
        impl->unstretchedScale = std::min(scale.X(), scale.Y());
        const SampleCounts samples = ChooseSampleCounts(impl->mode.msaa, impl->context->Device());
        impl->descriptors = std::make_unique<Descriptors>(*impl->context);
        impl->passes = std::make_unique<Passes>(*impl->context, Presenter::kFormat);
        impl->ui = std::make_unique<UiPass>(*impl->context, *impl->passes, Presenter::kFormat);
        impl->targets = std::make_unique<Targets>(*impl->context, *impl->passes, *impl->descriptors, scale, samples);
        if (settings.transparencyAa)
            Log("gpu: transparency anti-aliasing on the alpha-tested draws of multisampled targets");
        if (settings.anisotropy != 0)
            Log("gpu: anisotropic filtering %ux on the title's trilinear textures", settings.anisotropy);
        impl->textures =
            std::make_unique<Textures>(*impl->context, *impl->targets, *impl->descriptors, settings.anisotropy);
        impl->buffers = std::make_unique<Buffers>(*impl->context);
        impl->draws = std::make_unique<Draws>(*impl->context, *impl->targets, *impl->descriptors, *impl->textures,
            *impl->buffers, impl->vertexRing, impl->pixelRing, scale, settings.transparencyAa, settings.pipelineList,
            settings.pipelineCache);
        impl->Start();
        return std::unique_ptr<Renderer>(new Renderer(std::move(impl)));
    }

    Renderer::Renderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

    Renderer::~Renderer() = default;

    void Renderer::Kick(uint32_t token)
    {
        impl_->Post([impl = impl_.get(), token] { impl->context->Report(token); });
    }

    void Renderer::Clear(const ClearOp& op)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.Clear(op); });
        impl_->Post([impl = impl_.get(), op] { impl->targets->Clear(op); });
    }

    void Renderer::Resolve(const ResolveOp& op)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.Resolve(op); });
        impl_->Post([impl = impl_.get(), op] { impl->targets->Resolve(op); });
    }

    std::unique_ptr<DrawOp> Renderer::NewDraw()
    {
        return impl_->NewDraw();
    }

    void Renderer::Draw(std::unique_ptr<DrawOp> op)
    {
        // The ranges are the poster's until the owner draws the draw, so reading them here is safe.
        impl_->Record([&](FrameRecorder& recorder) {
            recorder.Draw(*op, impl_->vertexRing.Data(op->vertexConstants), impl_->pixelRing.Data(op->pixelConstants));
        });
        impl_->Draw(std::move(op));
    }

    std::optional<ConstantSpace> Renderer::ReserveConstants(ShaderStage stage, uint32_t bytes)
    {
        return impl_->ReserveConstants(stage, bytes);
    }

    void Renderer::UploadTexture(std::unique_ptr<TextureUpload> upload)
    {
        std::shared_ptr<const TextureUpload> shared = std::move(upload);
        impl_->Record([&](FrameRecorder& recorder) { recorder.UploadTexture(shared); });
        impl_->Post([impl = impl_.get(), upload = std::move(shared)] {
            impl->textures->Upload(*upload);
        });
    }

    void Renderer::UploadBuffer(std::unique_ptr<BufferUpload> upload)
    {
        std::shared_ptr<const BufferUpload> shared = std::move(upload);
        impl_->Record([&](FrameRecorder& recorder) { recorder.UploadBuffer(shared); });
        impl_->Post([impl = impl_.get(), upload = std::move(shared)] {
            impl->buffers->Upload(*upload);
        });
    }

    void Renderer::ReleaseBuffers(uint32_t begin, uint32_t end)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.ReleaseBuffers(begin, end); });
        impl_->Post([impl = impl_.get(), begin, end] { impl->buffers->Release(begin, end); });
    }

    void Renderer::ReleaseBuffer(const BufferKey& key)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.ReleaseBuffer(key); });
        impl_->Post([impl = impl_.get(), key] { impl->buffers->Forget(key); });
    }

    void Renderer::ReleaseSurface(uint32_t key)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.ReleaseSurface(key); });
        impl_->Post([impl = impl_.get(), key] { impl->targets->ReleaseSurface(key); });
    }

    void Renderer::ReleaseTexture(uint32_t address, uint32_t header)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.ReleaseTexture(address, header); });
        impl_->Post([impl = impl_.get(), address, header] {
            impl->targets->ReleaseTexture(address, header);
            impl->textures->Release(address, address + 1);
        });
    }

    void Renderer::ReleaseMemory(uint32_t begin, uint32_t end)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.ReleaseMemory(begin, end); });
        impl_->Post([impl = impl_.get(), begin, end] {
            impl->targets->ReleaseResolved(begin, end);
            impl->textures->Release(begin, end);
        });
    }

    bool Renderer::ReadResolved(uint32_t address, ResolvedImage& image)
    {
        // The task runs once queued (the owner drains its queue before stopping), so the promise is
        // always set and get() cannot throw.
        std::promise<bool> done;
        std::future<bool> result = done.get_future();
        if (!impl_->Post([impl = impl_.get(), address, &image, &done] {
                done.set_value(impl->targets->ReadResolved(address, image));
            }))
            return false;
        return result.get();
    }

    uint64_t Renderer::Present(uint32_t frontAddress, Stretch stretch, uint32_t vblanks, uint32_t refreshMillihertz)
    {
        impl_->Record([&](FrameRecorder& recorder) { recorder.Present(frontAddress); });
        uint64_t present = impl_->presentsPosted.fetch_add(1) + 1;
        if (!impl_->Post([impl = impl_.get(), frontAddress, stretch, vblanks, refreshMillihertz, present] {
                impl->ui->BeginPresent();
                impl->presenter->Present(*impl->passes, *impl->ui, impl->targets->Resolved(frontAddress), stretch,
                    vblanks, refreshMillihertz,
                    [&](bool paced) {
                        impl->displayPaces = paced;
                        {
                            std::lock_guard lock(impl->presentMutex);
                            if (present > impl->presentsDone)
                            {
                                impl->presentsDone = present;
                                impl->lastPaced = paced;
                            }
                        }
                        impl->presentDone.notify_all();
                    });
                impl->ui->EndPresent();
                impl->AfterPresent(stretch);
            }))
            return 0;
        return present;
    }

    bool Renderer::WaitPresented(uint64_t present)
    {
        // A posted task always runs (the owner drains its queue before stopping).
        std::unique_lock lock(impl_->presentMutex);
        impl_->presentDone.wait(lock, [&] { return impl_->presentsDone >= present; });
        return impl_->presentsDone == present && impl_->lastPaced;
    }

    bool Renderer::DisplayPaces() const
    {
        return impl_->displayPaces;
    }

    float Renderer::UnstretchedScale() const
    {
        return impl_->unstretchedScale.load(std::memory_order_relaxed);
    }

    void Renderer::SetVSync(bool vsync)
    {
        impl_->Post([impl = impl_.get(), vsync] { impl->presenter->SetVSync(vsync); });
    }

    void Renderer::SetResolution(uint32_t height)
    {
        impl_->Post([impl = impl_.get(), height] { impl->resolution = height; });
    }

    void Renderer::SetMultisampling(uint32_t msaa)
    {
        impl_->Post([impl = impl_.get(), msaa] { impl->msaa = msaa; });
    }

    void Renderer::SetAnisotropy(uint32_t anisotropy)
    {
        impl_->Post([impl = impl_.get(), anisotropy] {
            if (anisotropy != 0)
                Log("gpu: anisotropic filtering %ux on the title's trilinear textures", anisotropy);
            else
                Log("gpu: texture filters as the title asks");
            impl->textures->SetAnisotropy(anisotropy);
        });
    }

    void Renderer::SetTransparencyAa(bool on)
    {
        impl_->Post([impl = impl_.get(), on] {
            Log("gpu: transparency anti-aliasing %s", on ? "on" : "off");
            impl->draws->SetTransparencyAa(on);
        });
    }

    void Renderer::SetImageFit(ImageFit fit)
    {
        impl_->Post([impl = impl_.get(), fit] { impl->presenter->SetImageFit(fit); });
    }

    std::vector<std::string> Renderer::AdapterNames()
    {
        std::lock_guard lock(g_adapterMutex);
        return g_adapterNames;
    }

    void Renderer::SetGammaRamp(const GammaRamp& ramp)
    {
        impl_->Post([impl = impl_.get(), ramp] { impl->presenter->SetGammaRamp(ramp); });
    }

    void Renderer::RecordNextFrame(const std::filesystem::path& file)
    {
        if (impl_->recorder)
            impl_->recorder->RecordNextFrame(file);
        else
            LOG_ONCE("gpu: a frame recording was asked of a renderer that does not keep its uploads");
    }
}
