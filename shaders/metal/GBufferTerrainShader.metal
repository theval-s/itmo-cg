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
    float4 uv [[attribute(1)]];
};

struct PixelIn {
    float4 pos [[position]];
    float3 worldPos;
    float2 uv;
    float2 normal_xy;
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
    out.pos = float4(in.pos.xyz, 1.f) * cb.wvp;
    out.worldPos = (float4(in.pos.xyz, 1.0f) * cb.w).xyz;
    out.uv = in.uv.xy;
    out.normal_xy = float2(in.uv.z, in.uv.w);
    return out;
}

[[early_fragment_tests]]
fragment GBuf PSMain(
    PixelIn in [[stage_in]],
    constant GBufferCB& cb [[buffer(0)]],
    texture2d<float>  diffuse [[texture(0)]],
    sampler           samp [[sampler(0)]]
) {
    GBuf out;

    float3 texCol = diffuse.sample(samp, in.uv).rgb;
    out.diffSpec = float4(texCol * cb.matDiffuse.rgb, cb.matSpecular.w/128.0);

    float nx = in.normal_xy.x;
    float nz = in.normal_xy.y;
    float ny = sqrt(max(0.0, 1.0 - nx*nx - nz*nz));
    float3 N = normalize(float3(nx,ny,nz));
    out.normal = float4(N, 0.f);

    out.id = cb.objectId.x;

    return out;
}

