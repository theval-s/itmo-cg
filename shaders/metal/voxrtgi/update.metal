// Every frame: light that arrives at each face of the listed voxels.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

using Tracer = intersector<triangle_data, instancing>;

// Light that a ray brings to the face from its hit. Rays are cosine-distributed, so all count the same (D1).
static float3 rayRadiance(float3 color, float3 normal, constant GIParams& p) {
    if (p.whiteTest) return 1;
    return color * p.sunColor.rgb * saturate(dot(normal, p.sunDir.xyz));
}

static float3 missRadiance(float3 dir, constant GIParams& p) { return p.whiteTest ? 1 : Sky(dir, p); }

// Colour and sun come from the voxel around the hit. A wrong lookup returns 0, also in the white test.
static float3 staticRadiance(float3 pos, float3 normal, constant GIParams& p,
                             const device uint* staticIndex, const device uint* staticLight) {
    const int3 coord = VoxelAt(pos, p);
    const uint voxel = InGrid(coord, p) ? staticIndex[VoxelIndex(uint3(coord), p)] : EMPTY;
    if (voxel == EMPTY) return 0;
    return rayRadiance(unpack_unorm10a2_to_float(staticLight[voxel]).rgb, normal, p);   // 0 if the sun doesn't reach it
}

static float3 dynamicRadiance(float3 pos, float3 dir, float3 normal, constant GIParams& p, const device uint* dynamicFrame) {
    const int3 coord = VoxelAt(pos, p);
    const uint state = InGrid(coord, p) ? dynamicFrame[VoxelIndex(uint3(coord), p)] : 0;
    if ((state & ~LIT) != p.frame) return 0;
    const bool fromInside = dot(dir, normal) > 0;   // the ray started in the body, where it is dark
    return rayRadiance(state & LIT && !fromInside ? p.dynamicColor.rgb : 0, normal, p);
}

static float4 blended(float4 history, float3 light, bool fresh, constant GIParams& p) {
    return float4(mix(history.rgb, light, fresh ? 1 : p.blend), 1);
}

// The street: only the dragon can have changed what a ray sees, so trace the dragon up to the cached hit.
// Threads: face, list entry.
kernel void UpdateStatic(constant GIParams& p           [[buffer(0)]],
                         instance_acceleration_structure tlas [[buffer(8)]],
                         const device uint*   list         [[buffer(9)]],
                         const device uint*   voxels       [[buffer(10)]],
                         const device float4* directions   [[buffer(11)]],
                         const device uint*   rays         [[buffer(12)]],
                         const device uint*   staticIndex  [[buffer(13)]],
                         const device uint*   staticLight  [[buffer(14)]],
                         const device uint*   dynamicFrame [[buffer(15)]],
                         device float4*       history      [[buffer(16)]],
                         uint2 id [[thread_position_in_grid]]) {
    const uint   face   = id.x, voxel = list[id.y] & ~FRESH;
    const uint   slot   = voxel * 6 + face;
    const float3 origin = FaceCenter(UnpackVoxel(voxels[voxel]), face, p);
    Tracer tracer;
    tracer.assume_geometry_type(geometry_type::triangle);

    float3 sum = 0;
    for (uint i = 0; i < RAYS; i++) {
        const uint   cached = rays[slot * RAYS + i];
        const float3 dir    = directions[face * RAYS + i].xyz;
        const float  end    = cached == NO_HIT ? p.rayLength : HitDistance(cached, p);
        const auto   hit    = tracer.intersect(ray(origin, dir, p.rayStart, end), tlas, MASK_DYNAMIC);
        if (hit.type != intersection_type::none)
            sum += dynamicRadiance(origin + dir * hit.distance, dir, DynamicNormal(hit.primitive_data, p), p, dynamicFrame);
        else if (cached == NO_HIT) sum += missRadiance(dir, p);
        else sum += staticRadiance(origin + dir * end, HitNormal(cached), p, staticIndex, staticLight);
    }
    history[slot] = blended(history[slot], sum / RAYS, list[id.y] & FRESH, p);
}

// The dragon: it moves, so nothing is cached and every ray goes through the whole scene. Threads: face, list entry.
kernel void UpdateDynamic(constant GIParams& p           [[buffer(0)]],
                          instance_acceleration_structure tlas [[buffer(8)]],
                          const device uint*   list         [[buffer(9)]],
                          const device float4* directions   [[buffer(11)]],
                          const device uint*   staticIndex  [[buffer(13)]],
                          const device uint*   staticLight  [[buffer(14)]],
                          const device uint*   dynamicFrame [[buffer(15)]],
                          device float4*       history      [[buffer(16)]],
                          uint2 id [[thread_position_in_grid]]) {
    const uint   face   = id.x, voxel = list[id.y] & ~FRESH;
    const uint   slot   = voxel * 6 + face;
    const float3 origin = FaceCenter(VoxelFromIndex(voxel, p), face, p);
    Tracer tracer;
    tracer.assume_geometry_type(geometry_type::triangle);

    float3 sum = 0;
    for (uint i = 0; i < RAYS; i++) {
        const float3 dir = directions[face * RAYS + i].xyz;
        const auto   hit = tracer.intersect(ray(origin, dir, p.rayStart, p.rayLength), tlas, MASK_ALL);
        if (hit.type == intersection_type::none) {
            sum += missRadiance(dir, p);
            continue;
        }
        const float3 pos = origin + dir * hit.distance;
        sum += hit.instance_id == DYNAMIC_ID
                 ? dynamicRadiance(pos, dir, DynamicNormal(hit.primitive_data, p), p, dynamicFrame)
                 : staticRadiance(pos, StaticNormal(hit.primitive_data, dir), p, staticIndex, staticLight);
    }
    history[slot] = blended(history[slot], sum / RAYS, list[id.y] & FRESH, p);
}

// 3x3x3 Gaussian over the neighbours updated in this frame; older values may be out of date. The street and the dragon
// are filtered separately. Threads: face, list entry.
kernel void FilterVoxels(constant GIParams& p           [[buffer(0)]],
                         constant uint&       isDynamic   [[buffer(1)]],
                         const device uint*   list        [[buffer(8)]],
                         const device uint*   staticIndex [[buffer(9)]],
                         const device uint*   voxels      [[buffer(10)]],
                         const device float4* history     [[buffer(11)]],
                         const device uint*   lastFrame   [[buffer(12)]],
                         texture3d<float, access::write> irradiance [[texture(0)]],
                         uint2 id [[thread_position_in_grid]]) {
    const uint  entry  = list[id.y] & ~FRESH;
    const uint3 center = isDynamic ? VoxelFromIndex(entry, p) : UnpackVoxel(voxels[entry]);
    float4 sum = 0;
    for (int z = -1; z <= 1; z++)
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++) {
                const int3 coord = int3(center) + int3(x, y, z);
                if (!InGrid(coord, p)) continue;
                const uint index = VoxelIndex(uint3(coord), p);
                const uint voxel = isDynamic ? index : staticIndex[index];
                if (voxel == EMPTY || (lastFrame[voxel] & ~LIT) != p.frame) continue;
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
