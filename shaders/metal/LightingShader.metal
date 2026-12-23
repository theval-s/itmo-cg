#include <metal_stdlib>
using namespace metal;

#define LIGHT_DIRECTIONAL 0
#define LIGHT_POINT       1
#define LIGHT_SPOT        2
#define LIGHT_AMBIENT     3


struct LightCB {
    float4x4 invVP;
    float4x4 V;
    float4 cameraPos;
    float4 screenSize;
    float4 ambient;
    float4 lightDirOrPos;
    float4 lightColor;
    int lightType;
    float attenConst;
    float attenLinear;
    float attenQuad;
    float4 spotDirection;
    float spotOuterCos;
    packed_float3 _pad;

    //cascades
    float4x4 lightVP0;
    float4x4 lightVP1;
    float4x4 lightVP2;
    float4 cascadeSplits;
    int shadowsEnabled;
    packed_float3 _csmpad;
};

float GetShadowFactor(
    float3 worldPos, float viewDepth,
    constant LightCB& sb,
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
        if(all(uv >= 0) && all(uv <= 1))
            return shadowMap0.sample_compare(shadowSampler, uv, d);
        return 1.0f;
    }
    if( viewDepth < sb.cascadeSplits.y) {
        ls = float4(worldPos, 1.f) * sb.lightVP1;
        uv = ls.xy / ls.w * float2(0.5f, -0.5f) + 0.5f;
        d = saturate(ls.z / ls.w - bias);
        if(all(uv >= 0) && all(uv <= 1))
            return shadowMap1.sample_compare(shadowSampler, uv, d);
        return 1.0f;
    }
    ls = float4(worldPos, 1.f) * sb.lightVP2;
    uv = ls.xy / ls.w * float2(0.5f, -0.5f) + 0.5f;
    d = saturate(ls.z / ls.w - bias);
    if(all(uv >= 0) && all(uv <= 1))
        return shadowMap2.sample_compare(shadowSampler, uv, d);
    return 1.0f;
}

struct PixelIn {
    float4 pos [[position]];
    float2 tex;
};

vertex PixelIn VSMain(
    uint vid [[vertex_id]]
) {
    PixelIn out;
    out.tex = float2(vid & 1, (vid&2) >> 1);
    out.pos = float4(out.tex * float2(2, -2) + float2(-1, 1), 0, 1);
    return out;
}

fragment float4 PSMain(
    PixelIn in [[stage_in]],
    constant LightCB& cb [[buffer(0)]],
    texture2d<float>  diffuseTex [[texture(0)]],
    texture2d<float>  normalTex [[texture(1)]],
    depth2d<float>  depthTex [[texture(2)]],
    depth2d<float>    shadowMap0 [[texture(3)]],
    depth2d<float>    shadowMap1 [[texture(4)]],
    depth2d<float>    shadowMap2 [[texture(5)]],
    sampler           shadowSampler [[sampler(0)]]
) {
    int2 px = int2(in.pos.xy);
    float depth = depthTex.read(uint2(px));
    if(depth >= 1.0f) discard_fragment();

    float4 ndc = float4(in.tex * float2(2, -2) + float2(-1, 1), depth, 1);
    float4 worldH = ndc*cb.invVP;
    float3 worldPos = worldH.xyz / worldH.w;

    //gbuf
    float4 diffSpec = diffuseTex.read(uint2(px));
    float3 diffuse = diffSpec.rgb;
    float shininess = max(diffSpec.a * 128.0, 1.0);
    float3 N = normalize(normalTex.read(uint2(px)).xyz);
    float3 V = normalize(cb.cameraPos.xyz - worldPos);

    float3 result = 0;

    if(cb.lightType == LIGHT_AMBIENT) {
        result = cb.ambient.rgb * diffuse;
    }
    else if (cb.lightType == LIGHT_DIRECTIONAL){
        float3 L = normalize(cb.lightDirOrPos.xyz);
        float3 R = reflect(-L, N);
        float diff = max(dot(N,L), 0.0);
        float spec = pow(max(dot(V,R), 0.0f), shininess);

        //casc
        float viewDepth = -(float4(worldPos, 1) * cb.V).z; // view space looks down -Z
        float shadow = GetShadowFactor(worldPos, viewDepth, cb, shadowMap0, shadowMap1, shadowMap2, shadowSampler);
        result = (diff * diffuse + spec*0.4) * cb.lightColor.rgb * shadow;
    }
    else if (cb.lightType == LIGHT_POINT) {
        float3 delta = cb.lightDirOrPos.xyz - worldPos;
        float dist = length(delta);
        float3 L = delta/dist;
        float attn = 1.0f / (cb.attenConst + cb.attenLinear*dist + cb.attenQuad*dist*dist);
        float3 R = reflect(-L, N);
        float diff = max(dot(N, L), 0.0f);
        float spec = pow(max(dot(V,R), 0.0f), shininess);
        result = (diff * diffuse + spec * 0.4f) * cb.lightColor.rgb*attn;
    }
    else if (cb.lightType == LIGHT_SPOT){
        float3 delta = cb.lightDirOrPos.xyz - worldPos;
        float dist = length(delta);
        float3 L = delta/dist;
        float attn = 1.0f / (cb.attenConst + cb.attenLinear*dist + cb.attenQuad*dist*dist);
        float3 R = reflect(-L, N);
        float diff = max(dot(N, L), 0.0f);
        float spec = pow(max(dot(V,R), 0.0f), shininess);
        float cosA = dot(-L, normalize(cb.spotDirection.xyz));
        float spotF = smoothstep(cb.spotOuterCos, cb.spotDirection.w, cosA);
        result = (diff*diffuse + spec*0.4f) * cb.lightColor.rgb*attn*spotF;
    }

    return float4(result, 0.0f);
}

