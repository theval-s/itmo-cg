//
// Render Hardware Interface — API-agnostic descriptor structs.
//
#pragma once
#include "rhi_enums.hpp"
#include <vector>
#include <cstddef>
#include <cstdint>

namespace val_cg::rhi {

    class GpuShader;  // forward (referenced by PipelineDesc)
    class GpuBuffer;
    class GpuAccelerationStructure;

    // One vertex-buffer attribute. offset == APPEND packs it after the previous one.
    struct VertexAttribute {
        const char*  semantic      = "";
        unsigned     semanticIndex = 0;
        VertexFormat format        = VertexFormat::Float4;
        unsigned     offset        = APPEND;

        static constexpr unsigned APPEND = 0xffffffffu;
    };

    struct VertexLayoutDesc {
        std::vector<VertexAttribute> attributes;
    };

    struct RasterizerDesc {
        CullMode cull = CullMode::Back;
        FillMode fill = FillMode::Solid;
        bool     depthClip = true;       // false = clamp out-of-range depth (shadow pass)
        int      depthBias = 0;
        float    slopeScaledDepthBias = 0.f;

        bool operator==(const RasterizerDesc&) const = default;
    };

    struct BlendDesc {
        bool        enable   = false;
        BlendFactor srcColor = BlendFactor::One;
        BlendFactor dstColor = BlendFactor::Zero;
        BlendOp     opColor  = BlendOp::Add;
        BlendFactor srcAlpha = BlendFactor::One;
        BlendFactor dstAlpha = BlendFactor::Zero;
        BlendOp     opAlpha  = BlendOp::Add;

        bool operator==(const BlendDesc&) const = default;
    };

    struct DepthStencilDesc {
        bool        depthTest  = true;
        bool        depthWrite = true;
        CompareFunc func       = CompareFunc::Less;

        bool operator==(const DepthStencilDesc&) const = default;
    };

    struct SamplerDesc {
        Filter      filter     = Filter::Linear;
        AddressMode address    = AddressMode::Wrap;
        CompareFunc compare    = CompareFunc::LessEqual;  // used when filter == Comparison
        float       borderColor = 1.f;                    // used when address == Border (shadow PCF)
        int         maxAnisotropy = 1;

        bool operator==(const SamplerDesc&) const = default;
    };

    struct BufferDesc {
        BufferType  type    = BufferType::Vertex;
        size_t      byteWidth = 0;
        bool        dynamic = false;   // CPU-writable each frame (constant buffers)

        // ---- Structured-buffer extras (compute / GPU-driven particles) ----
        unsigned    structureStride = 0;  // element size for Structured buffers
        bool        uav     = false;      // create an unordered-access view (compute-writable)
        bool        append  = false;      // UAV carries a hidden append/consume counter
        bool        readback = false;     // CPU-readable staging buffer (CopyBuffer dst + Readback)
        bool        gpuOnly = false;      // never touched by the CPU; ignored when created with data
    };

    struct TextureDesc {
        int           width  = 0;
        int           height = 0;
        TextureFormat format = TextureFormat::RGBA8_UNORM;
        TextureUsage  usage  = TextureUsage::ShaderResource;
        int           arraySize = 1;
        int           depth     = 1;   // > 1 makes a 3D texture
        int           mipLevels = 1;
        const void*   initialData = nullptr;   // all mips, tightly packed, largest first
    };

    // Input of CreateBLAS: float3 position at the start of each vertex, 32-bit indices, all opaque.
    struct GeometryDesc {
        GpuBuffer* vertices        = nullptr;
        unsigned   vertexStride    = 0;
        GpuBuffer* indices         = nullptr;
        unsigned   triangleCount   = 0;
        GpuBuffer* primitiveData   = nullptr;   // optional, copied into the BLAS and returned with each hit
        unsigned   primitiveStride = 0;
    };

    struct InstanceDesc {
        GpuAccelerationStructure* blas      = nullptr;
        const float*              transform = nullptr;   // 4x4 row-major, row vectors (math::Matrix as it is)
        unsigned                  mask      = 0xff;      // a ray sees the instance if the masks share a bit
    };

    // GPU time of one pass, see CommandList::TimeMark.
    struct PassTime {
        const char* name = "";
        double      ms   = 0.0;
    };

    // A complete pipeline: shaders + vertex layout + fixed-function state.
    // Maps to a Metal/D3D12 PSO; on D3D11 the backend expands it into the
    // individual VS/PS/IA/RS/OM state objects (deduplicated by the state cache).
    struct PipelineDesc {
        GpuShader*        vs       = nullptr;
        GpuShader*        ps       = nullptr;
        VertexLayoutDesc  layout;
        RasterizerDesc    raster;
        BlendDesc         blend;
        DepthStencilDesc  depth;
        PrimitiveTopology topology = PrimitiveTopology::TriangleList;

        // Colour attachment formats the pipeline will render into. Metal bakes these
        // into the PSO; D3D11 ignores them. Default = one backbuffer-format target.
        // Depth-only pipelines set numColorTargets = 0.
        static constexpr int MAX_COLOR_TARGETS = 4;
        TextureFormat colorFormats[MAX_COLOR_TARGETS] = {
            TextureFormat::BGRA8_UNORM, TextureFormat::BGRA8_UNORM,
            TextureFormat::BGRA8_UNORM, TextureFormat::BGRA8_UNORM,
        };
        int numColorTargets = 1;

        // Depth attachment format of the passes this pipeline is drawn in
        TextureFormat depthFormat = TextureFormat::D32_FLOAT;
    };

}
