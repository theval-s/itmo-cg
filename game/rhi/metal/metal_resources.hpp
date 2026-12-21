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

namespace MTL { class Texture; class Buffer; class Function; class RenderPipelineState; class DepthStencilState; class SamplerState; }

namespace val_cg::rhi::metal {

    // Metal's vertex stage has ONE buffer table for vertex data and constants
    // Constant buffers keep their RHI slot n (0..7), vertex is in the end just because I said so
    inline constexpr unsigned VERTEX_BUFFER_INDEX = 30;

    // Planned (C.3): MTL::Function* function; ShaderStage stage;
    //                threadgroup size for compute kernels (H) — the RHI doesn't carry it.
    class MetalShader : public GpuShader {
    public:
        ShaderStage stage{};
        MTL::Function* function = nullptr;
        ~MetalShader() override;
    };

    // Planned (C.2 / C.7): MTL::Buffer* buffer; bool dynamic;
    //                      std::vector<std::byte> cpuCopy (dynamic CBs, sent with setBytes);
    //                      append counter buffer (H).
    class MetalBuffer : public GpuBuffer {
    public:
        MTL::Buffer* buffer{};
        std::vector<std::byte> cpuCopy {}; //for dynamic buffers
        bool dynamic{};
        void Update(const void* buf, size_t cnt) override
        {
            if (dynamic)
            {
                cpuCopy.resize(cnt); // or just check that cnt == cpuCopy.size()?
                memcpy(cpuCopy.data(), buf, cnt);
            }
        }     // C.7
        void Readback(void*, size_t) override {}         // I: commit + waitUntilCompleted + memcpy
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

    // Planned (C.2): MTL::Texture* texture. A render/depth target and its sampleable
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
        MTL::Texture* texture = nullptr;   // scene depth: step 3; shadow cascades: phase F
        bool  hasPendingClear = false;
        float clearDepth      = 1.f;
    };

    class MetalSampler : public GpuSampler {
    public:
        // Shared, owned by the device's sampler cache
        MTL::SamplerState* sampler = nullptr;
    };

}
