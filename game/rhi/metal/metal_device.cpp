//
// Metal backend — GraphicsDevice implementation
//
#include "metal_device.hpp"
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <iostream>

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
        if (device) device->release();
    }

    // out of line to keep forward decls in metal_resources.hpp
    MetalBuffer::~MetalBuffer() {
        if (buffer) buffer->release();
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

    GpuShader* MetalDevice::CreateShader(const char*, const char*, ShaderStage stage) {
        auto* shader = Own<MetalShader>(shaders);            // C.3 (+ library-per-file cache)
        shader->stage = stage;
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
