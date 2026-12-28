//
// Metal backend — Metal 4 CommandList. Same RHI contract as MetalCommandList:
// Set* records state, the first draw/dispatch opens the encoder lazily.
//
#pragma once
#include "metal_command_list_base.hpp"
#include "metal_resources.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace NS   { class AutoreleasePool; }
namespace CA   { class MetalLayer; class MetalDrawable; }
namespace MTL  { class Device; class Buffer; class SharedEvent; class ResidencySet; class AccelerationStructure; }
namespace MTL4 { class AccelerationStructureDescriptor; class CounterHeap; class CommandQueue; class RenderPassDescriptor; class CommandAllocator; class CommandBuffer; class ArgumentTable;
                 class RenderCommandEncoder; class ComputeCommandEncoder; }

namespace val_cg::rhi::metal {

    class Metal4CommandList : public MetalCommandListBase {
    public:
        // All owned by the device and outlive the command list.
        Metal4CommandList(MTL::Device* device, MTL4::CommandQueue* queue, MTL::ResidencySet* residency,
                          CA::MetalLayer* layer, MetalRenderTarget* backbuffer);
        ~Metal4CommandList() override;

        void EndFrame() override;
        void SubmitAndWait() override;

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
        void DispatchThreads(unsigned x, unsigned y, unsigned z,
                             unsigned groupX, unsigned groupY, unsigned groupZ) override;
        void DispatchThreadsIndirect(GpuBuffer* args, unsigned argsOffset) override;
        void SetAccelerationStructure(ShaderStage stage, unsigned slot, GpuAccelerationStructure* as) override;
        void BuildTLAS(GpuAccelerationStructure* tlas, const InstanceDesc* instances, unsigned count) override;
        void BuildAccelerationStructure(MTL::AccelerationStructure* as, MTL4::AccelerationStructureDescriptor* descriptor,
                                        MTL::Buffer* scratch);   // also used by MetalDevice::CreateBLAS
        void WriteCompactedSize(MTL::AccelerationStructure* as, MTL::Buffer* size);   // 8 bytes
        void CopyAndCompact(MTL::AccelerationStructure* from, MTL::AccelerationStructure* to);
        void CopyStructureCount(GpuBuffer* dst, unsigned dstOffset, GpuBuffer* appendBuffer) override;
        void CopyBuffer(GpuBuffer* dst, GpuBuffer* src) override;

        void UnbindTextures(ShaderStage stage, unsigned slot, int count) override;
        void UnbindComputeUAVs(unsigned slot, int count) override;

        void TimeMark(const char* name) override;
        void EnablePassTimers() override { timePasses = true; }
        const std::vector<PassTime>& PassTimes() const override { return passTimes; }

    private:
        // ---- Lifecycle ----
        void BeginFrameIfNeeded();
        void EnsureRenderEncoder();
        void EnsureComputeEncoder();   // also does copies/fills: Metal 4 has no blit encoder
        // Commands in one MTL4 compute encoder run concurrently: barrier before each one but the first.
        void ComputeBarrierIfNeeded();
        bool computeHasWork = false;
        bool PrepareDispatch();   // encoder, bindings, barrier; false if no shader is set
        void EndEncoder();
        void FlushPendingClears();
        // Commit the open command buffer and signal frameEvent with the next value.
        void Commit();

        // VAL_CAPTURE_FRAME=N (+ MTL_CAPTURE_ENABLED=1)
        void BeginCaptureIfRequested();
        void EndCaptureIfActive();
        int  frameIndex   = 0;
        int  captureFrame = -1;
        bool capturing    = false;

        // VAL_SCREENSHOT=file.tga saves frame VAL_SCREENSHOT_FRAME (default 60).
        void SaveScreenshotIfRequested();
        const char* screenshotPath  = nullptr;
        int         screenshotFrame = 60;

        static constexpr int MAX_FRAMES_IN_FLIGHT = 3;

        // ---- GPU timers ----
        // VAL_TIMERS=1 times and prints every pass, VAL_TIMERS=0 prints only the frame total.
        static constexpr unsigned MAX_TIME_MARKS = 64;
        void WriteTimestamp(const char* name);
        void ReadTimestamps();   // of the frame that used this slot before
        bool timePasses = false;
        bool printTimes = false;
        MTL4::CounterHeap*       timeHeaps[MAX_FRAMES_IN_FLIGHT] = {};
        std::vector<const char*> timeNames[MAX_FRAMES_IN_FLIGHT];        // one per timestamp
        std::vector<PassTime>    passTimes;           // newest finished frame
        std::vector<PassTime>    timeSums;            // since the last print
        int                      summedFrames = 0;

