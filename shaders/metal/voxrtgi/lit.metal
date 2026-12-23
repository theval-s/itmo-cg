// Every frame: which voxels the sun reaches.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

// 8 points near the corners of the voxel, one ray each to the sun. Bit i = blocked. Points in `known` are not traced.
static uint BlockedPoints(uint3 voxel, uint known, uint mask, constant GIParams& p, instance_acceleration_structure tlas) {
    const float3 center = p.grid.xyz + (float3(voxel) + 0.5f) * p.grid.w;
    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    tracer.accept_any_intersection(true);

    uint blocked = known;
    for (uint i = 0; i < 8; i++) {
        if (blocked >> i & 1) continue;
        const float3 corner = select(float3(-0.475f), float3(0.475f), bool3(i & 1, i & 2, i & 4));
        const ray r(center + corner * p.grid.w, p.sunDir.xyz, p.rayStart, INFINITY);
        if (tracer.intersect(r, tlas, mask).type != intersection_type::none) blocked |= 1 << i;
    }
    return blocked;
}

// Lit if at least 4 of the 8 rays arrive (the paper's threshold).
static bool IsLit(uint blocked) { return popcount(blocked) <= 4; }

// Only when the sun has moved: which points the street itself blocks.
kernel void CacheSunRays(constant GIParams& p         [[buffer(0)]],
                         instance_acceleration_structure tlas [[buffer(8)]],
                         const device uint* voxels    [[buffer(9)]],
                         device uint*       blocked   [[buffer(16)]],
                         uint id [[thread_position_in_grid]]) {
    blocked[id] = BlockedPoints(UnpackVoxel(voxels[id]), 0, MASK_STATIC, p, tlas);
}

// All voxels of the street. Only the dragon can have changed something, so only it is traced.
kernel void LitStatic(constant GIParams& p         [[buffer(0)]],
                      instance_acceleration_structure tlas [[buffer(8)]],
                      const device uint* voxels    [[buffer(9)]],
                      const device uint* colors    [[buffer(10)]],
                      const device uint* blocked   [[buffer(11)]],
                      device uint*       light     [[buffer(16)]],
                      uint id [[thread_position_in_grid]]) {
    const bool lit = IsLit(blocked[id]) && IsLit(BlockedPoints(UnpackVoxel(voxels[id]), blocked[id], MASK_DYNAMIC, p, tlas));
    light[id] = lit ? colors[id] : 0;   // a lit voxel is never 0, its alpha is 1
}

// All voxels near the dragon, also those that no pixel shows: rays can hit them.
kernel void LitDynamic(constant GIParams& p         [[buffer(0)]],
                       instance_acceleration_structure tlas [[buffer(8)]],
                       const device uint* list      [[buffer(9)]],
                       device uint*       state     [[buffer(16)]],   // dragonState
                       uint id [[thread_position_in_grid]]) {
    const uint voxel = list[id];
    state[voxel] = p.frame | (IsLit(BlockedPoints(VoxelFromIndex(voxel, p), 0, MASK_ALL, p, tlas)) ? LIT : 0);
}
