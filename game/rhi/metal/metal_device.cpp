//
// Metal backend — GraphicsDevice implementation
//
#include "metal_device.hpp"
#include "metal_translate.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <iostream>
#include <sstream>

namespace val_cg::rhi::metal {

    MetalDevice::MetalDevice(CA::MetalLayer* layer, int width, int height)
        : width(width), height(height), layer(layer) {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();

        device = MTL::CreateSystemDefaultDevice();

        if (!device)
        {
            pool->release();
            throw std::runtime_error("failed to create graphics device");
        }
        std::cout << "created macos graphics device with arch: " << device->architecture()->name()->utf8String()
        << "\n and name: " << device->name()->utf8String() << std::endl;
        std::cout << "raytracing support: " << device->supportsRaytracing() << std::endl;

        queue = device->newCommandQueue();

        layer->setDevice(device);
        layer->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        layer->setDrawableSize(CGSize(width, height));
        layer->setDisplaySyncEnabled(true);
        layer->setFramebufferOnly(true);

        commandList = std::make_unique<MetalCommandList>(queue, layer, &backbuffer);

        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatDepth32Float, width, height, false);
        td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
        td->setStorageMode(MTL::StorageModePrivate);

        auto depthTex = device->newTexture(td);
        if (!depthTex)
        {
            pool->release();
            throw std::runtime_error("failed to create depth texture");
        }
        depthTexture.texture = depthTex;
        depthTarget.texture = depthTex;

