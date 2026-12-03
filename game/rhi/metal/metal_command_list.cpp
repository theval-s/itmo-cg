//
// Metal backend — CommandList implementation (STUBS).
//
#include "metal_command_list.hpp"

namespace val_cg::rhi::metal {

    void MetalCommandList::SetRenderTargets(GpuRenderTarget* const*, int, GpuDepthTarget*) {}
    void MetalCommandList::ClearRenderTarget(GpuRenderTarget*, const float[4]) {}
    void MetalCommandList::ClearDepth(GpuDepthTarget*, float) {}
    void MetalCommandList::SetViewport(float, float, float, float) {}

    void MetalCommandList::SetPipeline(GpuPipeline*) {}
    void MetalCommandList::SetVertexBuffer(GpuBuffer*, unsigned) {}
    void MetalCommandList::SetIndexBuffer(GpuBuffer*, IndexFormat) {}
    void MetalCommandList::SetConstantBuffer(ShaderStage, unsigned, GpuBuffer*) {}
    void MetalCommandList::SetTexture(ShaderStage, unsigned, GpuTexture*) {}
    void MetalCommandList::SetSampler(ShaderStage, unsigned, GpuSampler*) {}
    void MetalCommandList::SetBufferSRV(ShaderStage, unsigned, GpuBuffer*) {}

    void MetalCommandList::Draw(unsigned, unsigned) {}
    void MetalCommandList::DrawIndexed(unsigned, unsigned, int) {}
    void MetalCommandList::DrawIndexedInstancedIndirect(GpuBuffer*, unsigned) {}

    void MetalCommandList::SetComputeShader(GpuShader*) {}
    void MetalCommandList::SetComputeUAV(unsigned, GpuBuffer*, unsigned) {}
    void MetalCommandList::Dispatch(unsigned, unsigned, unsigned) {}
    void MetalCommandList::CopyStructureCount(GpuBuffer*, unsigned, GpuBuffer*) {}
    void MetalCommandList::CopyBuffer(GpuBuffer*, GpuBuffer*) {}

    void MetalCommandList::UnbindTextures(ShaderStage, unsigned, int) {}
    void MetalCommandList::UnbindComputeUAVs(unsigned, int) {}

}
