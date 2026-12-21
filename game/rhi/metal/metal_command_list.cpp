//
// Metal backend — CommandList implementation (STUBS, METAL_PORT.md B.5).
//
#include "metal_command_list.hpp"
#include "metal_translate.hpp"
#include <iostream>
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

namespace val_cg::rhi::metal {

    MetalCommandList::MetalCommandList(MTL::CommandQueue* queue, CA::MetalLayer* layer,
                                       MetalRenderTarget* backbuffer)
        : queue(queue), layer(layer), backbuffer(backbuffer) {}

    // ---------------------------------------------------------------- lifecycle (yours)

    void MetalCommandList::BeginFrameIfNeeded() {
        if (cmdBuf) return;

        framePool = NS::AutoreleasePool::alloc()->init();
        cmdBuf = queue->commandBuffer();
        drawable = layer->nextDrawable();
        if (!drawable) return;
        backbuffer->texture = drawable->texture();
    }

    void MetalCommandList::EnsureRenderEncoder() {
        if (renderEncoder) return;
        BeginFrameIfNeeded();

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

    void MetalCommandList::EndEncoder() {
        if (!renderEncoder) return;

        renderEncoder->endEncoding();
        renderEncoder = nullptr;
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

    void MetalCommandList::EndFrame() {
        FlushPendingClears();
        EndEncoder();

        if (drawable)
        {
            cmdBuf->presentDrawable(drawable);
            cmdBuf->commit();
        }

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
                    std::cerr << "Compute shader stage not implemented";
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
                std::cerr << "Compute shader stage tex binding not implemented\n";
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
    void MetalCommandList::SetBufferSRV(ShaderStage, unsigned, GpuBuffer*) {}

    void MetalCommandList::Draw(unsigned vertexCount, unsigned startVertex)
    {
        EnsureRenderEncoder();
        if (!renderEncoder) return;
        if (!pipeline || !pipeline->pso) return;
        FlushConstantBuffers();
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
        FlushTexturesAndSamplers();
        renderEncoder->drawIndexedPrimitives(ToMTL(pipeline->topology),
            indexCount, ToMTL(indexFormat),
            indexBuffer->buffer, startIndex*ByteSize(indexFormat),
            1, baseVertex, 0);
    }
    void MetalCommandList::DrawIndexedInstancedIndirect(GpuBuffer*, unsigned) {}

    void MetalCommandList::SetComputeShader(GpuShader*) {}
    void MetalCommandList::SetComputeUAV(unsigned, GpuBuffer*, unsigned) {}
    void MetalCommandList::Dispatch(unsigned, unsigned, unsigned) {}
    void MetalCommandList::CopyStructureCount(GpuBuffer*, unsigned, GpuBuffer*) {}
    void MetalCommandList::CopyBuffer(GpuBuffer*, GpuBuffer*) {}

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
                }
                break;
            }
        case ShaderStage::Pixel:
            {
                for (int i = start; i < start + count; i++)
                {
                    fragmentTextures[i] = nullptr;
                    if (renderEncoder) renderEncoder->setFragmentTexture(nullptr, i);
                }
                break;
            }
        case ShaderStage::Compute:
            {
                std::cerr << "Compute shader stage texture unbinding not implemented\n";
                break;
            }
        }
    }
    void MetalCommandList::UnbindComputeUAVs(unsigned, int) {}

}
