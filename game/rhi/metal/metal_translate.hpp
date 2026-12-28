//
// Metal backend — RHI enum → Metal enum tables (counterpart of d3d11/d3d11_translate.hpp).
//
// Every table is a plain switch so the compiler warns (-Wswitch) when the RHI grows a
// new enum value that has no Metal mapping yet.
//
#pragma once
#include <Metal/Metal.hpp>
#include "../rhi_enums.hpp"

namespace val_cg::rhi::metal {

    // ---- Texture / attachment formats --------------------------------------------------
    inline MTL::PixelFormat ToMTL(TextureFormat f) {
        switch (f) {
            case TextureFormat::RGBA8_UNORM:  return MTL::PixelFormatRGBA8Unorm;
            case TextureFormat::RGBA8_SRGB:   return MTL::PixelFormatRGBA8Unorm_sRGB;
            case TextureFormat::BGRA8_UNORM:  return MTL::PixelFormatBGRA8Unorm;
            case TextureFormat::RGBA16_FLOAT: return MTL::PixelFormatRGBA16Float;
            case TextureFormat::R32_FLOAT:    return MTL::PixelFormatR32Float;
            case TextureFormat::D32_FLOAT:    return MTL::PixelFormatDepth32Float;
            case TextureFormat::R32_TYPELESS: return MTL::PixelFormatDepth32Float;
            case TextureFormat::R32_UINT:     return MTL::PixelFormatR32Uint;
            case TextureFormat::BC7_SRGB:     return MTL::PixelFormatBC7_RGBAUnorm_sRGB;
            case TextureFormat::None:         return MTL::PixelFormatInvalid;
        }
        return MTL::PixelFormatInvalid;
    }

    // Bytes in one row of texels (of blocks for BC formats) and the number of such rows.
    inline size_t RowBytes(TextureFormat f, int width) {
        switch (f) {
            case TextureFormat::BC7_SRGB:     return size_t((width + 3) / 4) * 16;
            case TextureFormat::RGBA16_FLOAT: return size_t(width) * 8;
            default:                          return size_t(width) * 4;
        }
    }
    inline size_t RowCount(TextureFormat f, int height) {
        return f == TextureFormat::BC7_SRGB ? size_t((height + 3) / 4) : size_t(height);
    }

    // ---- Vertex attribute formats ------------------------------------------------------
    // Used for the pipeline's vertex descriptor: attribute i gets this format, and the MSL
    // field marked [[attribute(i)]] receives it
    //   RHI      DXGI                  Metal               bytes
    //   Float2   R32G32_FLOAT          VertexFormatFloat2    8
    //   Float3   R32G32B32_FLOAT       VertexFormatFloat3   12
    //   Float4   R32G32B32A32_FLOAT    VertexFormatFloat4   16
    inline MTL::VertexFormat ToMTL(VertexFormat f) {
        switch (f) {
            case VertexFormat::Float2: return MTL::VertexFormatFloat2;
            case VertexFormat::Float3: return MTL::VertexFormatFloat3;
            case VertexFormat::Float4: return MTL::VertexFormatFloat4;
        }
        return MTL::VertexFormatInvalid;
    }

    inline unsigned ByteSize(VertexFormat f) {
        switch (f) {
            case VertexFormat::Float2: return 8;
            case VertexFormat::Float3: return 12;
            case VertexFormat::Float4: return 16;
        }
        return 0;
    }

    // ---- Index format ------------------------------------------------------------------
    // Not bound in Metal: both the type and the byte size go into drawIndexedPrimitives
    // (the size converts DrawIndexed's startIndex into a byte offset into the index buffer).
    inline MTL::IndexType ToMTL(IndexFormat f) {
        switch (f) {
            case IndexFormat::Uint16: return MTL::IndexTypeUInt16;
            case IndexFormat::Uint32: return MTL::IndexTypeUInt32;
        }
        return MTL::IndexTypeUInt32;
    }

    inline unsigned ByteSize(IndexFormat f) {
        return f == IndexFormat::Uint16 ? 2u : 4u;
    }

