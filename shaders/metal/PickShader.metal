#include <metal_stdlib>
using namespace metal;

struct PickCB {
    float4x4 iVP;
    uint clickX;
    uint clickY;
    float screenW;
    float screenH;
};

struct PickResult{
    uint id;
    float wx, wy, wz;
    float nx, ny, nz;
};

[[max_total_threads_per_threadgroup(1)]]
kernel void CSMain(
    uint tid [[thread_position_in_grid]],
    constant PickCB& cb [[buffer(0)]],
    device PickResult* result [[buffer(16)]],
    texture2d<float> idTex [[texture(0)]],
    depth2d<float> depthTex [[texture(1)]],
    texture2d<float> normalTex [[texture(2)]]
) {
   uint2 px = uint2(cb.clickX, cb.clickY);

   float depth = depthTex.read(px);
   uint id = uint(idTex.read(px).r + 0.5f);
   float3 N = normalTex.read(px).xyz;

   float2 uv = (float2(px.xy) + 0.5f) / float2(cb.screenW, cb.screenH);
   float4 ndc = float4(uv*float2(2,-2) + float2(-1,1), depth, 1);
   float4 worldH = ndc * cb.iVP;
   float3 wp = worldH.xyz / worldH.w;

   PickResult r;
   r.id = (depth >=1.0) ? 0u : id;
   r.wx = wp.x; r.wy = wp.y; r.wz = wp.z;
   r.nx = N.x; r.ny = N.y; r.nz = N.z;
   result[0] = r;
}