#include <metal_stdlib>
using namespace metal;

struct ConstBuffer {
    float4x4 m;
};

struct VertexIn {
    float4 pos [[attribute(0)]];
    float2 uv [[attribute(1)]];
};

struct PixelIn {
    float4 pos [[position]];
    float2 uv;
};

vertex PixelIn VSMain(
    VertexIn in [[stage_in]],
    constant ConstBuffer& cb [[buffer(0)]]
) {
    PixelIn out;
    out.pos = float4(in.pos.xyz, 1.0f) * cb.m;
    out.uv = in.uv;
    return out;
}

fragment float4 PSMain(
    PixelIn in [[stage_in]],
    texture2d<float> tex [[texture(0)]],
    sampler samp [[sampler(0)]]
) {
    return tex.sample(samp, in.uv);
}

