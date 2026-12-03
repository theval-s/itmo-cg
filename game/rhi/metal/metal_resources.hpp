//
// Metal backend — concrete RHI resource implementations.
//
// STUBS: every class is an empty shell so the device can hand out
// stable, non-null handles. The planned members are listed per class; they get filled
// in step by step.
//
#pragma once
#include "../rhi_resources.hpp"
#include "../rhi_enums.hpp"

namespace val_cg::rhi::metal {

    // Planned: MTL::Function* function; ShaderStage stage;
    //          threadgroup size for compute kernels — the RHI doesn't carry it.
    class MetalShader : public GpuShader {
    public:
        ShaderStage stage{};
    };

    // Planned: MTL::Buffer* buffer; bool dynamic;
    //          std::vector<std::byte> cpuCopy (dynamic CBs, sent with setBytes);
    //          append counter buffer.
    class MetalBuffer : public GpuBuffer {
    public:
        void Update(const void*, size_t) override {}
        void Readback(void*, size_t) override {}         // commit + waitUntilCompleted + memcpy
    };

    // Planned: MTL::RenderPipelineState*, MTL::DepthStencilState*, and the parts of
    // PipelineDesc that are encoder/draw state in Metal: cull, fill, depthBias,
    // slopeScaledDepthBias, depthClip, MTL::PrimitiveType.
    class MetalPipeline : public GpuPipeline {
    };

    // Planned: MTL::Texture* texture. A render/depth target and its sampleable
    // GpuTexture wrap the SAME MTL::Texture (Metal has no separate views to create).
    class MetalTexture : public GpuTexture {
    };

    class MetalRenderTarget : public GpuRenderTarget {
    };

    class MetalDepthTarget : public GpuDepthTarget {
    };

    // Planned: MTL::SamplerState* sampler.
    class MetalSampler : public GpuSampler {
    };

}
