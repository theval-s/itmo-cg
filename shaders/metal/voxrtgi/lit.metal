// Every frame: which voxels the sun reaches.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

// 8 points near the corners of the voxel, one ray each. Lit if at least 4 arrive (the paper's threshold).
static bool IsLit(uint3 voxel, constant GIParams& p, instance_acceleration_structure tlas) {
    const float3 center = p.grid.xyz + (float3(voxel) + 0.5f) * p.grid.w;
    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    tracer.accept_any_intersection(true);

    uint arrived = 0;
    for (uint i = 0; i < 8; i++) {
        const float3 corner = select(float3(-0.475f), float3(0.475f), bool3(i & 1, i & 2, i & 4));
        const ray r(center + corner * p.grid.w, p.sunDir.xyz, p.rayStart, INFINITY);
        arrived += tracer.intersect(r, tlas, MASK_ALL).type == intersection_type::none;
    }
    return arrived >= 4;
}

// All voxels of the street.
kernel void LitStatic(constant GIParams& p         [[buffer(0)]],
                      instance_acceleration_structure tlas [[buffer(8)]],
                      const device uint* voxels    [[buffer(9)]],
                      const device uint* colors    [[buffer(10)]],
                      device uint*       light     [[buffer(16)]],
                      uint id [[thread_position_in_grid]]) {
    light[id] = IsLit(UnpackVoxel(voxels[id]), p, tlas) ? colors[id] : 0;   // a lit voxel is never 0, its alpha is 1
}

// The voxels in the dragon's list.
kernel void LitDynamic(constant GIParams& p         [[buffer(0)]],
                       instance_acceleration_structure tlas [[buffer(8)]],
                       const device uint* list      [[buffer(9)]],
                       device uint*       lastFrame [[buffer(16)]],
                       uint id [[thread_position_in_grid]]) {
    const uint voxel = list[id] & ~FRESH;
    lastFrame[voxel] = p.frame | (IsLit(VoxelFromIndex(voxel, p), p, tlas) ? LIT : 0);
}
