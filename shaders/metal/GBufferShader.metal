#include <metal_stdlib>
using namespace metal;

struct GBufferCB {
    float4x4 wvp;
    float4x4 w;
    float4 matDiffuse;
    float4 matSpecular;
    float4 objectId;
};

struct VertexIn {
    float4 pos [[attribute(0)]];
    float4 normal [[attribute(1)]];
};

struct PixelIn {
    float4 pos [[position]];
    float3 worldNorm;
};

struct GBuf {
    float4 diffSpec [[color(0)]];
    float4 normal [[color(1)]];
    float id [[color(2)]];
};

vertex PixelIn VSMain(
    VertexIn in [[stage_in]],
    constant GBufferCB& cb [[buffer(0)]]
) {
    PixelIn out;
    out.pos = in.pos * cb.wvp;
    out.worldNorm = (float4(in.normal.xyz, 0.0f) * cb.w).xyz;
    return out;
}

[[early_fragment_tests]]
fragment GBuf PSMain(
    PixelIn in [[stage_in]],
    constant GBufferCB& cb [[buffer(0)]]
) {
    GBuf o;

    float3 N = normalize(in.worldNorm);
    o.diffSpec = float4(cb.matDiffuse.rgb, cb.matSpecular.w/128.0);
    o.normal = float4(N, 0.f);
    o.id = cb.objectId.x;

    return o;
}

