// Final image: sun with shadow maps + indirect light, tonemapped straight to the backbuffer.
#include "common.h"

struct PixelIn {
    float4 pos [[position]];
};

vertex PixelIn LightingVS(uint vid [[vertex_id]]) {
    return {float4(float2((vid << 1) & 2, vid & 2) * float2(2, -2) + float2(-1, 1), 0, 1)};
}

static float SunShadow(float3 worldPos, constant GIParams& p,
                       array<depth2d<float>, 3> maps, sampler samp) {
    const float viewDepth = -(float4(worldPos, 1) * p.view).z;   // view space looks down -Z
    const int cascade = viewDepth < p.cascadeSplits.x ? 0 : viewDepth < p.cascadeSplits.y ? 1 : 2;
    const float4 ls = float4(worldPos, 1) * p.lightViewProj[cascade];
    const float2 uv = ls.xy * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv < 0) || any(uv > 1)) return 1;
    const float depth = saturate(ls.z - 0.0005f);
    float sum = 0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
            sum += maps[cascade].sample_compare(samp, uv + float2(x, y) / 2048.f, depth);
    return sum / 9;
}

fragment float4 LightingPS(PixelIn in [[stage_in]],
                           constant GIParams& p [[buffer(0)]],
                           texture2d<float> diffuseTex [[texture(0)]],
                           texture2d<float> normalTex  [[texture(1)]],
                           depth2d<float>   depthTex   [[texture(2)]],
                           array<depth2d<float>, 3> shadowMaps [[texture(3)]],
                           texture2d<float> idTex      [[texture(6)]],
                           texture3d<float> staticIrradiance  [[texture(7)]],
                           texture3d<float> dynamicIrradiance [[texture(8)]],
                           sampler shadowSampler [[sampler(0)]]) {
    const uint2 px = uint2(in.pos.xy);
    const float depth = depthTex.read(px);
    float3 color = p.skyColor.rgb;

    if (depth < 1) {
        const float3 worldPos = WorldPosition(in.pos.xy, depth, p);
        const float3 stored   = diffuseTex.read(px).rgb;
        const float3 N        = normalize(normalTex.read(px).xyz);
        const bool   isStatic = uint(idTex.read(px).r) == p.sceneId;
        const float3 albedo   = isStatic ? stored * stored : stored;

        const float  sun    = saturate(dot(N, p.sunDir.xyz)) * SunShadow(worldPos, p, shadowMaps, shadowSampler);
        const float3 direct = sun * p.sunColor.rgb;
        const float3 indirect = p.giOff  ? 0.15f
                              : isStatic ? Irradiance(worldPos, N, staticIrradiance, p)
                                         : Irradiance(worldPos, N, dynamicIrradiance, p);
        color = albedo * (direct + indirect);
        if (p.debugView == 9)  color = albedo * indirect;
        if (p.debugView == 10) color = indirect;
        if (p.debugView == 11) color = albedo * direct;
    }

    color = 1 - exp(-color);
    return float4(pow(color, 1 / 2.2f), 1);
}