        pool->release();
    }

    MetalDevice::~MetalDevice() {
        if (queue) queue->release();
        if (depthTexture.texture) depthTexture.texture->release();
        for (auto& lib : libraryCache)
        {
            if (lib.second) lib.second->release();
        }
        for (auto& [key, state] : pipelineStateCache) state->release();
        for (auto& [desc, state] : depthStencilCache) state->release();
        if (device) device->release();
    }

    // out of line to keep forward decls in metal_resources.hpp
    MetalBuffer::~MetalBuffer() {
        if (buffer) buffer->release();
    }
    MetalShader::~MetalShader()
    {
        if (function) function->release();
    }

    GpuBuffer* MetalDevice::CreateBuffer(const BufferDesc& desc, const void* data) {
        auto buf = Own<MetalBuffer>(buffers);
        if (desc.byteWidth == 0) return buf;

        if (desc.dynamic)
        {
            //we copy it into command, no need for a separate actual buffer
            buf->dynamic = true;
            buf->cpuCopy.resize(desc.byteWidth);
            if (data) memcpy(buf->cpuCopy.data(), data, desc.byteWidth);
        }
        else
        {
            if (data)
            {
                buf->buffer = device->newBuffer(data, desc.byteWidth, MTL::ResourceStorageModeShared);
            }
            else
                buf->buffer = device->newBuffer(desc.byteWidth, MTL::ResourceStorageModeShared);
        }
        return buf;                    // C.2 / C.7
    }

    GpuShader* MetalDevice::CreateShader(const char* path, const char* func, ShaderStage stage) {
        if (shaderCache.contains({path,func,stage}))
        {
            return shaderCache[{path,func,stage}];
        }

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        auto shader = Own<MetalShader>(shaders);            // C.3 (+ library-per-file cache)
        std::filesystem::path p(path);
        p = p.parent_path()/"metal"/ p.stem();
        p.replace_extension("metal");
        std::cout << "Creating shader from path: "  << p.string() << std::endl;

        if (!libraryCache.contains({p.string()}))
        {
            NS::Error* err = nullptr;

            //this is for precompiled .metallib lol
            //auto lib = device->newLibrary(NS::String::string(p.c_str(),NS::UTF8StringEncoding), &err);

            std::ifstream file(p);
            if (!file.is_open())
            {
                pool->release();
                throw std::runtime_error("failed to open file " + p.string());
            }
            std::stringstream res{};
            res << file.rdbuf();
            auto nsstr = NS::String::string(res.str().c_str(), NS::UTF8StringEncoding);
            auto* lib = device->newLibrary(nsstr, nullptr, &err);

            if (!lib)
            {
                std::string error = err->localizedDescription()->utf8String();
                pool->release();
                throw std::runtime_error("Failed to compile lib, error: " + error);
            }
            libraryCache[{p.string()}] = lib;
        }

        shader->function = libraryCache[p.string()]->newFunction(NS::String::string(func, NS::UTF8StringEncoding));
        if (!shader->function)
        {
            pool->release();
            throw std::runtime_error("Failed to compile shader func " + std::string(func));
        }
        shader->stage = stage;
        shaderCache[{path,func,stage}] = shader;
        pool->release();
        return shader;
    }

    // ---------------------------------------------------------------- pipelines

    // Plumbing: the PipelineDesc fields Metal bakes into a RenderPipelineState, in a form
    // that can be compared (see RenderPipelineKey in metal_device.hpp for what's in/out and why).
    MetalDevice::RenderPipelineKey MetalDevice::MakePipelineKey(const PipelineDesc& desc) {
        RenderPipelineKey key;
        key.vs = desc.vs;
        key.ps = desc.ps;

        // Resolve APPEND offsets. D3D11 did this itself (D3D11_APPEND_ALIGNED_ELEMENT);
        // Metal's vertex descriptor needs a concrete byte offset per attribute.
        unsigned running = 0;
        for (const VertexAttribute& a : desc.layout.attributes) {
            const unsigned offset = (a.offset == VertexAttribute::APPEND) ? running : a.offset;
            key.attributes.emplace_back(a.format, offset);
            running = std::max(running, offset + ByteSize(a.format));
        }
        // Stride = end of the furthest attribute. D3D11 got it at bind time
        // (IASetVertexBuffers); Metal bakes it into the pipeline's vertex fetch.
        key.stride = running;

        key.numColorTargets = desc.numColorTargets;
        for (int i = 0; i < desc.numColorTargets; i++) key.colorFormats[i] = desc.colorFormats[i];
        // Unused slots stay default-initialised so two keys with the same targets compare equal.
        key.depthFormat = desc.depthFormat;
        key.blend       = desc.blend;
        return key;
    }

    MTL::RenderPipelineState* MetalDevice::GetPipelineState(const RenderPipelineKey& key) {
        for (auto& [k, state] : pipelineStateCache)
            if (k == key) return state;
        MTL::RenderPipelineState* state = BuildPipelineState(key);
        if (state) pipelineStateCache.emplace_back(key, state);   // failures aren't cached
        return state;
    }

    MTL::DepthStencilState* MetalDevice::GetDepthStencilState(const DepthStencilDesc& desc) {
        for (auto& [d, state] : depthStencilCache)
            if (d == desc) return state;
        MTL::DepthStencilState* state = BuildDepthStencilState(desc);
        if (state) depthStencilCache.emplace_back(desc, state);
        return state;
    }

    MTL::RenderPipelineState* MetalDevice::BuildPipelineState(const RenderPipelineKey& key) {
        auto* vs = static_cast<const MetalShader*>(key.vs);
        auto* ps = static_cast<const MetalShader*>(key.ps);
        // No vertex function = nothing to run (shader file missing): report "can't build".
        if (!vs || !vs->function) return nullptr;

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        auto* rpd = MTL::RenderPipelineDescriptor::alloc()->init();

        rpd->setVertexFunction(vs->function);
        if (ps && ps->function) rpd->setFragmentFunction(ps->function);
        if (!key.attributes.empty())
        {
            auto* vd = MTL::VertexDescriptor::vertexDescriptor();
            for (int i = 0; i < key.attributes.size(); i++)
            {
                //[[attribute(i)]] in shader
                vd->attributes()->object(i)->setFormat(ToMTL(key.attributes[i].first));
                vd->attributes()->object(i)->setOffset(key.attributes[i].second);
                vd->attributes()->object(i)->setBufferIndex(VERTEX_BUFFER_INDEX);
            }
            vd->layouts()->object(VERTEX_BUFFER_INDEX)->setStride(key.stride);
            rpd->setVertexDescriptor(vd);
        }

        for (int i = 0; i < key.numColorTargets; i++)
        {
            auto *ca = rpd->colorAttachments()->object(i);
            ca->setPixelFormat(ToMTL(key.colorFormats[i]));
            if (key.blend.enable)
            {
                ca->setBlendingEnabled(true);
                ca->setSourceRGBBlendFactor(ToMTL(key.blend.srcColor));
                ca->setSourceAlphaBlendFactor(ToMTL(key.blend.srcAlpha));
                ca->setDestinationRGBBlendFactor(ToMTL(key.blend.dstColor));
                ca->setDestinationAlphaBlendFactor(ToMTL(key.blend.dstAlpha));
                ca->setRgbBlendOperation(ToMTL(key.blend.opColor));
                ca->setAlphaBlendOperation(ToMTL(key.blend.opAlpha));
            }
        }

        rpd->setDepthAttachmentPixelFormat(ToMTL(key.depthFormat));

        NS::Error* err = nullptr;
        MTL::RenderPipelineState* state = device->newRenderPipelineState(rpd, &err);
        if (!state)
        {
            std::string errStr = err->localizedDescription()->utf8String();
            std::cerr << "BuildPipelineState error: " << errStr << std::endl;
        }

        rpd->release();
        pool->release();
        return state;
    }

    MTL::DepthStencilState* MetalDevice::BuildDepthStencilState(const DepthStencilDesc& desc) {
        auto* dsd = MTL::DepthStencilDescriptor::alloc()->init();
        // if we have no compare function we use the always passing one
        dsd->setDepthCompareFunction(desc.depthTest ? ToMTL(desc.func) : MTL::CompareFunctionAlways);
        dsd->setDepthWriteEnabled(desc.depthWrite);
        auto* state = device->newDepthStencilState(dsd);
        dsd->release();
        return state;
    }

    GpuPipeline* MetalDevice::CreatePipeline(const PipelineDesc& desc) {
        auto* pipe = Own<MetalPipeline>(pipelines);

        const RenderPipelineKey key = MakePipelineKey(desc);
        pipe->pso    = GetPipelineState(key);
        pipe->dss    = GetDepthStencilState(desc.depth);
        pipe->stride = key.stride;

        // Encoder/draw state: just saved, applied by the command list at bind time.
        pipe->cull                 = desc.raster.cull;
        pipe->fill                 = desc.raster.fill;
        pipe->depthClip            = desc.raster.depthClip;
        pipe->depthBias            = desc.raster.depthBias;
        pipe->slopeScaledDepthBias = desc.raster.slopeScaledDepthBias;
        pipe->topology             = desc.topology;
        return pipe;
    }

    GpuSampler* MetalDevice::CreateSampler(const SamplerDesc&) {
        return Own<MetalSampler>(samplers);                  // E (+ sampler cache)
    }

    GpuTexture* MetalDevice::CreateTexture(const TextureDesc&) {
        return Own<MetalTexture>(textures);                  // E
    }

    GpuTexture* MetalDevice::CreateTextureFromFile(const char*) {
        return Own<MetalTexture>(textures);                  // E, needs the B.3 image loader
    }

    GpuRenderTarget* MetalDevice::CreateRenderTarget(const TextureDesc&, GpuTexture** outTexture) {
        if (outTexture) *outTexture = Own<MetalTexture>(textures);   // G: same MTL::Texture as the RT
        return Own<MetalRenderTarget>(renderTargets);
    }

    GpuDepthTarget* MetalDevice::CreateDepthTarget(const TextureDesc&, GpuTexture** outTexture) {
        if (outTexture) *outTexture = Own<MetalTexture>(textures);   // F: same MTL::Texture as the DT
        return Own<MetalDepthTarget>(depthTargets);
    }

    void MetalDevice::Present() {
        commandList->EndFrame();
    }

}

// The backend-selection seam. Declared in graphics_device.hpp as val_cg::rhi::
// CreateGraphicsDevice — must be defined in that namespace (not rhi::metal).
namespace val_cg::rhi {
    std::unique_ptr<GraphicsDevice> CreateGraphicsDevice(void* nativeWindowHandle,
                                                         int width, int height) {
        return std::make_unique<metal::MetalDevice>(
            static_cast<CA::MetalLayer*>(nativeWindowHandle), width, height);
    }
}
