// G-buffer pass for the static scene: base colour texture, optional alpha test.
#include "common.h"

struct GBufferCB {
    float4x4 wvp;
    float4x4 w;
    float4 matDiffuse;
    float4 matSpecular;
    float4 objectId;
};

struct VertexIn {
    float3 pos    [[attribute(0)]];
    float3 normal [[attribute(1)]];
    float2 uv     [[attribute(2)]];
};

struct PixelIn {
    float4 pos [[position]];
    float3 normal;
    float2 uv;
};

struct GBuf {
    float4 diffSpec [[color(0)]];
    float4 normal   [[color(1)]];
    float  id       [[color(2)]];
};

vertex PixelIn SceneVS(VertexIn in [[stage_in]], constant GBufferCB& cb [[buffer(0)]]) {
    PixelIn out;
    out.pos    = float4(in.pos, 1) * cb.wvp;
    out.normal = (float4(in.normal, 0) * cb.w).xyz;
    out.uv     = in.uv;
    return out;
}

static GBuf Shade(PixelIn in, float3 color, constant GBufferCB& cb) {
    GBuf o;
    // Square root keeps dark colours from banding in 8 bits; lighting.metal squares it again.
    o.diffSpec = float4(sqrt(color), 0);
    o.normal   = float4(normalize(in.normal), 0);
    o.id       = cb.objectId.x;
    return o;
}

[[early_fragment_tests]]
fragment GBuf ScenePS(PixelIn in [[stage_in]],
                      constant GBufferCB& cb [[buffer(0)]],
                      texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]]) {
    return Shade(in, tex.sample(samp, in.uv).rgb, cb);
}

fragment GBuf SceneAlphaTestPS(PixelIn in [[stage_in]],
                               constant GBufferCB& cb [[buffer(0)]],
                               texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]]) {
    const float4 c = tex.sample(samp, in.uv);
    if (c.a < 0.5f) discard_fragment();
    return Shade(in, c.rgb, cb);
}
