//
// Metal backend — CommandList implementation.
// The real design (C.5/C.6) is
// "cached state + lazily opened encoders": Set* calls only record state, the first
// draw/dispatch opens the right encoder and replays it.
//
#pragma once
#include "../command_list.hpp"
#include "metal_resources.hpp"

namespace NS  { class AutoreleasePool; }
namespace CA  { class MetalLayer; class MetalDrawable; }
namespace MTL { class CommandQueue; class CommandBuffer; class RenderCommandEncoder; }

namespace val_cg::rhi::metal {

    class MetalCommandList : public CommandList {
    public:
        // All three are owned by the device and outlive the command list.
        MetalCommandList(MTL::CommandQueue* queue, CA::MetalLayer* layer, MetalRenderTarget* backbuffer);

        // Called by MetalDevice::Present: flush pending clears, end the open encoder,
        // present the drawable, commit, drain the frame's autorelease pool.
        void EndFrame();

        // ---- Targets / clears (C.5) ----
        void SetRenderTargets(GpuRenderTarget* const* targets, int count, GpuDepthTarget* depth) override;
        void ClearRenderTarget(GpuRenderTarget* target, const float rgba[4]) override;
        void ClearDepth(GpuDepthTarget* depth, float value) override;
        void SetViewport(float x, float y, float width, float height) override;

        // ---- Pipeline + bindings (C.4 / C.6) ----
        void SetPipeline(GpuPipeline* pipeline) override;
        void SetVertexBuffer(GpuBuffer* vb, unsigned stride) override;
        void SetIndexBuffer(GpuBuffer* ib, IndexFormat format) override;
        void SetConstantBuffer(ShaderStage stage, unsigned slot, GpuBuffer* cb) override;
        void SetTexture(ShaderStage stage, unsigned slot, GpuTexture* tex) override;
        void SetSampler(ShaderStage stage, unsigned slot, GpuSampler* samp) override;
        void SetBufferSRV(ShaderStage stage, unsigned slot, GpuBuffer* buf) override;

        // ---- Draws (C / D / H) ----
        void Draw(unsigned vertexCount, unsigned startVertex) override;
        void DrawIndexed(unsigned indexCount, unsigned startIndex, int baseVertex) override;
        void DrawIndexedInstancedIndirect(GpuBuffer* args, unsigned argsOffset) override;

        // ---- Compute (H / I) ----
        void SetComputeShader(GpuShader* cs) override;
        void SetComputeUAV(unsigned slot, GpuBuffer* buf, unsigned initialCount) override;
        void Dispatch(unsigned groupsX, unsigned groupsY, unsigned groupsZ) override;
        void CopyStructureCount(GpuBuffer* dst, unsigned dstOffset, GpuBuffer* appendBuffer) override;
        void CopyBuffer(GpuBuffer* dst, GpuBuffer* src) override;

        // D3D11 hazard workarounds; stay no-ops on Metal (classic Metal tracks hazards).
        void UnbindTextures(ShaderStage stage, unsigned slot, int count) override;
        void UnbindComputeUAVs(unsigned slot, int count) override;

    private:
        // ---- Lifecycle helpers (step 2) ----
        // Lazily starts the frame at the first command that needs the GPU: autorelease pool,
        // command buffer, drawable (→ backbuffer->texture). No-op if the frame already started.
        void BeginFrameIfNeeded();
        // Opens a render encoder on the bound targets if none is open (load = Clear for
        // targets with a pending clear, else Load), then replays cached state (viewport now;
        // pipeline + bindings later).
        void EnsureRenderEncoder();
        // endEncoding() on the open encoder, if any.
        void EndEncoder();
        // Bound targets with a pending clear but no draw yet still have to be cleared:
        // open + immediately end an encoder for them. Called before targets change and at EndFrame.
        void FlushPendingClears();

        // ---- Owned by the device ----
        MTL::CommandQueue* queue      = nullptr;
        CA::MetalLayer*    layer      = nullptr;
        MetalRenderTarget* backbuffer = nullptr;

        // ---- Per frame: valid between BeginFrameIfNeeded and EndFrame, all autoreleased ----
        NS::AutoreleasePool*       framePool     = nullptr;  // this one is alloc'ed: +1, release() in EndFrame
        MTL::CommandBuffer*        cmdBuf        = nullptr;
        CA::MetalDrawable*         drawable      = nullptr;
        MTL::RenderCommandEncoder* renderEncoder = nullptr;  // non-null = a render pass is open

        // ---- Cached state (what D3D11 keeps inside the context for us) ----
        static constexpr int MAX_COLOR_TARGETS = 4;
        MetalRenderTarget* colorTargets[MAX_COLOR_TARGETS] = {};
        int                numColorTargets = 0;
        MetalDepthTarget*  depthTarget     = nullptr;
        float              viewport[4]     = {};     // x, y, width, height; depth range is always 0..1

        // ---- Geometry ----

        MetalBuffer* vertexBuffer = nullptr;
        unsigned     vertexStride = 0;      // Metal takes stride from the pipelines vertex
                                            // descriptor, kept only to cross-check it there
        MetalBuffer* indexBuffer  = nullptr;   // no bind call in Metal, we pass an argument to drawIndexedPrimitives
        IndexFormat  indexFormat  = IndexFormat::Uint32;

        // ---- Pipeline ----
        MetalPipeline* pipeline = nullptr;
        bool           strideWarned = false;   // print the stride mismatch only once

        // Push PSO + encoder state onto the open encoder
        void ApplyPipeline();

        // ---- Constant buffers ----
        // Vertex and fragment have SEPARATE tables in Metal, so one cb bound to both
        // stages is just two entries.
        static constexpr int MAX_CB_SLOTS = 8;
        MetalBuffer* vertexCBs  [MAX_CB_SLOTS] = {};
        MetalBuffer* fragmentCBs[MAX_CB_SLOTS] = {};

        // Called before every draw, we pass dynamic cbs as setVertexBytes or setFragmentBytes at draw time
        void FlushConstantBuffers();

        // ---- Textures and samplers ----
        // RHI SetTexture(stage, n) → [[texture(n)]], SetSampler(stage, n) → [[sampler(n)]].
        // Buffers, textures and samplers are THREE separate tables per stage in Metal
        static constexpr int MAX_TEXTURE_SLOTS = 16;
        static constexpr int MAX_SAMPLER_SLOTS = 16;
        MetalTexture* vertexTextures  [MAX_TEXTURE_SLOTS] = {};
        MetalTexture* fragmentTextures[MAX_TEXTURE_SLOTS] = {};
        MetalSampler* vertexSamplers  [MAX_SAMPLER_SLOTS] = {};
        MetalSampler* fragmentSamplers[MAX_SAMPLER_SLOTS] = {};

        // Called before every draw
        void FlushTexturesAndSamplers();
    };

}
