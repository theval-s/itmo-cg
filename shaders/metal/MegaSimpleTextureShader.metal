#include <metal_stdlib>
using namespace metal;

#define MAX_LIGHTS 8
#define LIGHT_DIRECTIONAL 0
#define LIGHT_POINT 1

struct LightData {
    float4 dirOrPos;
    float4 color;
    int type;
    float attenConst;
    float attenLinear;
    float attenQuad;
};

struct PhongBuffer {
    float4x4 wvp;
    float4x4 w;
    float4 cameraPos;
    int lightCount;
    packed_float3 _pad;
    LightData lights[MAX_LIGHTS];
    float4 matAmbient;
    float4 matDiffuse;
    float4 matSpecular;
};

struct ShadowBuffer {
    float4x4 lightVP0;
    float4x4 lightVP1;
    float4x4 lightVP2;
    float4 cascadeSplits;
    int shadowsEnabled;
    packed_float3 _pad;
}; //todo: figure out includes in msl?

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

struct VertexIn {
    float4 pos [[attribute(0)]];
    float2 uv [[attribute(1)]];
};

struct PixelIn {
    float4 pos [[position]];
    float3 worldPos;
    float3 worldNorm;
    float viewDepth;
    float3 objPos;
};

vertex PixelIn VSMain(
    VertexIn in [[stage_in]],
    constant PhongBuffer& cb [[buffer(0)]]
) {
    PixelIn out;
    out.pos = float4(in.pos.xyz, 1.0f) * cb.wvp;
    out.worldPos = (float4(in.pos.xyz, 1.0f) * cb.w).xyz;
    out.worldNorm = (float4(normalize(in.pos.xyz), 0.0f) * cb.w).xyz;
    out.viewDepth = out.pos.w;
    out.objPos = in.pos.xyz;
    return out;
}

fragment float4 PSMain(
    PixelIn in [[stage_in]],
    constant PhongBuffer& pb [[buffer(0)]],
    constant ShadowBuffer& sb [[buffer(1)]],
    depth2d<float>    shadowMap0 [[texture(0)]],
    depth2d<float>    shadowMap1 [[texture(1)]],
    depth2d<float>    shadowMap2 [[texture(2)]],
    texture2d<float>  diffuse [[texture(3)]],
    sampler           shadowSampler [[sampler(0)]],
    sampler           samp [[sampler(1)]]
) {
    float3 N = normalize(in.worldNorm);
    float3 V = normalize(pb.cameraPos.xyz - in.worldPos);

    //texture rolling
    float3 n = normalize(in.objPos);
    float2 uv = float2(n.x * 0.5f + 0.5f, n.y * -0.5f + 0.5f);
    float3 texColor = diffuse.sample(samp, uv).rgb;
    float3 result = pb.matAmbient.xyz * texColor;

    float shadow = GetShadowFactor(in.worldPos, in.viewDepth, sb, shadowMap0, shadowMap1, shadowMap2, shadowSampler);
    for (int i = 0; i < pb.lightCount; i++) {
        float3 L;
        float attn = 1.0f;
        if(pb.lights[i].type == LIGHT_DIRECTIONAL) {
            L = normalize(pb.lights[i].dirOrPos.xyz);
        } else {
            float3 delta = pb.lights[i].dirOrPos.xyz - in.worldPos;
            float dist = length(delta);
            L = delta/dist;
            attn = 1.0f / (pb.lights[i].attenConst + pb.lights[i].attenLinear*dist + pb.lights[i].attenQuad*dist*dist);
        }

        float3 R = reflect(-L, N);
        float3 diffuse = max(dot(N,L), 0.0f) * pb.matDiffuse.xyz * texColor * pb.lights[i].color.xyz;
        float3 specular = pow(max(dot(V,R), 0.0f), max(pb.matSpecular.w, 1.0f)) * pb.matSpecular.xyz * pb.lights[i].color.xyz;
        result += (diffuse + specular) * attn * shadow;
    }
    return float4(result, 1.f);
}

