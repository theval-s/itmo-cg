//
// Metal backend — CommandList implementation (STUBS, METAL_PORT.md B.5).
//
#include "metal_command_list.hpp"
#include "metal_translate.hpp"
#include <iostream>
#include <string>
#include <filesystem>
#include <cstdlib>
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

namespace val_cg::rhi::metal {

    MetalCommandList::MetalCommandList(MTL::CommandQueue* queue, CA::MetalLayer* layer,
                                       MetalRenderTarget* backbuffer)
        : queue(queue), layer(layer), backbuffer(backbuffer) {
        // VAL_CAPTURE_FRAME=120 specifies the 120th frame to be captured
        if (const char* f = std::getenv("VAL_CAPTURE_FRAME")) captureFrame = std::atoi(f);
        frameSemaphore = dispatch_semaphore_create(MAX_FRAMES_IN_FLIGHT);
    }

    // ---------------------------------------------------------------- GPU capture

    void MetalCommandList::BeginCaptureIfRequested() {
        if (frameIndex != captureFrame) return;
        auto* mgr = MTL::CaptureManager::sharedCaptureManager();
        if (!mgr->supportsDestination(MTL::CaptureDestinationGPUTraceDocument)) {
            std::cerr << "[capture] unavailable: run with MTL_CAPTURE_ENABLED=1\n";
            return;
        }
        const std::string out = "./capture_frame" + std::to_string(frameIndex) + ".gputrace";
        std::error_code ec;
        std::filesystem::remove_all(out, ec);   // capture fails if the file exists

        auto* desc = MTL::CaptureDescriptor::alloc()->init();
        desc->setCaptureObject(queue);
        desc->setDestination(MTL::CaptureDestinationGPUTraceDocument);
        desc->setOutputURL(NS::URL::fileURLWithPath(NS::String::string(out.c_str(), NS::UTF8StringEncoding)));
        NS::Error* err = nullptr;
        capturing = mgr->startCapture(desc, &err);
        desc->release();
        if (capturing) std::cout << "[capture] frame " << frameIndex << " -> " << out << "\n";
        else std::cerr << "[capture] failed: " << (err ? err->localizedDescription()->utf8String() : "?") << "\n";
    }

    void MetalCommandList::EndCaptureIfActive() {
        if (!capturing) return;
        MTL::CaptureManager::sharedCaptureManager()->stopCapture();
        capturing = false;
    }

    // ---------------------------------------------------------------- lifecycle

    void MetalCommandList::BeginFrameIfNeeded() {
        if (cmdBuf) return;
        // if pool, drawable and texture exist - we only create cmdBuf (to handle mid frame cmdbuf refresh)
        if (!framePool)
        {
            dispatch_semaphore_wait(frameSemaphore, DISPATCH_TIME_FOREVER);
            framePool = NS::AutoreleasePool::alloc()->init();
            BeginCaptureIfRequested();
        }
        cmdBuf = queue->commandBuffer();
        if (!drawable) drawable = layer->nextDrawable();
        if (!drawable) return;
        if (!backbuffer->texture) backbuffer->texture = drawable->texture();
    }