        // ---- Owned by the device ----
        MTL::Device*        device     = nullptr;
        MTL4::CommandQueue* queue      = nullptr;
        MTL::ResidencySet*  residency  = nullptr;
        CA::MetalLayer*     layer      = nullptr;
        MetalRenderTarget*  backbuffer = nullptr;

        // ---- Frames in flight: slot = frameIndex % MAX_FRAMES_IN_FLIGHT ----
        MTL4::CommandAllocator* allocators[MAX_FRAMES_IN_FLIGHT] = {};   // command memory per slot
        MTL::SharedEvent*       frameEvent = nullptr;   // GPU-signalled counter, replaces the semaphore
        uint64_t                eventValue = 0;          // last value a commit asked to signal
        uint64_t                slotDoneValue[MAX_FRAMES_IN_FLIGHT] = {};   // slot is free once event >= this
        int                     slot = 0;

        // ---- Constant ring: one Shared buffer per slot ----
        static constexpr size_t RING_SIZE      = 8u << 20;
        static constexpr size_t RING_ALIGNMENT = 256;
        MTL::Buffer* ring[MAX_FRAMES_IN_FLIGHT] = {};
        size_t       ringOffset = 0;
        // Copy into the current slot's ring, return its GPU address.
        uint64_t PushConstants(const void* data, size_t size);

        // ---- Per frame ----
        NS::AutoreleasePool*         framePool      = nullptr;
        MTL4::CommandBuffer*         cmdBuf         = nullptr;   // long-lived, re-begun every frame
        bool                         cmdBufOpen     = false;
        CA::MetalDrawable*           drawable       = nullptr;
        MTL4::RenderCommandEncoder*  renderEncoder  = nullptr;
        MTL4::ComputeCommandEncoder* computeEncoder = nullptr;

        // ---- Argument tables: one per stage, Metal snapshots them at each draw/dispatch ----
        MTL4::ArgumentTable* vertexTable   = nullptr;
        MTL4::ArgumentTable* fragmentTable = nullptr;
        MTL4::ArgumentTable* computeTable  = nullptr;
        MTL4::ArgumentTable* TableFor(ShaderStage stage) const;

        // ---- Cached state (same as the classic list) ----
        static constexpr int MAX_COLOR_TARGETS = 4;
        MetalRenderTarget* colorTargets[MAX_COLOR_TARGETS] = {};
        int                numColorTargets = 0;
        MetalDepthTarget*  depthTarget     = nullptr;
        float              viewport[4]     = {};

        MetalBuffer* vertexBuffer = nullptr;
        unsigned     vertexStride = 0;
        MetalBuffer* indexBuffer  = nullptr;
        IndexFormat  indexFormat  = IndexFormat::Uint32;

        MetalPipeline* pipeline = nullptr;
        void ApplyPipeline();

        // CBs stay cached until the draw: a dynamic CB can be updated after it's bound.
        static constexpr int MAX_CB_SLOTS = 8;
        MetalBuffer* vertexCBs  [MAX_CB_SLOTS] = {};
        MetalBuffer* fragmentCBs[MAX_CB_SLOTS] = {};
        MetalBuffer* computeCBs [MAX_CB_SLOTS] = {};
        void FlushConstantBuffers();   // render: ring-push dynamic CBs into vertex/fragment tables
        uint64_t CBAddress(MetalBuffer* cb);   // dynamic → PushConstants, static → its own buffer

        MTL4::ArgumentTable* NewArgumentTable(unsigned maxBuffers, bool attributeStrides);

        static constexpr int MAX_TEXTURE_SLOTS = 16;
        static constexpr int MAX_SAMPLER_SLOTS = 16;

        MetalShader* computeShader = nullptr;
        MetalBuffer* computeUAVs[MAX_BUFFER_RANGE] = {};
        static constexpr unsigned NO_RESET = 0xffffffffu;
        unsigned     pendingCounterReset[MAX_BUFFER_RANGE] = {
            NO_RESET, NO_RESET, NO_RESET, NO_RESET, NO_RESET, NO_RESET, NO_RESET, NO_RESET};
    };

}
