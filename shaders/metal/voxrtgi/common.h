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