    void MetalCommandList::EnsureRenderEncoder() {
        if (renderEncoder) return;
        BeginFrameIfNeeded();
        EndEncoder(); //only one can be opened

        bool needsEncoder = false;
        auto* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();
        for (int i = 0; i < numColorTargets; i++)
        {
            auto rt = colorTargets[i];
            if (!rt->texture) continue;
            needsEncoder = true;
            auto* colorSlot = rpd->colorAttachments()->object(i);
            colorSlot->setTexture(rt->texture);
            colorSlot->setLoadAction(rt->hasPendingClear ? MTL::LoadActionClear : MTL::LoadActionLoad);
            colorSlot->setStoreAction(MTL::StoreAction::StoreActionStore);
            colorSlot->setClearColor(MTL::ClearColor::Make(rt->clearColor[0], rt->clearColor[1],
                                                        rt->clearColor[2], rt->clearColor[3]));
            rt->hasPendingClear = false;
        }
        if (depthTarget && depthTarget->texture)
        {
            needsEncoder = true;
            auto rt = depthTarget;
            auto* depthDesc = rpd->depthAttachment();
            depthDesc->setTexture(rt->texture);
            depthDesc->setLoadAction(rt->hasPendingClear ? MTL::LoadActionClear : MTL::LoadActionLoad);
            depthDesc->setStoreAction(MTL::StoreAction::StoreActionStore);
            depthDesc->setClearDepth(rt->clearDepth);
            rt->hasPendingClear = false;
        }
        if (!needsEncoder) return;
        renderEncoder = cmdBuf->renderCommandEncoder(rpd);
        renderEncoder->setViewport(MTL::Viewport(viewport[0], viewport[1], viewport[2], viewport[3], 0.0, 1.0));
        if (vertexBuffer && vertexBuffer->buffer) renderEncoder->setVertexBuffer(vertexBuffer->buffer,0, vertexStride, VERTEX_BUFFER_INDEX);
        ApplyPipeline();   // a fresh encoder has NO pipeline bound
    }

    void MetalCommandList::EnsureComputeEncoder()
    {
        if (computeEncoder) return;
        BeginFrameIfNeeded();
        EndEncoder();

        computeEncoder = cmdBuf->computeCommandEncoder();
    }

    void MetalCommandList::EnsureBlitEncoder()
    {
        if (blitEncoder) return;
        BeginFrameIfNeeded();
        EndEncoder();

        blitEncoder = cmdBuf->blitCommandEncoder();
    }

    void MetalCommandList::EndEncoder() {
        if (!renderEncoder && !computeEncoder && !blitEncoder) return;

        if (renderEncoder)
        {
            renderEncoder->endEncoding();
            renderEncoder = nullptr;
            return;
        }
        if (computeEncoder)
        {
            computeEncoder->endEncoding();
            computeEncoder = nullptr;
            return;
        }
        if (blitEncoder)
        {
            blitEncoder->endEncoding();
            blitEncoder = nullptr;
            return;
        }
    }

