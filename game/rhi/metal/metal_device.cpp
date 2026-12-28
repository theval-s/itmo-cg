//
// Metal backend — GraphicsDevice implementation
//
#include "metal_device.hpp"
#include "metal_translate.hpp"
#include "utils/image_loader.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <Metal/MTL4AccelerationStructure.hpp>   // missing from Metal.hpp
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

        metal4 = std::getenv("VAL_METAL4") != nullptr;
        if (metal4 && !device->supportsFamily(MTL::GPUFamilyMetal4))
        {
            pool->release();
            throw std::runtime_error("VAL_METAL4 set but the GPU doesn't support Metal 4");
        }

        layer->setDevice(device);
        layer->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        layer->setDrawableSize(CGSize(width, height));
        // VAL_VSYNC=0: with vsync on the GPU lowers its clock and every timing gets longer
        const char* vsync = std::getenv("VAL_VSYNC");
        layer->setDisplaySyncEnabled(!vsync || std::atoi(vsync) != 0);
        layer->setFramebufferOnly(true);

        if (metal4)
        {
            queue4 = device->newMTL4CommandQueue();

            auto* rsd = MTL::ResidencySetDescriptor::alloc()->init();
            NS::Error* err = nullptr;
            residency = device->newResidencySet(rsd, &err);
            if (!residency)
            {
                std::string error = err->localizedDescription()->utf8String();
                pool->release();
                throw std::runtime_error("Failed to create residency set, error: " + error);
            }
            queue4->addResidencySet(residency);
            queue4->addResidencySet(layer->residencySet());
            commandList = std::make_unique<Metal4CommandList>(device, queue4, residency, layer, &backbuffer);
        }
        else
        {
            queue = device->newCommandQueue();
            commandList = std::make_unique<MetalCommandList>(queue, layer, &backbuffer);
        }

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
        MakeResident(depthTex);
        depthTexture.texture = depthTex;
        depthTarget.texture = depthTex;

        pool->release();
    }

    MetalDevice::~MetalDevice() {
        commandList.reset();   // waits for in-flight frames before anything below is released
        if (metal4)
        {
            queue4->release();
            residency->release();
        }
        else if (queue) queue->release();

        if (depthTexture.texture) depthTexture.texture->release();
        for (auto& lib : libraryCache)
        {
            if (lib.second) lib.second->release();
        }
        for (auto& [key, state] : pipelineStateCache) state->release();
        for (auto& [desc, state] : depthStencilCache) state->release();
        for (auto& [desc, state] : samplerCache)      state->release();
        for (MTL::Texture* tex : ownedTextures)       tex->release();
        if (device) device->release();
    }

    void MetalDevice::MakeResident(const MTL::Allocation* allocation) {
        if (!residency || !allocation) return;
        residency->addAllocation(allocation);
        residency->commit();   // resources are created at load time, so committing per add is fine
    }

    // out of line to keep forward decls in metal_resources.hpp
    MetalBuffer::~MetalBuffer() {
        if (buffer) buffer->release();
        if (counter) counter->release();
    }

    // Blocks until staging buffer has been written
    void MetalBuffer::Readback(void* dst, size_t bytes) {
        if (!commandList || !buffer || bytes > buffer->length()) return;
        commandList->SubmitAndWait();
        memcpy(dst, buffer->contents(), bytes);
    }

    MetalShader::~MetalShader()
    {
        if (function) function->release();
        if (computePso) computePso->release();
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
                buf->buffer = device->newBuffer(desc.byteWidth, desc.gpuOnly ? MTL::ResourceStorageModePrivate
                                                                             : MTL::ResourceStorageModeShared);
            if (!buf->buffer) throw std::runtime_error("failed to create buffer");
        }
        if (desc.readback) buf->commandList = commandList.get();
        if (desc.append)
        {
            buf->counter = device->newBuffer(4, MTL::ResourceStorageModeShared);
        }
        MakeResident(buf->buffer);
        MakeResident(buf->counter);
        return buf;
    }

    MTL::Library* MetalDevice::LoadLibrary(const std::filesystem::path& source) {
        namespace fs = std::filesystem;
        fs::path compiled = source;
        compiled.replace_extension("metallib");

        // FORCE_SHADER_COMP=1 forces runtime compilation
        const bool forceSource = std::getenv("FORCE_SHADER_COMP") != nullptr;
        std::error_code ec;
        const bool useCompiled = !forceSource && fs::exists(compiled, ec) &&
            (!fs::exists(source, ec) || fs::last_write_time(compiled, ec) >= fs::last_write_time(source, ec));

        NS::Error* err = nullptr;
        MTL::Library* lib = nullptr;

        if (useCompiled)
        {
            lib = device->newLibrary(NS::String::string(compiled.c_str(),NS::UTF8StringEncoding), &err);
            if (!lib)
            {
                std::cerr<< "Failed to open compiled lib, error: " + std::string(err->localizedDescription()->utf8String());
            }
        }

        if (!lib)
        {
            std::ifstream file(source);
            if (!file.is_open())
                throw std::runtime_error("failed to open file " + source.string());
            std::stringstream res{};
            res << file.rdbuf();
            auto nsstr = NS::String::string(res.str().c_str(), NS::UTF8StringEncoding);
            lib = device->newLibrary(nsstr, nullptr, &err);
            if (!lib)
                throw std::runtime_error("Failed to compile " + source.string() + ": " +
                                         err->localizedDescription()->utf8String());
        }
        return lib;
    }

    GpuShader* MetalDevice::CreateShader(const char* path, const char* func, ShaderStage stage) {
        if (shaderCache.contains({path,func,stage}))
        {
            return shaderCache[{path,func,stage}];
        }

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        auto shader = Own<MetalShader>(shaders);
        std::filesystem::path p(path);
        if (p.extension() != ".metal")   // lab shaders are named by their .hlsl
        {
            p = p.parent_path()/"metal"/ p.stem();
            p.replace_extension("metal");
        }
        std::cout << "Creating shader from path: "  << p.string() << std::endl;

        if (!libraryCache.contains(p.string()))
        {
            try { libraryCache[p.string()] = LoadLibrary(p); }
            catch (...) { pool->release(); throw; }
        }

        shader->function = libraryCache[p.string()]->newFunction(NS::String::string(func, NS::UTF8StringEncoding));
        if (!shader->function)
        {
            pool->release();
            throw std::runtime_error("Failed to compile shader func " + std::string(func));
        }
        shader->stage = stage;
        if (stage == ShaderStage::Compute)
        {
            NS::Error* err = nullptr;
            shader->computePso = device->newComputePipelineState(shader->function, &err);
            if (!shader->computePso)
            {
                std::string error = err->localizedDescription()->utf8String();
                pool->release();
                throw std::runtime_error("Failed to compile lib, error: " + error);
            }
            //if shader limits the thread group size - we get the shader threads limit
            shader->threadsPerGroup = shader->computePso->maxTotalThreadsPerThreadgroup();
        }
        shaderCache[{path,func,stage}] = shader;
        pool->release();
        return shader;
    }

    // ---------------------------------------------------------------- pipelines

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
            vd->layouts()->object(VERTEX_BUFFER_INDEX)->setStride(MTL::BufferLayoutStrideDynamic);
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

        // Encoder/draw state: just saved, applied by the command list at bind time.
        pipe->cull                 = desc.raster.cull;
        pipe->fill                 = desc.raster.fill;
        pipe->depthClip            = desc.raster.depthClip;
        pipe->depthBias            = desc.raster.depthBias;
        pipe->slopeScaledDepthBias = desc.raster.slopeScaledDepthBias;
        pipe->topology             = desc.topology;
        return pipe;
    }

    // ---------------------------------------------------------------- samplers

    MTL::SamplerState* MetalDevice::GetSamplerState(const SamplerDesc& desc) {
        for (auto& [d, state] : samplerCache)
            if (d == desc) return state;
        MTL::SamplerState* state = BuildSamplerState(desc);
        if (state) samplerCache.emplace_back(desc, state);
        return state;
    }

    MTL::SamplerState* MetalDevice::BuildSamplerState(const SamplerDesc& desc) {
        auto* sd = MTL::SamplerDescriptor::alloc()->init();
        sd->setMinFilter(ToMTLMinMag(desc.filter));
        sd->setMagFilter(ToMTLMinMag(desc.filter));
        // no effect on textures without mips
        sd->setMipFilter(desc.filter == Filter::Linear ? MTL::SamplerMipFilterLinear : MTL::SamplerMipFilterNotMipmapped);
        sd->setMaxAnisotropy(desc.maxAnisotropy);
        sd->setSAddressMode(ToMTL(desc.address));
        sd->setTAddressMode(ToMTL(desc.address));
        sd->setRAddressMode(ToMTL(desc.address));
        if (desc.address == AddressMode::Border) sd->setBorderColor(ToMTLBorder(desc.borderColor));
        if (desc.filter == Filter::Comparison) sd->setCompareFunction(ToMTL(desc.compare));
        sd->setSupportArgumentBuffers(true);   // Metal 4 binds samplers by gpuResourceID

        auto* state = device->newSamplerState(sd);
        sd->release();
        return state;
    }

    GpuSampler* MetalDevice::CreateSampler(const SamplerDesc& desc) {
        auto* samp = Own<MetalSampler>(samplers);   // wrapper per call
        samp->sampler = GetSamplerState(desc);      // but metal object is shared via the cache
        return samp;
    }

    GpuTexture* MetalDevice::CreateTexture(const TextureDesc& desc) {
        auto* mtex = Own<MetalTexture>(textures);
        auto* td = MTL::TextureDescriptor::alloc()->init();
        td->setTextureType(desc.depth > 1 ? MTL::TextureType3D : MTL::TextureType2D);
        td->setPixelFormat(ToMTL(desc.format));
        td->setWidth(desc.width);
        td->setHeight(desc.height);
        td->setDepth(desc.depth);
        td->setMipmapLevelCount(desc.mipLevels);
        MTL::TextureUsage usage = MTL::TextureUsageShaderRead;
        if (desc.usage & TextureUsage::Storage) usage |= MTL::TextureUsageShaderWrite;
        td->setUsage(usage);
        td->setStorageMode(desc.initialData ? MTL::StorageModeShared : MTL::StorageModePrivate);

        auto* tex = device->newTexture(td);
        td->release();
        if (!tex) throw std::runtime_error("failed to create texture");

        auto* src = static_cast<const std::byte*>(desc.initialData);
        for (int mip = 0; src && mip < desc.mipLevels; mip++)
        {
            const int w = std::max(1, desc.width >> mip), h = std::max(1, desc.height >> mip);
            const size_t row = RowBytes(desc.format, w);
            tex->replaceRegion(MTL::Region::Make2D(0, 0, w, h), mip, src, row);
            src += row * RowCount(desc.format, h);
        }
        ownedTextures.push_back(tex);
        MakeResident(tex);
        mtex->texture = tex;
        return mtex;
    }

    // ---------------------------------------------------------------- textures

    GpuTexture* MetalDevice::CreateTextureFromFile(const char* path) {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();

        auto* mtex = Own<MetalTexture>(textures);

        const image::Image img = image::LoadRGBA8(path);
        if (img.Empty())
        {
            pool->release();
            return mtex;   // loader printed why
        }

        auto* td = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA8Unorm, img.width, img.height, false);
        td->setUsage(MTL::TextureUsageShaderRead);
        td->setStorageMode(MTL::StorageModeShared); //reading from cpu without a buffer, so Shared for now
        auto* tex = device->newTexture(td);
        if (tex) tex->replaceRegion(MTL::Region::Make2D(0,0,img.width, img.height),
                                            0, img.pixels.data(),
                                            img.width*4);

        mtex->texture = tex;
        if (tex) ownedTextures.push_back(tex); //for releasing
        MakeResident(tex);

        pool->release();
        return mtex;
    }

    GpuRenderTarget* MetalDevice::CreateRenderTarget(const TextureDesc& desc, GpuTexture** outTexture) {
        auto* rt = Own<MetalRenderTarget>(renderTargets);
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();

        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(
            ToMTL(desc.format), desc.width, desc.height, false);

        td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
        td->setStorageMode(MTL::StorageModePrivate);
        auto tex = device->newTexture(td);
        if (tex)
        {
            ownedTextures.push_back(tex);
            MakeResident(tex);
            rt->texture = tex;
            if (outTexture) {
                auto* t = Own<MetalTexture>(textures);
                t->texture = rt->texture;   // not a copy
                *outTexture = t;
            }
        }
        pool->release();
        return rt;
    }

    // D3D11 makes ONE R32_TYPELESS texture and two view of it.
    // Metal has no views here, one MTL::Texture with usage RenderTarget|ShaderRead
    // So the depth target and the sampleable GpuTexture wrap the same pointer, ownedTextures gets it once.
    GpuDepthTarget* MetalDevice::CreateDepthTarget(const TextureDesc& desc, GpuTexture** outTexture) {
        auto* dt = Own<MetalDepthTarget>(depthTargets);
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();

        MTL::TextureDescriptor* td = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatDepth32Float, desc.width, desc.height, false);
        if (desc.usage & TextureUsage::ShaderResource)
        {
            td->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
        }
        else
        {
            td->setUsage(MTL::TextureUsageRenderTarget);
        }
        td->setStorageMode(MTL::StorageModePrivate);
        auto tex = device->newTexture(td);
        if (!tex)
        {
            pool->release();
            return dt;
        }
        dt->texture = tex;
        ownedTextures.push_back(tex);
        MakeResident(tex);

        if (outTexture) {
            auto* t = Own<MetalTexture>(textures);
            t->texture = dt->texture;   // not a copy
            *outTexture = t;
        }
        pool->release();
        return dt;
    }

    // ---------------------------------------------------------------- ray tracing

    GpuAccelerationStructure* MetalDevice::CreateBLAS(const GeometryDesc& desc) {
        if (!metal4) return GraphicsDevice::CreateBLAS(desc);   // throws
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        auto range = [](GpuBuffer* b) {
            const auto* buf = static_cast<MetalBuffer*>(b)->buffer;
            return MTL4::BufferRange::Make(buf->gpuAddress(), buf->length());
        };

        auto* geometry = MTL4::AccelerationStructureTriangleGeometryDescriptor::alloc()->init();
        geometry->setVertexBuffer(range(desc.vertices));
        geometry->setVertexFormat(MTL::AttributeFormatFloat3);
        geometry->setVertexStride(desc.vertexStride);
        geometry->setIndexBuffer(range(desc.indices));
        geometry->setIndexType(MTL::IndexTypeUInt32);
        geometry->setTriangleCount(desc.triangleCount);
        geometry->setOpaque(true);
        if (desc.primitiveData)
        {
            geometry->setPrimitiveDataBuffer(range(desc.primitiveData));
            geometry->setPrimitiveDataStride(desc.primitiveStride);
            geometry->setPrimitiveDataElementSize(desc.primitiveStride);
        }
        auto* descriptor = MTL4::PrimitiveAccelerationStructureDescriptor::alloc()->init();
        descriptor->setGeometryDescriptors(NS::Array::array(geometry));
        descriptor->setUsage(MTL::AccelerationStructureUsagePreferFastIntersection);

        const auto sizes = device->accelerationStructureSizes(descriptor);
        auto* blas = Own<MetalAccelerationStructure>(accelerationStructures);
        auto* full    = device->newAccelerationStructure(sizes.accelerationStructureSize);
        auto* scratch = device->newBuffer(sizes.buildScratchBufferSize, MTL::ResourceStorageModePrivate);
        auto* size    = device->newBuffer(sizeof(uint64_t), MTL::ResourceStorageModeShared);
        if (!full || !scratch || !size) throw std::runtime_error("failed to allocate a BLAS");
        for (const MTL::Allocation* a : {static_cast<const MTL::Allocation*>(full), static_cast<const MTL::Allocation*>(scratch),
                                         static_cast<const MTL::Allocation*>(size)}) MakeResident(a);

        commandList->SubmitAndWait();   // finish earlier work, so that only the build is timed
        const auto start = std::chrono::steady_clock::now();
        auto* cmd = static_cast<Metal4CommandList*>(commandList.get());
        cmd->BuildAccelerationStructure(full, descriptor, scratch);
        cmd->WriteCompactedSize(full, size);
        cmd->SubmitAndWait();

        // The size before the build is only an upper limit: copy it into one that fits.
        const auto compacted = *static_cast<const uint64_t*>(size->contents());
        blas->handle = device->newAccelerationStructure(compacted);
        if (!blas->handle) throw std::runtime_error("failed to allocate a BLAS");
        MakeResident(blas->handle);
        cmd->CopyAndCompact(full, blas->handle);
        cmd->SubmitAndWait();
        const std::chrono::duration<double, std::milli> ms = std::chrono::steady_clock::now() - start;
        std::cout << "[blas] " << desc.triangleCount << " triangles, " << compacted / 1e6 << " MB (while building "
                  << (sizes.accelerationStructureSize + sizes.buildScratchBufferSize) / 1e6 << " MB more), " << ms.count() << " ms\n";

        residency->removeAllocation(full);
        residency->removeAllocation(scratch);
        residency->removeAllocation(size);
        residency->commit();
        full->release();
        scratch->release();
        size->release();
        geometry->release();
        descriptor->release();
        pool->release();
        return blas;
    }

    GpuAccelerationStructure* MetalDevice::CreateTLAS(unsigned maxInstances) {
        if (!metal4) return GraphicsDevice::CreateTLAS(maxInstances);   // throws
        auto* descriptor = MTL4::InstanceAccelerationStructureDescriptor::alloc()->init();
        descriptor->setInstanceCount(maxInstances);
        const auto sizes = device->accelerationStructureSizes(descriptor);
        descriptor->release();

        auto* tlas = Own<MetalAccelerationStructure>(accelerationStructures);
        tlas->maxInstances = maxInstances;
        tlas->handle  = device->newAccelerationStructure(sizes.accelerationStructureSize);
        tlas->scratch = device->newBuffer(sizes.buildScratchBufferSize, MTL::ResourceStorageModePrivate);
        if (!tlas->handle || !tlas->scratch) throw std::runtime_error("failed to allocate a TLAS");
        MakeResident(tlas->handle);
        MakeResident(tlas->scratch);
        return tlas;
    }

    MetalAccelerationStructure::~MetalAccelerationStructure() {
        if (handle) handle->release();
        if (scratch) scratch->release();
    }

    size_t MetalDevice::AllocatedBytes() const { return device->currentAllocatedSize(); }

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
