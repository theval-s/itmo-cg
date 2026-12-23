// Static ray cache, once at load: what the 128 rays of every voxel face hit in the street.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

// Threads: ray, face, voxel.
kernel void CacheRays(constant GIParams& p          [[buffer(0)]],
                      instance_acceleration_structure tlas [[buffer(8)]],
                      const device uint*   voxels     [[buffer(9)]],
                      const device float4* directions [[buffer(10)]],
                      device uint*         rays       [[buffer(16)]],
                      uint3 id [[thread_position_in_grid]]) {
    const uint   voxel = id.z, slot = id.y * RAYS + id.x;
    const float3 dir   = directions[slot].xyz;
    const ray r(FaceCenter(UnpackVoxel(voxels[voxel]), id.y, p), dir, p.rayStart, p.rayLength);

    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    const auto hit = tracer.intersect(r, tlas, MASK_STATIC);

    uint packed = NO_HIT;
    if (hit.type == intersection_type::triangle) {
        const float3 normal = UnpackNormal(*(const device uint*)hit.primitive_data);   // the street isn't rotated
        packed = PackHit(hit.distance, dot(normal, dir) > 0 ? -normal : normal, p);
    }
    rays[voxel * 6 * RAYS + slot] = packed;
}
