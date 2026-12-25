//
// Metal backend — GraphicsDevice implementation.
//
#pragma once
#include <filesystem>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <unordered_map>
#include <vector>
#include "../graphics_device.hpp"
#include "metal_resources.hpp"
#include "metal_command_list.hpp"
#include "metal4_command_list.hpp"

// forward decls
namespace CA  { class MetalLayer; }
namespace MTL { class Device; class CommandQueue; class Library; class RenderPipelineState; class DepthStencilState; class SamplerState; class Texture; class ResidencySet; class Allocation; }
namespace MTL4 { class CommandQueue; }

namespace val_cg::rhi::metal {

    class MetalDevice : public GraphicsDevice {
    public:
        // `layer` is the display's CA::MetalLayer (Display::NativeHandle on macOS); non-owning.
        MetalDevice(CA::MetalLayer* layer, int width, int height);
        ~MetalDevice() override;   // releases the +1 references below

        GpuBuffer*   CreateBuffer(const BufferDesc& desc, const void* initialData) override;
        GpuShader*   CreateShader(const char* path, const char* entry, ShaderStage stage) override;
        GpuPipeline* CreatePipeline(const PipelineDesc& desc) override;
        GpuSampler*  CreateSampler(const SamplerDesc& desc) override;
        GpuTexture*  CreateTexture(const TextureDesc& desc) override;
        GpuTexture*  CreateTextureFromFile(const char* path) override;
        GpuRenderTarget* CreateRenderTarget(const TextureDesc& desc, GpuTexture** outTexture) override;
        GpuDepthTarget*  CreateDepthTarget(const TextureDesc& desc, GpuTexture** outTexture) override;

        GpuAccelerationStructure* CreateBLAS(const GeometryDesc& desc) override;
        GpuAccelerationStructure* CreateTLAS(unsigned maxInstances) override;

        GpuRenderTarget* GetBackbuffer()   override { return &backbuffer; }
        GpuDepthTarget*  GetDepthBuffer()  override { return &depthTarget; }
        GpuTexture*      GetDepthTexture() override { return &depthTexture; }
        void             Present()         override;

        CommandList* GetCommandList() override { return commandList.get(); }

        size_t AllocatedBytes() const override;

        int Width()  const override { return width; }
        int Height() const override { return height; }

    private:
        int width  = 0;
        int height = 0;

        CA::MetalLayer* layer = nullptr;  // owned by the display

        // C.1 — created once in the constructor, live as long as the device. Both come from
        // `new*`/`Create*` calls, so we own a +1 reference and release() them in the dtor.
        MTL::Device*       device = nullptr;  // the GPU (≈ ID3D11Device)
        MTL::CommandQueue* queue  = nullptr;  // classic only

        // ---- Metal 4 (VAL_METAL4=1) ----
        bool                metal4    = false;
        MTL4::CommandQueue* queue4    = nullptr;
        MTL::ResidencySet*  residency = nullptr;  // every buffer/texture we create, attached to queue4
        // Add to the residency set and commit it; no-op in classic mode.
        void MakeResident(const MTL::Allocation* allocation);

        MetalRenderTarget backbuffer;
        MetalDepthTarget  depthTarget;    // Depth32Float scene depth...
        MetalTexture      depthTexture;   // ...and the same texture, sampleable

        std::unique_ptr<MetalCommandListBase> commandList;

        // Lifetime ownership of every created resource (same scheme as the D3D11 device).
        std::vector<std::unique_ptr<GpuBuffer>>       buffers;
        std::vector<std::unique_ptr<GpuShader>>       shaders;
        std::vector<std::unique_ptr<GpuPipeline>>     pipelines;
        std::vector<std::unique_ptr<GpuTexture>>      textures;
        std::vector<std::unique_ptr<GpuRenderTarget>> renderTargets;
        std::vector<std::unique_ptr<GpuDepthTarget>>  depthTargets;
        std::vector<std::unique_ptr<GpuSampler>>      samplers;
        std::vector<std::unique_ptr<GpuAccelerationStructure>> accelerationStructures;

