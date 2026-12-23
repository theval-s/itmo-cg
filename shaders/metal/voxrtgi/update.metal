// Every frame: light that arrives at each face of the visible voxels, from the cached rays.
#include "common.h"

// Light that one cached ray brings to the face. Rays are cosine-distributed, so all count the same (D1).
static float3 rayRadiance(uint hit, float3 origin, float3 dir, constant GIParams& p,
                          const device uint* staticIndex, const device uint* light) {
    if (hit == NO_HIT) return p.whiteTest ? 1 : p.skyLight ? p.skyColor.rgb : 0;
    const int3 coord = VoxelAt(origin + dir * HitDistance(hit, p), p);
    const uint voxel = InGrid(coord, p) ? staticIndex[VoxelIndex(uint3(coord), p)] : EMPTY;
    if (voxel == EMPTY) return 0;
    if (p.whiteTest) return 1;   // after the lookup, so that a wrong one shows up
    const float3 color = unpack_unorm10a2_to_float(light[voxel]).rgb;   // 0 if the sun doesn't reach it
    return color * p.sunColor.rgb * saturate(dot(HitNormal(hit), p.sunDir.xyz));
}

// Threads: face, list entry.
kernel void UpdateVoxels(constant GIParams& p           [[buffer(0)]],
                         const device uint*   list        [[buffer(8)]],
                         const device uint*   staticIndex [[buffer(9)]],
                         const device uint*   voxels      [[buffer(10)]],
                         const device uint*   light       [[buffer(11)]],
                         const device float4* directions  [[buffer(12)]],
                         const device uint*   rays        [[buffer(13)]],
                         device float4*       history     [[buffer(16)]],
                         uint2 id [[thread_position_in_grid]]) {
    const uint   face   = id.x, voxel = list[id.y] & ~FRESH;
    const bool   fresh  = list[id.y] & FRESH;
    const uint   slot   = voxel * 6 + face;
    const float3 origin = FaceCenter(UnpackVoxel(voxels[voxel]), face, p);

    float3 sum = 0;
    for (uint i = 0; i < RAYS; i++)
        sum += rayRadiance(rays[slot * RAYS + i], origin, directions[face * RAYS + i].xyz, p, staticIndex, light);
    history[slot] = float4(mix(history[slot].rgb, sum / RAYS, fresh ? 1 : p.blend), 1);
}

// 3x3x3 Gaussian over the neighbours updated in this frame; older values may be out of date. Threads: face, list entry.
kernel void FilterVoxels(constant GIParams& p           [[buffer(0)]],
                         const device uint*   list        [[buffer(8)]],
                         const device uint*   staticIndex [[buffer(9)]],
                         const device uint*   voxels      [[buffer(10)]],
                         const device float4* history     [[buffer(11)]],
                         const device uint*   lastFrame   [[buffer(12)]],
                         texture3d<float, access::write> irradiance [[texture(0)]],
                         uint2 id [[thread_position_in_grid]]) {
    const uint3 center = UnpackVoxel(voxels[list[id.y] & ~FRESH]);
    float4 sum = 0;
    for (int z = -1; z <= 1; z++)
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++) {
                const int3 coord = int3(center) + int3(x, y, z);
                if (!InGrid(coord, p)) continue;
                const uint voxel = staticIndex[VoxelIndex(uint3(coord), p)];
                if (voxel == EMPTY || lastFrame[voxel] != p.frame) continue;
                sum += history[voxel * 6 + id.x] * float(8 >> (abs(x) + abs(y) + abs(z)));
            }
    const half3 rounded = half3(sum.rgb / sum.a);   // the texture write itself rounds down
    irradiance.write(float4(float3(rounded), 1), uint3(center.xy, center.z + id.x * p.gridSize));
}

// Once at load: a = 0 marks voxels without a value.
kernel void ClearIrradiance(texture3d<float, access::write> irradiance [[texture(0)]],
                            uint3 id [[thread_position_in_grid]]) {
    irradiance.write(float4(0), id);
}
