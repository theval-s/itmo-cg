// Every frame: which static voxels the sun reaches.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

// 8 points near the corners of the voxel, one ray each. Lit if at least 4 arrive (the paper's threshold).
// light: colour of a lit voxel (never 0, because its alpha is 1), 0 for a dark one.
kernel void LitVoxels(constant GIParams& p         [[buffer(0)]],
                      instance_acceleration_structure tlas [[buffer(8)]],
                      const device uint* voxels    [[buffer(9)]],
                      const device uint* colors    [[buffer(10)]],
                      device uint*       light     [[buffer(16)]],
                      uint id [[thread_position_in_grid]]) {
    const float3 center = p.grid.xyz + (float3(UnpackVoxel(voxels[id])) + 0.5f) * p.grid.w;
    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    tracer.accept_any_intersection(true);

    uint arrived = 0;
    for (uint i = 0; i < 8; i++) {
        const float3 corner = select(float3(-0.475f), float3(0.475f), bool3(i & 1, i & 2, i & 4));
        const ray r(center + corner * p.grid.w, p.sunDir.xyz, 0.5f * p.grid.w, INFINITY);
        arrived += tracer.intersect(r, tlas, MASK_ALL).type == intersection_type::none;
    }
    light[id] = arrived >= 4 ? colors[id] : 0;
}
