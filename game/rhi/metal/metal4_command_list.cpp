//
// Metal backend — Metal 4 CommandList. See METAL_PORT.md K for the step order.
//
#include "metal4_command_list.hpp"
#include "metal_translate.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <Metal/MTL4AccelerationStructure.hpp>   // missing from Metal.hpp
#include <QuartzCore/QuartzCore.hpp>

namespace val_cg::rhi::metal {

    namespace {
        constexpr MTL::Stages COMPUTE_STAGES = MTL::StageDispatch | MTL::StageBlit | MTL::StageAccelerationStructure;
        constexpr MTL::Stages RENDER_STAGES  = MTL::StageVertex | MTL::StageFragment;
        constexpr MTL::Stages ALL_STAGES     = COMPUTE_STAGES | RENDER_STAGES;
    }

    Metal4CommandList::Metal4CommandList(MTL::Device* device, MTL4::CommandQueue* queue,
                                         MTL::ResidencySet* residency, CA::MetalLayer* layer,
                                         MetalRenderTarget* backbuffer)
        : device(device), queue(queue), residency(residency), layer(layer), backbuffer(backbuffer) {
        if (const char* f = std::getenv("VAL_CAPTURE_FRAME")) captureFrame = std::atoi(f);
        screenshotPath = std::getenv("VAL_SCREENSHOT");
        if (const char* f = std::getenv("VAL_SCREENSHOT_FRAME")) screenshotFrame = std::atoi(f);
        if (screenshotPath) layer->setFramebufferOnly(false);   // the drawable must be copyable

        for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            allocators[i] = device->newCommandAllocator();
            ring[i] = device->newBuffer(RING_SIZE, MTL::ResourceStorageModeShared);
            residency->addAllocation(ring[i]);

            auto* chd = MTL4::CounterHeapDescriptor::alloc()->init();
            chd->setType(MTL4::CounterHeapTypeTimestamp);
            chd->setCount(MAX_TIME_MARKS);
            timeHeaps[i] = device->newCounterHeap(chd, nullptr);
            chd->release();
            if (!timeHeaps[i]) throw std::runtime_error("failed to create a counter heap");
        }
        if (const char* t = std::getenv("VAL_TIMERS"))
        {
            printTimes = true;
            timePasses = std::atoi(t) != 0;
        }
        if (residency) residency->commit();   // the rings were just added

        cmdBuf = device->newCommandBuffer();
        frameEvent = device->newSharedEvent();