    // ---- Topology ----------------------------------------------------------------------
    inline MTL::PrimitiveType ToMTL(PrimitiveTopology t) {
        switch (t) {
            case PrimitiveTopology::TriangleList:  return MTL::PrimitiveTypeTriangle;
            case PrimitiveTopology::TriangleStrip: return MTL::PrimitiveTypeTriangleStrip;
            case PrimitiveTopology::LineList:      return MTL::PrimitiveTypeLine;
            case PrimitiveTopology::PointList:     return MTL::PrimitiveTypePoint;
        }
        return MTL::PrimitiveTypeTriangle;
    }

    // ---- Rasterizer state (encoder state in Metal) --------------
    inline MTL::CullMode ToMTL(CullMode c) {
        switch (c) {
            case CullMode::None:  return MTL::CullModeNone;
            case CullMode::Front: return MTL::CullModeFront;
            case CullMode::Back:  return MTL::CullModeBack;
        }
        return MTL::CullModeBack;
    }

    //   Solid → Fill, Wireframe → Lines
    inline MTL::TriangleFillMode ToMTL(FillMode f) {
        switch (f) {
            case FillMode::Solid:     return MTL::TriangleFillModeFill;
            case FillMode::Wireframe: return MTL::TriangleFillModeLines;
        }
        return MTL::TriangleFillModeFill;
    }

    // ---- Depth comparison (depth-stencil state now; comparison samplers in phase E) ------
    //   D3D11 COMPARISON_X ↔ Metal CompareFunctionX, one to one.
    inline MTL::CompareFunction ToMTL(CompareFunc c) {
        switch (c) {
            case CompareFunc::Never:        return MTL::CompareFunctionNever;
            case CompareFunc::Less:         return MTL::CompareFunctionLess;
            case CompareFunc::LessEqual:    return MTL::CompareFunctionLessEqual;
            case CompareFunc::Equal:        return MTL::CompareFunctionEqual;
            case CompareFunc::Greater:      return MTL::CompareFunctionGreater;
            case CompareFunc::GreaterEqual: return MTL::CompareFunctionGreaterEqual;
            case CompareFunc::Always:       return MTL::CompareFunctionAlways;
        }
        return MTL::CompareFunctionLess;
    }

    // ---- Samplers ---------------------------------------------------------------------
    // D3D11 packs min/mag/mip filtering into ONE enum (D3D11_FILTER_MIN_MAG_MIP_LINEAR...);
    // Metal sets each separately on MTL::SamplerDescriptor
    //   RHI Filter    D3D11                                   Metal min/mag   + compare func
    //   Point         MIN_MAG_MIP_POINT                       Nearest         —
    //   Linear        MIN_MAG_MIP_LINEAR                      Linear          —
    //   Comparison    COMPARISON_MIN_MAG_LINEAR_MIP_POINT     Linear          ToMTL(desc.compare)
    inline MTL::SamplerMinMagFilter ToMTLMinMag(Filter f) {
        return f == Filter::Point ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear;
    }

    inline MTL::SamplerAddressMode ToMTL(AddressMode a) {
        switch (a) {
            case AddressMode::Wrap:   return MTL::SamplerAddressModeRepeat;
            case AddressMode::Clamp:  return MTL::SamplerAddressModeClampToEdge;
            case AddressMode::Border: return MTL::SamplerAddressModeClampToBorderColor;
        }
        return MTL::SamplerAddressModeRepeat;
    }

    // D3D11 takes any float4 border colour; Metal offers only three fixed ones
    inline MTL::SamplerBorderColor ToMTLBorder(float grey) {
        return grey >= 0.5f ? MTL::SamplerBorderColorOpaqueWhite : MTL::SamplerBorderColorOpaqueBlack;
    }

    inline MTL::BlendFactor ToMTL(BlendFactor b) {
        switch (b) {
            case BlendFactor::Zero:        return MTL::BlendFactorZero;
            case BlendFactor::One:         return MTL::BlendFactorOne;
            case BlendFactor::SrcAlpha:    return MTL::BlendFactorSourceAlpha;
            case BlendFactor::InvSrcAlpha: return MTL::BlendFactorOneMinusSourceAlpha;
        }
        return MTL::BlendFactorOne;
    }

    inline MTL::BlendOperation ToMTL(BlendOp op) {
        switch (op) {
            case BlendOp::Add:      return MTL::BlendOperationAdd;
            case BlendOp::Subtract: return MTL::BlendOperationSubtract;
        }
        return MTL::BlendOperationAdd;
    }

}
