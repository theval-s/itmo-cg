// Shared by all VoxRTGI shaders. Must match VoxelGI::Params in voxel_gi.hpp.
#pragma once
#include <metal_stdlib>
using namespace metal;

struct GIParams {
    float4x4 invViewProj;
    float4x4 view;
    float4x4 lightViewProj[3];
    float4   cascadeSplits;
    float4   cameraPos;
    float4   sunDir;          // towards the sun
    float4   sunColor;
    float4   skyColor;
    uint     width;
    uint     height;
    uint     sceneId;         // object id of the static scene in the G-buffer
    uint     debugView;
};

// World position of a pixel from its depth.
inline float3 WorldPosition(float2 pixel, float depth, constant GIParams& p) {
    const float2 uv = pixel / float2(p.width, p.height);
    const float4 h = float4(uv * float2(2, -2) + float2(-1, 1), depth, 1) * p.invViewProj;
    return h.xyz / h.w;
}

// Instance masks and instance_id order in the TLAS. Must match VoxelGI::BuildScene.
constant uint MASK_STATIC  = 1;
constant uint MASK_DYNAMIC = 2;
constant uint MASK_ALL     = 3;

// Unit vector <-> 32 bits (octahedral mapping).
inline uint PackNormal(float3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    const float2 folded = (1 - abs(n.yx)) * select(float2(-1), float2(1), n.xy >= 0);
    return pack_float_to_snorm2x16(n.z >= 0 ? n.xy : folded);
}

inline float3 UnpackNormal(uint packed) {
    const float2 e = unpack_snorm2x16_to_float(packed);
    float3 n = float3(e, 1 - abs(e.x) - abs(e.y));
    if (n.z < 0) n.xy = (1 - abs(n.yx)) * select(float2(-1), float2(1), n.xy >= 0);
    return normalize(n);
}