        // ---- Shader caches ----
        //
        //   key   : the .metal path
        //   value : MTL::Library*, needs releasing
        std::unordered_map<std::string, MTL::Library*> libraryCache;
        // For precompiled .metallib shaders. Falls back to .metal if .metallib is old
        MTL::Library* LoadLibrary(const std::filesystem::path& source);
        // Shader cache — the RHI promises "identical requests return the same object".
        //   key   : (original path as the engine passed it, entry point name, stage)
        //   value : MetalShader*, non-owning
        // todo: look into how to optimize this? into a hashmap or smth, do we really need all three as key?
        // but we do need the path and name as keys
        std::map<std::tuple<std::string, std::string, ShaderStage>, MetalShader*> shaderCache;

        // ---- Pipeline caches ----
        // Building a MTL::RenderPipelineState is the expensive step so we should cache
        //
        // Render pipeline state cache.
        //   key   : RenderPipelineKey - EXACTLY the PipelineDesc fields that go into a RenderPipelineState
        //             vs, ps            shaders are deduplicated by CreateShader
        //             attributes        (format, resolved byte offset) per attribute, in order;
        //                               semantic names are NOT in it (Metal matches by index)
        //             colorFormats[0..numColorTargets), numColorTargets, depthFormat
        //             blend             blending is per-attachment pipeline state in Metal
        //           NOT in the key: raster (cull/fill/bias/clip), depth-stencil, topology —
        //           those are encoder/draw state in Metal (see MetalPipeline), so two
        //           pipelines differing only there share one RenderPipelineState.
        //   value : MTL::RenderPipelineState*
        //   lookup: linear search with operator==
        struct RenderPipelineKey {
            const GpuShader* vs = nullptr;
            const GpuShader* ps = nullptr;
            std::vector<std::pair<VertexFormat, unsigned>> attributes;   // (format, offset)
            std::array<TextureFormat, PipelineDesc::MAX_COLOR_TARGETS> colorFormats{};
            int numColorTargets = 0;
            TextureFormat depthFormat = TextureFormat::None;
            BlendDesc blend;

            bool operator==(const RenderPipelineKey&) const = default;
        };
        std::vector<std::pair<RenderPipelineKey, MTL::RenderPipelineState*>> pipelineStateCache;

        // Depth-stencil state cache.
        //   key   : DepthStencilDesc
        //   value : MTL::DepthStencilState*
        std::vector<std::pair<DepthStencilDesc, MTL::DepthStencilState*>> depthStencilCache;

        // ---- Textures and samplers ----
        //
        // To avoid double/early releasing if textures are used as rendertarget and etc.
        // todo: refcounting?
        std::vector<MTL::Texture*> ownedTextures;

        // Sampler cache.
        //   key   : SamplerDesc
        //   value : MTL::SamplerState*, released in ~MetalDevice.
        std::vector<std::pair<SamplerDesc, MTL::SamplerState*>> samplerCache;
        MTL::SamplerState* GetSamplerState(const SamplerDesc& desc);
        MTL::SamplerState* BuildSamplerState(const SamplerDesc& desc);

        // ---- Pipeline helpers ----
        static RenderPipelineKey MakePipelineKey(const PipelineDesc& desc);
        MTL::RenderPipelineState* GetPipelineState(const RenderPipelineKey& key);
        MTL::DepthStencilState*   GetDepthStencilState(const DepthStencilDesc& desc);
        MTL::RenderPipelineState* BuildPipelineState(const RenderPipelineKey& key);
        MTL::DepthStencilState*   BuildDepthStencilState(const DepthStencilDesc& desc);

        // Store a new resource, return the non-owning pointer handed to components.
        template <class T, class Base>
        T* Own(std::vector<std::unique_ptr<Base>>& list) {
            auto obj = std::make_unique<T>();
            T* raw = obj.get();
            list.push_back(std::move(obj));
            return raw;
        }
    };
}
