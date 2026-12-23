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

namespace MTL { class AccelerationStructure; class Texture; class Buffer; class Function; class RenderPipelineState; class DepthStencilState; class SamplerState; class ComputePipelineState; }

namespace val_cg::rhi::metal {
    class MetalCommandListBase;

    // Metal's vertex stage has ONE buffer table for vertex data and constants
    // Constant buffers keep their RHI slot n (0..7), vertex is in the end just because I said so
    inline constexpr unsigned VERTEX_BUFFER_INDEX = 30;

    // One buffer table per stage, split into ranges:
    // CB n -> n, buffer SRV n -> 8+n, UAV n -> 16+n, append counter of UAV n -> 24+n.
    inline constexpr unsigned SRV_BUFFER_BASE     = 8;
    inline constexpr unsigned UAV_BUFFER_BASE     = 16;
    inline constexpr unsigned COUNTER_BUFFER_BASE = 24;
    inline constexpr unsigned MAX_BUFFER_RANGE    = 8;   // slots per range above
    inline constexpr unsigned MAX_UAV_SLOTS       = 7;   // counter of UAV 7 would be index 31; Metal stops at 30
    static_assert(COUNTER_BUFFER_BASE + MAX_UAV_SLOTS <= 31);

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
        MetalCommandListBase* commandList = nullptr;   // readback buffers only: to submit + wait
        void Readback(void* dst, size_t bytes) override;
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

    class MetalAccelerationStructure : public GpuAccelerationStructure {
    public:
        MTL::AccelerationStructure* handle = nullptr;
        MTL::Buffer* scratch      = nullptr;   // TLAS only: kept for the rebuild every frame
        unsigned     maxInstances = 0;         // TLAS only
        ~MetalAccelerationStructure() override;
    };

    class MetalSampler : public GpuSampler {
    public:
        // Shared, owned by the device's sampler cache
        MTL::SamplerState* sampler = nullptr;
    };

}
