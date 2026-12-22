//
// Metal backend — concrete RHI resource implementations.
//
// STUBS (METAL_PORT.md B.5): every class is an empty shell so the device can hand out
// stable, non-null handles. The planned members are listed per class; they get filled
// in phase by phase (C.2 for the layout, later phases for specifics).
//
#pragma once
#include <vector>
#include <cstddef>
#include <cstring>

#include "../rhi_resources.hpp"
#include "../rhi_enums.hpp"

namespace MTL { class Texture; class Buffer; class Function; class RenderPipelineState; class DepthStencilState; class SamplerState; class ComputePipelineState; }

namespace val_cg::rhi::metal {
    class MetalCommandList;

    // Metal's vertex stage has ONE buffer table for vertex data and constants
    // Constant buffers keep their RHI slot n (0..7), vertex is in the end just because I said so
    inline constexpr unsigned VERTEX_BUFFER_INDEX = 30;

    // The other buffer kinds share the SAME per-stage [[buffer(n)]] table as the constant
    // buffers, so each gets its own range. D3D11 had separate b/t/u
    // registers; Metal has one buffer table per stage.
    //   SetConstantBuffer(stage, n)  -> buffer(n)        n < 8
    //   SetBufferSRV(stage, n)       -> buffer(8 + n)    HLSL StructuredBuffer   tN
    //   SetComputeUAV(n)             -> buffer(16 + n)   HLSL RW/AppendStructuredBuffer uN
    //   append counter of UAV n      -> buffer(24 + n)   the hidden counter, made explicit
    inline constexpr unsigned SRV_BUFFER_BASE     = 8;
    inline constexpr unsigned UAV_BUFFER_BASE     = 16;
    inline constexpr unsigned COUNTER_BUFFER_BASE = 24;
    inline constexpr unsigned MAX_BUFFER_RANGE    = 8;   // slots per range above

    class MetalShader : public GpuShader {
    public:
        ShaderStage stage{};
        MTL::Function* function = nullptr;

        MTL::ComputePipelineState* computePso = nullptr;
        unsigned threadsPerGroup = 1;

        ~MetalShader() override;
    };

    class MetalBuffer : public GpuBuffer {
    public:
        MTL::Buffer* buffer{};
        std::vector<std::byte> cpuCopy {}; //for dynamic buffers
        bool dynamic{};
        // D3D11's append/consume counter, a separate 4-byte buf for desc.append
        MTL::Buffer* counter = nullptr;
        void Update(const void* buf, size_t cnt) override
        {
            if (dynamic)
            {
                cpuCopy.resize(cnt); // or just check that cnt == cpuCopy.size()?
                memcpy(cpuCopy.data(), buf, cnt);
            }
        }
        // I: only set on readback (staging) buffers, by CreateBuffer. The GPU may not have
        // written this buffer yet when Readback is called: the copy into it is still sitting
        // in the frame's unsubmitted command buffer. So Readback has to make the command list
        // submit and wait first, and a buffer otherwise knows nothing about command lists.
        // Non-owning: the device owns both.
        MetalCommandList* commandList = nullptr;
        void Readback(void* dst, size_t bytes) override;   // defined in metal_device.cpp
        ~MetalBuffer() override;
    };

    class MetalPipeline : public GpuPipeline {
    public:
        // Shared, owned by the device caches
        // pso == nullptr means "could not be built" (e.g. a missing shader)
        MTL::RenderPipelineState* pso = nullptr;
        MTL::DepthStencilState*   dss = nullptr;

        // Encoder / draw state in Metal (not part of the PSO), applied by the command list
        // every time this pipeline is bound. Kept as RHI enums
        CullMode          cull      = CullMode::Back;
        FillMode          fill      = FillMode::Solid;
        bool              depthClip = true;
        int               depthBias = 0;
        float             slopeScaledDepthBias = 0.f;
        PrimitiveTopology topology  = PrimitiveTopology::TriangleList;

        unsigned          stride    = 0;   // computed vertex stride, for the SetVertexBuffer cross-check
    };

    // MTL::Texture* texture. A render/depth target and its sampleable
    // GpuTexture wrap the SAME MTL::Texture (Metal has no separate views to create).
    class MetalTexture : public GpuTexture {
    public:
        MTL::Texture* texture = nullptr;
    };

    // A pending clear is how ClearRenderTarget/ClearDepth work in Metal (no clear command
    // exists): the clear is remembered here and becomes loadAction = Clear on the next
    // render pass that uses this target, which then resets the flag.
    // Stored on the target itself (instead of a map<target, value> in the command list):
    // one clear per target can be pending, and a re-clear just overwrites it.
    class MetalRenderTarget : public GpuRenderTarget {
    public:
        // Backbuffer: NOT owned, re-pointed to the current drawable's texture every frame.
        // Other render targets (G-buffer, phase G): owned by the device.
        MTL::Texture* texture = nullptr;
        bool  hasPendingClear = false;
        float clearColor[4]   = {0.f, 0.f, 0.f, 1.f};
    };

    class MetalDepthTarget : public GpuDepthTarget {
    public:
        MTL::Texture* texture = nullptr;
        bool  hasPendingClear = false;
        float clearDepth      = 1.f;
    };

    class MetalSampler : public GpuSampler {
    public:
        // Shared, owned by the device's sampler cache
        MTL::SamplerState* sampler = nullptr;
    };

}
