#include <metal_stdlib>
using namespace metal;

struct TerrainBuffer {
    float4x4 wvp;
    float4x4 w;
};

struct ShadowBuffer {
    float4x4 lightVP0;
    float4x4 lightVP1;
    float4x4 lightVP2;
    float4 cascadeSplits;
    int shadowsEnabled;
    packed_float3 _pad;
};

struct VertexIn {
    float4 pos [[attribute(0)]];
    float4 uv [[attribute(1)]];
};

struct PixelIn {
    float4 pos [[position]];
    float3 worldPos;
    float2 uv;
    float viewDepth;
};

vertex PixelIn VSMain(
    VertexIn in [[stage_in]],
    constant TerrainBuffer& cb [[buffer(0)]]
) {
    PixelIn out;
    out.pos = float4(in.pos.xyz, 1.0f) * cb.wvp;
    out.worldPos = (float4(in.pos.xyz, 1.0f) * cb.w).xyz;
    out.uv = in.uv.xy;
    out.viewDepth = out.pos.w;
    return out;
}

float GetShadowFactor(
    float3 worldPos, float viewDepth,
    constant ShadowBuffer& sb,
    depth2d<float>    shadowMap0,
    depth2d<float>    shadowMap1,
    depth2d<float>    shadowMap2,
    sampler           shadowSampler
){
    if (!sb.shadowsEnabled) return 1.0f;

    const float bias = 0.002;
    float4 ls;
    float2 uv;
    float d;

    if( viewDepth < sb.cascadeSplits.x) {
        ls = float4(worldPos, 1.f) * sb.lightVP0;
        uv = ls.xy / ls.w * float2(0.5f, -0.5f) + 0.5f;
        d = saturate(ls.z / ls.w - bias);
        if(uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1)
            return shadowMap0.sample_compare(shadowSampler, uv, d);
        return 1.0f;
    }
    if( viewDepth < sb.cascadeSplits.y) {
        ls = float4(worldPos, 1.f) * sb.lightVP1;
        uv = ls.xy / ls.w * float2(0.5f, -0.5f) + 0.5f;
        d = saturate(ls.z / ls.w - bias);
        if(uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1)
            return shadowMap1.sample_compare(shadowSampler, uv, d);
        return 1.0f;
    }
    ls = float4(worldPos, 1.f) * sb.lightVP2;
    uv = ls.xy / ls.w * float2(0.5f, -0.5f) + 0.5f;
    d = saturate(ls.z / ls.w - bias);
    if(uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1)
        return shadowMap2.sample_compare(shadowSampler, uv, d);
    return 1.0f;
}

fragment float4 PSMain(
    PixelIn in [[stage_in]],
    constant ShadowBuffer& sb [[buffer(1)]],
    depth2d<float>    shadowMap0 [[texture(0)]],
    depth2d<float>    shadowMap1 [[texture(1)]],
    depth2d<float>    shadowMap2 [[texture(2)]],
    texture2d<float>  diffuse [[texture(3)]],
    sampler           shadowSampler [[sampler(0)]],
    sampler           samp [[sampler(1)]]
) {
    float3 col = diffuse.sample(samp, in.uv).rgb;
    float shadow = GetShadowFactor(in.worldPos, in.viewDepth, sb, shadowMap0, shadowMap1, shadowMap2, shadowSampler);
    col *= (0.3 + 0.7* shadow); //keep some light
    return float4(col, 1.0f);
}

