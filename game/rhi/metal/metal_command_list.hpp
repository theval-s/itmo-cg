//
// Metal backend — CommandList implementation.
//
// Stubs, not done yet
// "cached state + lazily opened encoders": Set* calls only record state, the first
// draw/dispatch opens the right encoder and replays it.
//
#pragma once
#include "../command_list.hpp"

namespace val_cg::rhi::metal {

    class MetalCommandList : public CommandList {
    public:
        // ---- Targets / clears ----
        void SetRenderTargets(GpuRenderTarget* const* targets, int count, GpuDepthTarget* depth) override;
        void ClearRenderTarget(GpuRenderTarget* target, const float rgba[4]) override;
        void ClearDepth(GpuDepthTarget* depth, float value) override;
        void SetViewport(float x, float y, float width, float height) override;

        // ---- Pipeline + bindings ----
        void SetPipeline(GpuPipeline* pipeline) override;
        void SetVertexBuffer(GpuBuffer* vb, unsigned stride) override;
        void SetIndexBuffer(GpuBuffer* ib, IndexFormat format) override;
        void SetConstantBuffer(ShaderStage stage, unsigned slot, GpuBuffer* cb) override;
        void SetTexture(ShaderStage stage, unsigned slot, GpuTexture* tex) override;
        void SetSampler(ShaderStage stage, unsigned slot, GpuSampler* samp) override;
        void SetBufferSRV(ShaderStage stage, unsigned slot, GpuBuffer* buf) override;

        // ---- Draws ----
        void Draw(unsigned vertexCount, unsigned startVertex) override;
        void DrawIndexed(unsigned indexCount, unsigned startIndex, int baseVertex) override;
        void DrawIndexedInstancedIndirect(GpuBuffer* args, unsigned argsOffset) override;

        // ---- Compute ----
        void SetComputeShader(GpuShader* cs) override;
        void SetComputeUAV(unsigned slot, GpuBuffer* buf, unsigned initialCount) override;
        void Dispatch(unsigned groupsX, unsigned groupsY, unsigned groupsZ) override;
        void CopyStructureCount(GpuBuffer* dst, unsigned dstOffset, GpuBuffer* appendBuffer) override;
        void CopyBuffer(GpuBuffer* dst, GpuBuffer* src) override;

        // D3D11 hazard workarounds; stay no-ops on Metal (classic Metal tracks hazards).
        void UnbindTextures(ShaderStage stage, unsigned slot, int count) override;
        void UnbindComputeUAVs(unsigned slot, int count) override;
    };

}