        vertexTable   = NewArgumentTable(VERTEX_BUFFER_INDEX + 1, true);   // + per-bind vertex stride
        fragmentTable = NewArgumentTable(31, false);   // Metal caps buffer indices at 0..30
        computeTable  = NewArgumentTable(31, false);   // Metal caps buffer indices at 0..30
    }

    Metal4CommandList::~Metal4CommandList() {
        frameEvent->waitUntilSignaledValue(eventValue, DISPATCH_TIME_FOREVER);
        for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            if (allocators[i]) allocators[i]->release();
            if (ring[i]) ring[i]->release();
            if (timeHeaps[i]) timeHeaps[i]->release();
        }
        if (cmdBuf) cmdBuf->release();
        if (frameEvent) frameEvent->release();
        if (vertexTable) vertexTable->release();
        if (fragmentTable) fragmentTable->release();
        if (computeTable) computeTable->release();
    }

    MTL4::ArgumentTable* Metal4CommandList::NewArgumentTable(unsigned maxBuffers, bool attributeStrides) {
        auto* atd = MTL4::ArgumentTableDescriptor::alloc()->init();
        atd->setMaxBufferBindCount(maxBuffers);
        atd->setMaxTextureBindCount(MAX_TEXTURE_SLOTS);
        atd->setMaxSamplerStateBindCount(MAX_SAMPLER_SLOTS);
        atd->setSupportAttributeStrides(attributeStrides);

        NS::Error* err = nullptr;
        auto* table = device->newArgumentTable(atd, &err);
        if (!table)
        {
            std::string error = err->localizedDescription()->utf8String();
            atd->release();
            throw std::runtime_error("Failed to create argument table, err: " + error);
        }
        atd->release();
        return table;
    }

    // ---------------------------------------------------------------- GPU capture

    void Metal4CommandList::BeginCaptureIfRequested() {
        if (frameIndex != captureFrame) return;
        auto* mgr = MTL::CaptureManager::sharedCaptureManager();
        if (!mgr->supportsDestination(MTL::CaptureDestinationGPUTraceDocument)) {
            std::cerr << "[capture] unavailable: run with MTL_CAPTURE_ENABLED=1\n";
            return;
        }
        const std::string out = "./capture_frame" + std::to_string(frameIndex) + ".gputrace";
        std::error_code ec;
        std::filesystem::remove_all(out, ec);

        auto* desc = MTL::CaptureDescriptor::alloc()->init();
        desc->setCaptureObject(device);   // device scope: covers the MTL4 queue
        desc->setDestination(MTL::CaptureDestinationGPUTraceDocument);
        desc->setOutputURL(NS::URL::fileURLWithPath(NS::String::string(out.c_str(), NS::UTF8StringEncoding)));
        NS::Error* err = nullptr;
        capturing = mgr->startCapture(desc, &err);
        desc->release();
        if (capturing) std::cout << "[capture] frame " << frameIndex << " -> " << out << "\n";
        else std::cerr << "[capture] failed: " << (err ? err->localizedDescription()->utf8String() : "?") << "\n";
    }

    void Metal4CommandList::EndCaptureIfActive() {
        if (!capturing) return;
        MTL::CaptureManager::sharedCaptureManager()->stopCapture();
        capturing = false;
    }

    void Metal4CommandList::SaveScreenshotIfRequested() {
        if (!screenshotPath || frameIndex != screenshotFrame || !drawable) return;
        auto* tex = drawable->texture();
        const NS::UInteger w = tex->width(), h = tex->height();
        auto* pixels = device->newBuffer(w * h * 4, MTL::ResourceStorageModeShared);
        residency->addAllocation(pixels);
        residency->commit();
        EnsureComputeEncoder();
        computeEncoder->copyFromTexture(tex, 0, 0, MTL::Origin::Make(0, 0, 0), MTL::Size::Make(w, h, 1),
                                        pixels, 0, w * 4, w * h * 4);
        SubmitAndWait();
        BeginFrameIfNeeded();

        auto* bytes = static_cast<unsigned char*>(pixels->contents());
        for (NS::UInteger i = 3; i < w * h * 4; i += 4) bytes[i] = 255;   // the labs write alpha 0

        // Uncompressed 32-bit TGA stores BGRA, same as the drawable.
        unsigned char header[18] = {};
        header[2]  = 2;
        header[12] = w & 0xff; header[13] = (w >> 8) & 0xff;
        header[14] = h & 0xff; header[15] = (h >> 8) & 0xff;
        header[16] = 32;
        header[17] = 0x28;   // 8 alpha bits, rows from the top
        std::ofstream file(screenshotPath, std::ios::binary);
        file.write(reinterpret_cast<const char*>(header), sizeof(header));
        file.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(w * h * 4));
        std::cout << "[screenshot] frame " << frameIndex << " -> " << screenshotPath << (file ? "\n" : " FAILED\n");
        residency->removeAllocation(pixels);
        residency->commit();
        pixels->release();
    }

    // ---------------------------------------------------------------- GPU timers

    void Metal4CommandList::WriteTimestamp(const char* name) {
        if (timeNames[slot].size() >= MAX_TIME_MARKS) throw std::runtime_error("too many time marks");
        cmdBuf->writeTimestampIntoHeap(timeHeaps[slot], timeNames[slot].size());
        timeNames[slot].push_back(name);
    }

    void Metal4CommandList::TimeMark(const char* name) {
        if (!timePasses) return;
        BeginFrameIfNeeded();
        EndEncoder();   // the command buffer writes timestamps only between encoders
        WriteTimestamp(name);
    }

    void Metal4CommandList::ReadTimestamps() {
        auto& names = timeNames[slot];
        if (names.empty()) return;
        auto* data = timeHeaps[slot]->resolveCounterRange(NS::Range(0, names.size()));
        const auto* ticks = static_cast<const uint64_t*>(data->bytes());
        const double msPerTick = 1000.0 / static_cast<double>(device->queryTimestampFrequency());

        auto add = [](std::vector<PassTime>& list, const char* name, double ms) {
            for (PassTime& t : list)
                if (std::string_view(t.name) == name) { t.ms += ms; return; }
            list.push_back({name, ms});
        };
        passTimes.clear();
        for (size_t i = 1; i + 1 < names.size(); i++)
            add(passTimes, names[i], static_cast<double>(ticks[i] - ticks[i - 1]) * msPerTick);
        add(passTimes, "frame", static_cast<double>(ticks[names.size() - 1] - ticks[0]) * msPerTick);
        names.clear();

        if (!printTimes) return;
        auto print = [](const char* title, const std::vector<PassTime>& list, int frames) {
            std::cout << title << std::fixed << std::setprecision(3);
            for (const PassTime& t : list) std::cout << "  " << t.name << " " << t.ms / frames;
            std::cout << std::defaultfloat << std::endl;
        };
        if (frameIndex == MAX_FRAMES_IN_FLIGHT) return print("[gpu ms, first frame with loading]", passTimes, 1);
        for (const PassTime& t : passTimes) add(timeSums, t.name, t.ms);
        if (++summedFrames < 60) return;
        print("[gpu ms]", timeSums, summedFrames);
        timeSums.clear();
        summedFrames = 0;
    }

    // ---------------------------------------------------------------- lifecycle

    void Metal4CommandList::BeginFrameIfNeeded() {
        if (cmdBufOpen) return;
        const bool newFrame = !framePool;
        if (newFrame)
        {
            slot = frameIndex % MAX_FRAMES_IN_FLIGHT;
            frameEvent->waitUntilSignaledValue(slotDoneValue[slot], DISPATCH_TIME_FOREVER);
            allocators[slot]->reset();
            ringOffset = 0;
            framePool = NS::AutoreleasePool::alloc()->init();
            ReadTimestamps();
            BeginCaptureIfRequested();
        }
        cmdBuf->beginCommandBuffer(allocators[slot]);
        cmdBufOpen = true;
        if (newFrame) WriteTimestamp("");

        if (!drawable)
        {
            drawable = layer->nextDrawable(); //can return null...
            if (drawable) queue->wait(drawable);
        }
        if (drawable && !backbuffer->texture) backbuffer->texture = drawable->texture();
    }

    void Metal4CommandList::Commit() {
        if (!cmdBufOpen) return;
        EndEncoder();
        cmdBuf->endCommandBuffer();
        auto* options = MTL4::CommitOptions::alloc()->init();
        const MTL4::CommitFeedbackHandlerFunction onFeedback = [](MTL4::CommitFeedback* feedback) {
            if (auto* err = feedback->error())
                std::cerr << "[Metal4] GPU error: " << err->localizedDescription()->utf8String() << std::endl;
        };
        options->addFeedbackHandler(onFeedback);
        queue->commit(&cmdBuf, 1, options);
        options->release();
        queue->signalEvent(frameEvent, ++eventValue);
        cmdBufOpen = false;
    }

    void Metal4CommandList::EndFrame() {
        FlushPendingClears();
        BeginFrameIfNeeded();   // a frame with no draws still presents
        EndEncoder();
        WriteTimestamp("");
        SaveScreenshotIfRequested();
        Commit();
        slotDoneValue[slot] = eventValue;
        if (drawable)
        {
            queue->signalDrawable(drawable);
            drawable->present();
        }

        EndCaptureIfActive();
        ++frameIndex;

        if (framePool) framePool->release();
        framePool = nullptr;
        drawable = nullptr;
        backbuffer->texture = nullptr;
    }

    void Metal4CommandList::SubmitAndWait() {
        if (!cmdBufOpen) return;

        Commit();
        frameEvent->waitUntilSignaledValue(eventValue, DISPATCH_TIME_FOREVER);
    }

    uint64_t Metal4CommandList::PushConstants(const void* data, size_t size) {
        const size_t offset = (ringOffset + RING_ALIGNMENT - 1) & ~(RING_ALIGNMENT - 1);
        if (offset + size > RING_SIZE) throw std::runtime_error("constant ring overflow");
        ringOffset = offset + size;
        memcpy(static_cast<char*>(ring[slot]->contents())+offset, data, size);
        return ring[slot]->gpuAddress()+offset;
    }

    void Metal4CommandList::EnsureRenderEncoder() {
        if (renderEncoder) return;
        BeginFrameIfNeeded();
        EndEncoder();

        auto* rpd = MTL4::RenderPassDescriptor::alloc()->init();   // no autoreleased convenience ctor
        bool needsEncoder = false;
        for (int i = 0; i < numColorTargets; i++)
        {
            auto* rt = colorTargets[i];
            if (!rt->texture) continue;
            needsEncoder = true;
            auto* att = rpd->colorAttachments()->object(i);
            att->setTexture(rt->texture);
            att->setLoadAction(rt->hasPendingClear ? MTL::LoadActionClear : MTL::LoadActionLoad);
            att->setStoreAction(MTL::StoreActionStore);
            att->setClearColor(MTL::ClearColor::Make(rt->clearColor[0], rt->clearColor[1],
                                                     rt->clearColor[2], rt->clearColor[3]));
            rt->hasPendingClear = false;
        }
        if (depthTarget && depthTarget->texture)
        {
            needsEncoder = true;
            auto* att = rpd->depthAttachment();
            att->setTexture(depthTarget->texture);
            att->setLoadAction(depthTarget->hasPendingClear ? MTL::LoadActionClear : MTL::LoadActionLoad);
            att->setStoreAction(MTL::StoreActionStore);
            att->setClearDepth(depthTarget->clearDepth);
            depthTarget->hasPendingClear = false;
        }
        if (needsEncoder)
        {
            renderEncoder = cmdBuf->renderCommandEncoder(rpd);
            renderEncoder->barrierAfterQueueStages(ALL_STAGES, RENDER_STAGES, MTL4::VisibilityOptionDevice);
            renderEncoder->setArgumentTable(vertexTable, MTL::RenderStageVertex);
            renderEncoder->setArgumentTable(fragmentTable, MTL::RenderStageFragment);
            renderEncoder->setViewport(MTL::Viewport(viewport[0], viewport[1], viewport[2], viewport[3], 0.0, 1.0));
            ApplyPipeline();


        }
        rpd->release();
    }

    void Metal4CommandList::EnsureComputeEncoder() {
        if (computeEncoder) return;
        BeginFrameIfNeeded();
        EndEncoder();
        computeEncoder = cmdBuf->computeCommandEncoder();
        computeEncoder->barrierAfterQueueStages(ALL_STAGES, COMPUTE_STAGES, MTL4::VisibilityOptionDevice);
        computeEncoder->setArgumentTable(computeTable);
        computeHasWork = false;
    }

    void Metal4CommandList::ComputeBarrierIfNeeded() {
        if (computeHasWork)
            computeEncoder->barrierAfterEncoderStages(COMPUTE_STAGES, COMPUTE_STAGES, MTL4::VisibilityOptionDevice);
        computeHasWork = true;
    }

    void Metal4CommandList::EndEncoder() {
        if (renderEncoder)  { renderEncoder->endEncoding();  renderEncoder  = nullptr; }
        if (computeEncoder) { computeEncoder->endEncoding(); computeEncoder = nullptr; }
    }

    void Metal4CommandList::FlushPendingClears() {
        for (int i = 0; i < numColorTargets; i++)
        {
            if (colorTargets[i]->hasPendingClear && colorTargets[i]->texture)
            {
                EnsureRenderEncoder();
                EndEncoder();
                return;
            }
        }
        if (depthTarget && depthTarget->texture && depthTarget->hasPendingClear)
        {
            EnsureRenderEncoder();
            EndEncoder();
        }
    }

    // ---------------------------------------------------------------- targets

    void Metal4CommandList::SetRenderTargets(GpuRenderTarget* const* targets, int count, GpuDepthTarget* depth) {
        auto found = [&](MetalRenderTarget* tgt) {
            for (int i = 0; i < count; i++)
                if (targets[i] == tgt) return true;
            return false;
        };

        bool needsFlush = false;
        for (int i = 0; i < numColorTargets; i++)
            if (colorTargets[i]->hasPendingClear && !found(colorTargets[i])) needsFlush = true;
        if (depthTarget && depthTarget->hasPendingClear && depthTarget != depth) needsFlush = true;
        if (needsFlush) FlushPendingClears();
        EndEncoder();

        if (count > MAX_COLOR_TARGETS) throw std::runtime_error("Too many color targets");
        for (int i = 0; i < count; i++) colorTargets[i] = static_cast<MetalRenderTarget*>(targets[i]);
        numColorTargets = count;
        depthTarget = static_cast<MetalDepthTarget*>(depth);
    }

    void Metal4CommandList::ClearRenderTarget(GpuRenderTarget* target, const float rgba[4]) {
        auto* rt = static_cast<MetalRenderTarget*>(target);
        for (int i = 0; i < 4; i++) rt->clearColor[i] = rgba[i];
        rt->hasPendingClear = true;
        if (renderEncoder) EndEncoder();
    }

    void Metal4CommandList::ClearDepth(GpuDepthTarget* depth, float value) {
        auto* dt = static_cast<MetalDepthTarget*>(depth);
        dt->clearDepth = value;
        dt->hasPendingClear = true;
        if (renderEncoder) EndEncoder();
    }

    void Metal4CommandList::SetViewport(float x, float y, float width, float height) {
        viewport[0] = x; viewport[1] = y; viewport[2] = width; viewport[3] = height;
        if (renderEncoder)
            renderEncoder->setViewport(MTL::Viewport(x, y, width, height, 0.0, 1.0));
    }

    // ---------------------------------------------------------------- pipeline + bindings

    void Metal4CommandList::SetPipeline(GpuPipeline* p) {
        pipeline = static_cast<MetalPipeline*>(p);
        if (renderEncoder) ApplyPipeline();
    }

    void Metal4CommandList::ApplyPipeline() {
        if (!renderEncoder || !pipeline || !pipeline->pso) return;

        renderEncoder->setRenderPipelineState(pipeline->pso);
        renderEncoder->setDepthStencilState(pipeline->dss);
        renderEncoder->setCullMode(ToMTL(pipeline->cull));
        renderEncoder->setTriangleFillMode(ToMTL(pipeline->fill));
        renderEncoder->setDepthBias(float(pipeline->depthBias), pipeline->slopeScaledDepthBias, 0.f);
        renderEncoder->setDepthClipMode(pipeline->depthClip ? MTL::DepthClipModeClip : MTL::DepthClipModeClamp);
    }

    void Metal4CommandList::SetVertexBuffer(GpuBuffer* vb, unsigned stride) {
        vertexBuffer = static_cast<MetalBuffer*>(vb);
        vertexStride = stride;
        if (!vertexBuffer) return;
        vertexTable->setAddress(vertexBuffer->buffer->gpuAddress(), stride, VERTEX_BUFFER_INDEX);
    }

    void Metal4CommandList::SetIndexBuffer(GpuBuffer* ib, IndexFormat format) {
        indexBuffer = static_cast<MetalBuffer*>(ib);
        indexFormat = format;
    }

    void Metal4CommandList::SetConstantBuffer(ShaderStage stage, unsigned slot, GpuBuffer* cb) {
        if (slot >= MAX_CB_SLOTS) throw std::runtime_error("CB slot out of range: " + std::to_string(slot));
        auto* buf = static_cast<MetalBuffer*>(cb);
        switch (stage)
        {
        case ShaderStage::Vertex:  vertexCBs[slot]   = buf; break;
        case ShaderStage::Pixel:   fragmentCBs[slot] = buf; break;
        case ShaderStage::Compute: computeCBs[slot]  = buf; break;
        }
    }

    uint64_t Metal4CommandList::CBAddress(MetalBuffer* cb) {
        if (cb->dynamic)
        {
            return PushConstants(cb->cpuCopy.data(), cb->cpuCopy.size());
        }
        else
        {
            return cb->buffer->gpuAddress();
        }
    }

    void Metal4CommandList::FlushConstantBuffers() {
        for (int i = 0; i < MAX_CB_SLOTS; i++)
        {
            if (vertexCBs[i]) vertexTable-> setAddress(CBAddress(vertexCBs[i]), i);
            if (fragmentCBs[i]) fragmentTable-> setAddress(CBAddress(fragmentCBs[i]), i);
        }
    }

    MTL4::ArgumentTable* Metal4CommandList::TableFor(ShaderStage stage) const {
        switch (stage)
        {
        case ShaderStage::Vertex: return vertexTable;
        case ShaderStage::Pixel:  return fragmentTable;
        default:                  return computeTable;
        }
    }

    void Metal4CommandList::SetTexture(ShaderStage stage, unsigned slot, GpuTexture* tex) {
        if (slot >= MAX_TEXTURE_SLOTS) throw std::runtime_error("Texture slot out of range: " + std::to_string(slot));
        auto* t = static_cast<MetalTexture*>(tex);
        TableFor(stage)->setTexture((t && t->texture) ? t->texture->gpuResourceID() : MTL::ResourceID{}, slot);
    }

    void Metal4CommandList::SetSampler(ShaderStage stage, unsigned slot, GpuSampler* samp) {
        if (slot >= MAX_SAMPLER_SLOTS) throw std::runtime_error("Sampler slot out of range: " + std::to_string(slot));
        auto* s = static_cast<MetalSampler*>(samp);
        TableFor(stage)->setSamplerState((s && s->sampler) ? s->sampler->gpuResourceID() : MTL::ResourceID{}, slot);
    }

    void Metal4CommandList::SetBufferSRV(ShaderStage stage, unsigned slot, GpuBuffer* buf) {
        if (slot >= MAX_BUFFER_RANGE) throw std::runtime_error("Buffer SRV slot out of range: " + std::to_string(slot));
        auto* b = static_cast<MetalBuffer*>(buf);
        TableFor(stage)->setAddress((b && b->buffer) ? b->buffer->gpuAddress() : MTL::GPUAddress{}, SRV_BUFFER_BASE + slot);
    }

    void Metal4CommandList::UnbindTextures(ShaderStage stage, unsigned start, int count) {
        if (start + count > MAX_TEXTURE_SLOTS) count = MAX_TEXTURE_SLOTS - start;
        auto* table = TableFor(stage);
        for (unsigned i = start; i < start + count; i++)
        {
            table->setTexture(MTL::ResourceID{}, i);
            if (i < MAX_BUFFER_RANGE) table->setAddress(MTL::GPUAddress{}, SRV_BUFFER_BASE + i);
        }
    }

    // ---------------------------------------------------------------- draws

    void Metal4CommandList::Draw(unsigned vertexCount, unsigned startVertex) {
        EnsureRenderEncoder();
        if (!renderEncoder || !pipeline || !pipeline->pso) return;
        FlushConstantBuffers();
        renderEncoder->drawPrimitives(ToMTL(pipeline->topology), startVertex, vertexCount);
    }

    void Metal4CommandList::DrawIndexed(unsigned indexCount, unsigned startIndex, int baseVertex) {
        EnsureRenderEncoder();
        if (!renderEncoder || !pipeline || !pipeline->pso) return;
        if (!indexBuffer || !indexBuffer->buffer) return;
        FlushConstantBuffers();

        renderEncoder->drawIndexedPrimitives(ToMTL(pipeline->topology), indexCount, ToMTL(indexFormat),
            indexBuffer->buffer->gpuAddress() + startIndex*ByteSize(indexFormat),
            indexBuffer->buffer->length() - startIndex*ByteSize(indexFormat),
            1, baseVertex, 0);
    }

    void Metal4CommandList::DrawIndexedInstancedIndirect(GpuBuffer* args, unsigned argsOffset) {
        EnsureRenderEncoder();
        if (!renderEncoder || !pipeline || !pipeline->pso || !args || !indexBuffer || !indexBuffer->buffer) return;
        auto* mtlBufArgs = static_cast<MetalBuffer*>(args);
        FlushConstantBuffers();

        renderEncoder->drawIndexedPrimitives(ToMTL(pipeline->topology),ToMTL(indexFormat),
            indexBuffer->buffer->gpuAddress(), indexBuffer->buffer->length(),
            mtlBufArgs->buffer->gpuAddress() + argsOffset);
    }

    // ---------------------------------------------------------------- compute

    void Metal4CommandList::SetComputeShader(GpuShader* cs) {
        computeShader = static_cast<MetalShader*>(cs);
    }

    void Metal4CommandList::SetComputeUAV(unsigned slot, GpuBuffer* buf, unsigned initialCount) {
        if (slot >= MAX_UAV_SLOTS) throw std::runtime_error("Compute UAV slot out of range: " + std::to_string(slot));
        computeUAVs[slot] = static_cast<MetalBuffer*>(buf);
        if (initialCount != NO_RESET) pendingCounterReset[slot] = initialCount;
    }

    void Metal4CommandList::UnbindComputeUAVs(unsigned slot, int count) {
        if (slot >= MAX_UAV_SLOTS) throw std::runtime_error("Compute UAV slot out of range: " + std::to_string(slot));
        if (slot + count > MAX_UAV_SLOTS) count = MAX_UAV_SLOTS - slot;
        for (int i = 0; i < count; i++)
        {
            computeUAVs[slot + i] = nullptr;
            pendingCounterReset[slot + i] = NO_RESET;
        }
    }

    bool Metal4CommandList::PrepareDispatch() {
        if (!computeShader) return false;

        EnsureComputeEncoder();
        for (int i = 0; i < MAX_BUFFER_RANGE; i++)
        {
            if (computeUAVs[i] && computeUAVs[i]->counter && pendingCounterReset[i] != NO_RESET)
            {
                ComputeBarrierIfNeeded();
                computeEncoder->fillBuffer(computeUAVs[i]->counter, NS::Range(0,4), pendingCounterReset[i]);
                pendingCounterReset[i] = NO_RESET;
            }
        }
        computeEncoder->setComputePipelineState(computeShader->computePso);
        static_assert(MAX_CB_SLOTS==MAX_BUFFER_RANGE);
        for (int i = 0; i < MAX_CB_SLOTS; i++)
        {
            auto ccb = computeCBs[i];
            if (ccb)
            {
                computeTable->setAddress(CBAddress(ccb), i);
            }

            auto uav = computeUAVs[i];
            if (uav)
            {
                if (uav->buffer) computeTable->setAddress(uav->buffer->gpuAddress(), UAV_BUFFER_BASE + i);
                if (uav->counter) computeTable->setAddress(uav->counter->gpuAddress(), COUNTER_BUFFER_BASE + i);
            }
        }

        ComputeBarrierIfNeeded();
        return true;
    }

    void Metal4CommandList::Dispatch(unsigned groupsX, unsigned groupsY, unsigned groupsZ) {
        if (!PrepareDispatch()) return;
        computeEncoder->dispatchThreadgroups(MTL::Size(groupsX, groupsY, groupsZ),
            MTL::Size(computeShader->threadsPerGroup, 1, 1));
    }

    void Metal4CommandList::DispatchThreads(unsigned x, unsigned y, unsigned z,
                                            unsigned groupX, unsigned groupY, unsigned groupZ) {
        if (!PrepareDispatch()) return;
        computeEncoder->dispatchThreads(MTL::Size(x, y, z), MTL::Size(groupX, groupY, groupZ));
    }

    void Metal4CommandList::DispatchThreadsIndirect(GpuBuffer* args, unsigned argsOffset) {
        if (!PrepareDispatch()) return;
        computeEncoder->dispatchThreads(static_cast<MetalBuffer*>(args)->buffer->gpuAddress() + argsOffset);
    }

    // ---------------------------------------------------------------- ray tracing

    void Metal4CommandList::SetAccelerationStructure(ShaderStage stage, unsigned slot, GpuAccelerationStructure* as) {
        if (slot >= MAX_BUFFER_RANGE) throw std::runtime_error("Buffer SRV slot out of range: " + std::to_string(slot));
        TableFor(stage)->setResource(static_cast<MetalAccelerationStructure*>(as)->handle->gpuResourceID(),
                                     SRV_BUFFER_BASE + slot);
    }

    void Metal4CommandList::BuildAccelerationStructure(MTL::AccelerationStructure* as,
                                                       MTL4::AccelerationStructureDescriptor* descriptor,
                                                       MTL::Buffer* scratch) {
        EnsureComputeEncoder();
        ComputeBarrierIfNeeded();
        computeEncoder->buildAccelerationStructure(as, descriptor,
                                                   MTL4::BufferRange::Make(scratch->gpuAddress(), scratch->length()));
    }

    void Metal4CommandList::WriteCompactedSize(MTL::AccelerationStructure* as, MTL::Buffer* size) {
        EnsureComputeEncoder();
        ComputeBarrierIfNeeded();
        computeEncoder->writeCompactedAccelerationStructureSize(as, MTL4::BufferRange::Make(size->gpuAddress(), size->length()));
    }

    void Metal4CommandList::CopyAndCompact(MTL::AccelerationStructure* from, MTL::AccelerationStructure* to) {
        EnsureComputeEncoder();
        ComputeBarrierIfNeeded();
        computeEncoder->copyAndCompactAccelerationStructure(from, to);
    }

    void Metal4CommandList::BuildTLAS(GpuAccelerationStructure* tlas, const InstanceDesc* instances, unsigned count) {
        auto* as = static_cast<MetalAccelerationStructure*>(tlas);
        if (count > as->maxInstances) throw std::runtime_error("too many TLAS instances");
        BeginFrameIfNeeded();   // the ring slot is only known inside a frame

        std::vector<MTL::IndirectAccelerationStructureInstanceDescriptor> data(count);
        for (unsigned i = 0; i < count; i++)
        {
            const float* m = instances[i].transform;
            // rows of a row-vector matrix = columns of Metal's column-vector matrix
            for (int c = 0; c < 4; c++)
                data[i].transformationMatrix.columns[c] = MTL::PackedFloat3(m[4 * c], m[4 * c + 1], m[4 * c + 2]);
            data[i].options = MTL::AccelerationStructureInstanceOptionOpaque;
            data[i].mask    = instances[i].mask;
            data[i].intersectionFunctionTableOffset = 0;
            data[i].userID  = i;
            data[i].accelerationStructureID =
                static_cast<MetalAccelerationStructure*>(instances[i].blas)->handle->gpuResourceID();
        }
        const size_t bytes = data.size() * sizeof(data[0]);

        auto* descriptor = MTL4::InstanceAccelerationStructureDescriptor::alloc()->init();
        descriptor->setInstanceDescriptorBuffer(MTL4::BufferRange::Make(PushConstants(data.data(), bytes), bytes));
        descriptor->setInstanceDescriptorType(MTL::AccelerationStructureInstanceDescriptorTypeIndirect);
        descriptor->setInstanceDescriptorStride(sizeof(data[0]));
        descriptor->setInstanceCount(count);
        BuildAccelerationStructure(as->handle, descriptor, as->scratch);
        descriptor->release();
    }

    void Metal4CommandList::CopyStructureCount(GpuBuffer* dst, unsigned dstOffset, GpuBuffer* appendBuffer) {
        auto* mtlAppend = static_cast<MetalBuffer*>(appendBuffer);
        auto* mtlDst = static_cast<MetalBuffer*>(dst);
        if (!mtlAppend->counter) return;
        EnsureComputeEncoder();
        ComputeBarrierIfNeeded();
        computeEncoder->copyFromBuffer(mtlAppend->counter, 0, mtlDst->buffer, dstOffset, 4);
    }

    void Metal4CommandList::CopyBuffer(GpuBuffer* dst, GpuBuffer* src) {
        auto* mtlSrc = static_cast<MetalBuffer*>(src);
        auto* mtlDst = static_cast<MetalBuffer*>(dst);
        EnsureComputeEncoder();
        ComputeBarrierIfNeeded();
        computeEncoder->copyFromBuffer(mtlSrc->buffer, 0, mtlDst->buffer, 0, mtlSrc->buffer->length());
    }

}