    void MetalCommandList::FlushPendingClears() {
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

    void MetalCommandList::SubmitAndWait() {
        if (!cmdBuf) return;

        EndEncoder();
        cmdBuf->commit();
        cmdBuf->waitUntilCompleted();
        if (cmdBuf->status() == MTL::CommandBufferStatusError)
        {
            std::cerr << cmdBuf->error()->localizedDescription()->utf8String() << std::endl;
        }
        cmdBuf = nullptr;

        // TODO(you), phase I
    }

    void MetalCommandList::EndFrame() {
        FlushPendingClears();
        EndEncoder();

        if (!cmdBuf) cmdBuf = queue->commandBuffer();
        if (drawable)
        {
            cmdBuf->addCompletedHandler([sem = frameSemaphore](MTL::CommandBuffer*) {
                dispatch_semaphore_signal(sem);
            });
            cmdBuf->presentDrawable(drawable);
            cmdBuf->commit();
        } else if (framePool)
        {
            dispatch_semaphore_signal(frameSemaphore);
        }

        EndCaptureIfActive();
        ++frameIndex;

        if (framePool) framePool->release();
        cmdBuf = nullptr;
        drawable = nullptr;
        backbuffer->texture = nullptr;
        framePool = nullptr;
    }

    // ---------------------------------------------------------------- targets (yours)

    void MetalCommandList::SetRenderTargets(GpuRenderTarget* const* targets, int count, GpuDepthTarget* depth) {
        //натягиваем сову на глобус (mtl на dx11-like апи)
        auto found = [&targets, &count](MetalRenderTarget* tgt)
        {
            for (int i = 0; i < count; i++)
            {
                if (targets[i] == tgt)
                {
                    return true;
                }
            }
            return false;
        };

        bool needsFlush = false;
        for (int i = 0; i < numColorTargets; i++)
        {
            // чистим только то что уходит
            auto target = colorTargets[i];
            if (target->hasPendingClear && !found(target))
            {
                needsFlush = true;
            }
        }
        if (depthTarget && depthTarget->hasPendingClear && depthTarget != depth)
        {
            needsFlush = true;
        }
        if (needsFlush) FlushPendingClears();
        EndEncoder();

        if (count > MAX_COLOR_TARGETS) throw std::runtime_error("Too many color targets");
        for (int i = 0; i < count; i++)
        {
            colorTargets[i] = static_cast<MetalRenderTarget*>(targets[i]);
        }
        numColorTargets = count;

        depthTarget = static_cast<MetalDepthTarget*>(depth);
    }

    void MetalCommandList::ClearRenderTarget(GpuRenderTarget* target, const float rgba[4]) {
        auto* rt = static_cast<MetalRenderTarget*>(target);
        rt->clearColor[0] = rgba[0];
        rt->clearColor[1] = rgba[1];
        rt->clearColor[2] = rgba[2];
        rt->clearColor[3] = rgba[3];
        rt->hasPendingClear = true;

        if (renderEncoder)
        {
            EndEncoder();
        }
    }

    void MetalCommandList::ClearDepth(GpuDepthTarget* depth, float value) {
        auto* dt = static_cast<MetalDepthTarget*>(depth);
        dt->clearDepth = value;
        dt->hasPendingClear = true;

        if (renderEncoder)
        {
            EndEncoder();
        }
    }

    void MetalCommandList::SetViewport(float x, float y, float width, float height) {
        viewport[0] = x;
        viewport[1] = y;
        viewport[2] = width;
        viewport[3] = height;

        if (renderEncoder)
        {
            renderEncoder->setViewport(MTL::Viewport(viewport[0], viewport[1], viewport[2], viewport[3], 0.0, 1.0));
        }
    }

    void MetalCommandList::SetPipeline(GpuPipeline* p) {
        pipeline = static_cast<MetalPipeline*>(p);
        if (renderEncoder) ApplyPipeline();   // same store-then-apply-if-open pattern as SetViewport
    }

    void MetalCommandList::ApplyPipeline() {
        if (!renderEncoder || !pipeline || !pipeline->pso) return;

        renderEncoder->setRenderPipelineState(pipeline->pso);
        renderEncoder->setDepthStencilState(pipeline->dss);
        renderEncoder->setCullMode(ToMTL(pipeline->cull));
        renderEncoder->setTriangleFillMode(ToMTL(pipeline->fill));
        renderEncoder->setDepthBias(float(pipeline->depthBias), pipeline->slopeScaledDepthBias, 0.f);
        renderEncoder->setDepthClipMode(pipeline->depthClip ? MTL::DepthClipModeClip : MTL::DepthClipModeClamp);
    }
    void MetalCommandList::SetVertexBuffer(GpuBuffer* vb, unsigned stride)
    {
        vertexBuffer = static_cast<MetalBuffer*>(vb);
        vertexStride = stride;
        if (renderEncoder && vertexBuffer && vertexBuffer->buffer)
        {
            renderEncoder->setVertexBuffer(vertexBuffer->buffer, 0, stride, VERTEX_BUFFER_INDEX);
        }
    }
    void MetalCommandList::SetIndexBuffer(GpuBuffer* ib, IndexFormat format)
    {
        indexBuffer = static_cast<MetalBuffer*>(ib);
        indexFormat = format;
    }
    void MetalCommandList::SetConstantBuffer(ShaderStage stage, unsigned slot, GpuBuffer* cb) {
        if (slot>=MAX_CB_SLOTS)
        {
            throw std::runtime_error("CB slot out of range: " + std::to_string(slot));
        }
        switch (stage)
        {
            case ShaderStage::Vertex:
                {
                    vertexCBs[slot] = static_cast<MetalBuffer*>(cb);
                    break;
                }
            case ShaderStage::Pixel:
                {
                    fragmentCBs[slot] = static_cast<MetalBuffer*>(cb);
                    break;
                }
            case ShaderStage::Compute:
                {
                    computeCBs[slot] = static_cast<MetalBuffer*>(cb);
                    break;
                }
        }
    }

    void MetalCommandList::FlushConstantBuffers() {
        for (int i = 0; i < MAX_CB_SLOTS; i++)
        {
            auto vcb = vertexCBs[i];
            if (vcb)
            {
                if (vcb->dynamic)
                {
                    renderEncoder->setVertexBytes(vcb->cpuCopy.data(), vcb->cpuCopy.size(), i);
                }
                else
                {
                    renderEncoder->setVertexBuffer(vcb->buffer, 0, i);
                }
            }
            //fragment and vertex tables are different so we can bind to the same i
            auto fcb = fragmentCBs[i];
            if (fcb)
            {
                if (fcb->dynamic)
                {
                    renderEncoder->setFragmentBytes(fcb->cpuCopy.data(), fcb->cpuCopy.size(), i);
                }
                else
                {
                    renderEncoder->setFragmentBuffer(fcb->buffer, 0, i);
                }
            }
        }
    }

    void MetalCommandList::FlushSRVs()
    {
        for (int i = 0; i < MAX_BUFFER_RANGE; i++)
        {
            auto* vb = vertexBufferSRVs[i];
            if (vb)
            {
                renderEncoder->setVertexBuffer(vb->buffer, 0, SRV_BUFFER_BASE + i);
            }

            auto fb = fragmentBufferSRVs[i];
            if (fb)
            {
                renderEncoder->setFragmentBuffer(fb->buffer, 0, SRV_BUFFER_BASE + i);
            }

        }
    }

    void MetalCommandList::SetTexture(ShaderStage stage, unsigned slot, GpuTexture* tex) {
        if (slot >= MAX_TEXTURE_SLOTS)
        {
            throw std::runtime_error("Texture slot out of range: " + std::to_string(slot));
        }
        switch (stage)
        {
        case ShaderStage::Vertex:
            {
                vertexTextures[slot] = static_cast<MetalTexture*>(tex);
                break;
            }
        case ShaderStage::Pixel:
            {
                fragmentTextures[slot] = static_cast<MetalTexture*>(tex);
                break;
            }
        case ShaderStage::Compute:
            {
                computeTextures[slot] = static_cast<MetalTexture*>(tex);
                break;
            }
        }
    }

    void MetalCommandList::SetSampler(ShaderStage stage, unsigned slot, GpuSampler* samp) {
        if (slot >= MAX_SAMPLER_SLOTS)
        {
            throw std::runtime_error("Sampler slot out of range: " + std::to_string(slot));
        }
        switch (stage)
        {
        case ShaderStage::Vertex:
            {
                vertexSamplers[slot] = static_cast<MetalSampler*>(samp);
                break;
            }
        case ShaderStage::Pixel:
            {
                fragmentSamplers[slot] = static_cast<MetalSampler*>(samp);
                break;
            }
        case ShaderStage::Compute:
            {
                std::cerr << "Compute shader stage sampler binding not implemented\n";
                break;
            }
        }
    }

    void MetalCommandList::FlushTexturesAndSamplers() {
        static_assert(MAX_TEXTURE_SLOTS==MAX_SAMPLER_SLOTS); //just add another for if this changes
        for (int i = 0; i < MAX_TEXTURE_SLOTS; i++)
        {
            if (vertexTextures[i] && vertexTextures[i]->texture)
            {
                renderEncoder->setVertexTexture(vertexTextures[i]->texture, i);
            }
            if (fragmentTextures[i] && fragmentTextures[i]->texture)
            {
                renderEncoder->setFragmentTexture(fragmentTextures[i]->texture, i);
            }
            if (vertexSamplers[i] && vertexSamplers[i]->sampler)
            {
                renderEncoder->setVertexSamplerState(vertexSamplers[i]->sampler, i);
            }
            if (fragmentSamplers[i] && fragmentSamplers[i]->sampler)
            {
                renderEncoder->setFragmentSamplerState(fragmentSamplers[i]->sampler, i);
            }
        }
    }
    void MetalCommandList::SetBufferSRV(ShaderStage stage, unsigned slot, GpuBuffer* buf)
    {
        if (slot >= MAX_BUFFER_RANGE)
            throw std::runtime_error("Buffer SRV slot out of range: " + std::to_string(slot));
        switch (stage)
        {
        case ShaderStage::Vertex:
            {
                vertexBufferSRVs[slot] = static_cast<MetalBuffer*>(buf);
                break;
            }
        case ShaderStage::Pixel:
            {
                fragmentBufferSRVs[slot] = static_cast<MetalBuffer*>(buf);
                break;
            }
        case ShaderStage::Compute:
            {
                std::cerr << "Compute shader srv binding not implemented\n";
                break;
            }
        }
    }

    void MetalCommandList::Draw(unsigned vertexCount, unsigned startVertex)
    {
        EnsureRenderEncoder();
        if (!renderEncoder) return;
        if (!pipeline || !pipeline->pso) return;
        FlushConstantBuffers();
        FlushSRVs();
        FlushTexturesAndSamplers();
        renderEncoder->drawPrimitives(ToMTL(pipeline->topology), startVertex, vertexCount);
    }
    void MetalCommandList::DrawIndexed(unsigned indexCount, unsigned startIndex, int baseVertex)
    {
        EnsureRenderEncoder();
        if (!renderEncoder) return;
        if (!pipeline || !pipeline->pso) return;
        if (!indexBuffer || !indexBuffer->buffer) return;

        FlushConstantBuffers();
        FlushSRVs();
        FlushTexturesAndSamplers();
        renderEncoder->drawIndexedPrimitives(ToMTL(pipeline->topology),
            indexCount, ToMTL(indexFormat),
            indexBuffer->buffer, startIndex*ByteSize(indexFormat),
            1, baseVertex, 0);
    }
    void MetalCommandList::DrawIndexedInstancedIndirect(GpuBuffer* args, unsigned argsOffset)
    {
        auto* mtlBufArgs = static_cast<MetalBuffer*>(args);
        EnsureRenderEncoder();
        if (!renderEncoder) return;
        if (!pipeline || !pipeline->pso) return;
        if (!indexBuffer || !indexBuffer->buffer) return;

        FlushConstantBuffers();
        FlushSRVs();
        FlushTexturesAndSamplers();
        renderEncoder->drawIndexedPrimitives(ToMTL(pipeline->topology),
            ToMTL(indexFormat), indexBuffer->buffer, 0, mtlBufArgs->buffer, argsOffset);
    }

    void MetalCommandList::SetComputeShader(GpuShader* cs)
    {
        computeShader = static_cast<MetalShader*>(cs);
    }
    void MetalCommandList::SetComputeUAV(unsigned slot, GpuBuffer* buf, unsigned initialCount)
    {
        if (slot >= MAX_BUFFER_RANGE)
        {
            throw std::runtime_error("Compute UAV slot out of range: " + std::to_string(slot));
        }
        computeUAVs[slot] = static_cast<MetalBuffer*>(buf);
        if (initialCount != NO_RESET) pendingCounterReset[slot] = initialCount;
    }
    void MetalCommandList::Dispatch(unsigned groupsX, unsigned groupsY, unsigned groupsZ)
    {
        if (!computeShader) return;
        //apply resets to buffers
        //blit to let gpu handle order for us without fences and barriers....
        for (int i = 0; i < MAX_BUFFER_RANGE; i++)
        {
            if (computeUAVs[i] && computeUAVs[i]->counter && pendingCounterReset[i] != NO_RESET)
            {
                EnsureBlitEncoder();
                blitEncoder->fillBuffer(computeUAVs[i]->counter, NS::Range(0,4), pendingCounterReset[i]);
                pendingCounterReset[i] = NO_RESET;
            }
        }

        EnsureComputeEncoder();
        computeEncoder->setComputePipelineState(computeShader->computePso);

        static_assert(MAX_CB_SLOTS==MAX_BUFFER_RANGE);
        for (int i = 0; i < MAX_CB_SLOTS; i++)
        {
            auto ccb = computeCBs[i];
            if (ccb)
            {
                if (ccb->dynamic)
                    computeEncoder->setBytes(ccb->cpuCopy.data(), ccb->cpuCopy.size(), i);
                else
                    computeEncoder->setBuffer(ccb->buffer, 0, i);
            }

            auto uav = computeUAVs[i];
            if (uav)
            {
                computeEncoder->setBuffer(uav->buffer, 0, UAV_BUFFER_BASE + i);
                computeEncoder->setBuffer(uav->counter, 0, COUNTER_BUFFER_BASE + i);
            }
        }
        for (int i = 0; i < MAX_TEXTURE_SLOTS; i++)
        {
            auto tex = computeTextures[i];
            if (tex)
            {
                computeEncoder->setTexture(tex->texture, i);
            }
        }
        computeEncoder->dispatchThreadgroups(MTL::Size(groupsX, groupsY, groupsZ),
            MTL::Size(computeShader->threadsPerGroup, 1, 1));
    }
    void MetalCommandList::CopyStructureCount(GpuBuffer* dst, unsigned dstOffset, GpuBuffer* appendBuffer)
    {
        auto* mtlAppend = static_cast<MetalBuffer*>(appendBuffer);
        auto* mtlDst = static_cast<MetalBuffer*>(dst);
        if (!mtlAppend->counter) return;
        EnsureBlitEncoder();
        blitEncoder->copyFromBuffer(mtlAppend->counter, 0, mtlDst->buffer, dstOffset, 4);
    }
    void MetalCommandList::CopyBuffer(GpuBuffer* dst, GpuBuffer* src)
    {
        auto* mtlSrc = static_cast<MetalBuffer*>(src);
        auto* mtlDst = static_cast<MetalBuffer*>(dst);
        EnsureBlitEncoder();
        blitEncoder->copyFromBuffer(mtlSrc->buffer, 0, mtlDst->buffer, 0, mtlSrc->buffer->length());
    }

    void MetalCommandList::UnbindTextures(ShaderStage stage, unsigned start, int count)
    {
        if (start + count > MAX_TEXTURE_SLOTS) count = MAX_TEXTURE_SLOTS - start;
        switch (stage)
        {
        case ShaderStage::Vertex:
            {
                for (int i = start; i < start + count; i++)
                {
                    vertexTextures[i] = nullptr;
                    if (renderEncoder) renderEncoder->setVertexTexture(nullptr, i);
                    if (i >= MAX_BUFFER_RANGE) continue;   // texture slots outnumber buffer SRV slots
                    vertexBufferSRVs[i] = nullptr;
                    if (renderEncoder) renderEncoder->setVertexBuffer(nullptr, 0, SRV_BUFFER_BASE+i);

                }
                break;
            }
        case ShaderStage::Pixel:
            {
                for (int i = start; i < start + count; i++)
                {
                    fragmentTextures[i] = nullptr;
                    if (renderEncoder) renderEncoder->setFragmentTexture(nullptr, i);
                    if (i >= MAX_BUFFER_RANGE) continue;
                    fragmentBufferSRVs[i] = nullptr;
                    if (renderEncoder) renderEncoder->setFragmentBuffer(nullptr, 0, SRV_BUFFER_BASE+i);
                }
                break;
            }
        case ShaderStage::Compute:
            {
                for (int i = start; i < start + count; i++)
                {
                    computeTextures[i] = nullptr;
                }
                break;
            }
        }
    }
    void MetalCommandList::UnbindComputeUAVs(unsigned slot, int count)
    {
        if (slot >= MAX_BUFFER_RANGE)
        { //todo: remove range checks for perf? make it static asserts?
            throw std::runtime_error("Compute UAV slot out of range: " + std::to_string(slot));
        }
        if (slot+count > MAX_BUFFER_RANGE) count = MAX_BUFFER_RANGE - slot;
        for (int i = 0; i < count; i++)
        {
            computeUAVs[slot + i] = nullptr;
            pendingCounterReset[slot + i] = NO_RESET;
        }
    }

}
