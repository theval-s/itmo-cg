//
// Metal backend — GraphicsDevice implementation
//
#include "metal_device.hpp"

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
        for (auto lib : libraryCache)
        {
            if (lib.second) lib.second->release();
        }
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

    GpuPipeline* MetalDevice::CreatePipeline(const PipelineDesc&) {
        return Own<MetalPipeline>(pipelines);                // C.4 (+ pipeline-state cache)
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
