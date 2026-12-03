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
        : width(width), height(height), layer(layer),
          commandList(std::make_unique<MetalCommandList>()) {
        device = MTL::CreateSystemDefaultDevice();

        if (!device)
        {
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
        // depth later on
    }

    MetalDevice::~MetalDevice() {
        if (queue) queue->release();
        if (device) device->release();
    }

    GpuBuffer* MetalDevice::CreateBuffer(const BufferDesc&, const void*) {
        return Own<MetalBuffer>(buffers);
    }

    GpuShader* MetalDevice::CreateShader(const char*, const char*, ShaderStage stage) {
        auto* shader = Own<MetalShader>(shaders);            // + library-per-file cache
        shader->stage = stage;
        return shader;
    }

    GpuPipeline* MetalDevice::CreatePipeline(const PipelineDesc&) {
        return Own<MetalPipeline>(pipelines);                // + pipeline-state cache
    }

    GpuSampler* MetalDevice::CreateSampler(const SamplerDesc&) {
        return Own<MetalSampler>(samplers);                  // + sampler cache
    }

    GpuTexture* MetalDevice::CreateTexture(const TextureDesc&) {
        return Own<MetalTexture>(textures);
    }

    GpuTexture* MetalDevice::CreateTextureFromFile(const char*) {
        return Own<MetalTexture>(textures);                  // needs an image loader
    }

    GpuRenderTarget* MetalDevice::CreateRenderTarget(const TextureDesc&, GpuTexture** outTexture) {
        if (outTexture) *outTexture = Own<MetalTexture>(textures);   // same MTL::Texture as the RT
        return Own<MetalRenderTarget>(renderTargets);
    }

    GpuDepthTarget* MetalDevice::CreateDepthTarget(const TextureDesc&, GpuTexture** outTexture) {
        if (outTexture) *outTexture = Own<MetalTexture>(textures);   // same MTL::Texture as the DT
        return Own<MetalDepthTarget>(depthTargets);
    }

    void MetalDevice::Present() {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();

        auto* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* drawable = layer->nextDrawable();
        auto* cmdBuf = queue->commandBuffer();

        auto* main = rpd->colorAttachments()->object(0);
        main->setTexture(drawable->texture());
        main->setLoadAction(MTL::LoadActionClear);
        main->setStoreAction(MTL::StoreAction::StoreActionStore);
        main->setClearColor(MTL::ClearColor(0.5,1,0.5,1));

        auto* enc = cmdBuf->renderCommandEncoder(rpd);
        enc->endEncoding();

        cmdBuf->presentDrawable(drawable);
        cmdBuf->commit();

        pool->release();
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
