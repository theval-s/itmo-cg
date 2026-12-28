// Every frame: light that arrives at each face of the listed voxels.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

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

static float3 dynamicRadiance(float3 pos, float3 dir, const device void* primitiveData, uint instance, constant GIParams& p,
                              const device uint* dragonState) {
    constant DynamicObject& object = p.dynamics[instance - 1];
    const float3 normal = DynamicNormal(primitiveData, object);
    const int3 coord = VoxelAt(pos, p);
    const uint state = InGrid(coord, p) ? dragonState[VoxelIndex(uint3(coord), p)] : 0;
    if ((state & ~LIT) != p.frame) return 0;
    const bool fromInside = dot(dir, normal) > 0;   // the ray started in the body, where it is dark
    return rayRadiance(state & LIT && !fromInside ? object.color.rgb : 0, normal, p);
}

// Every thread has the light of one ray, a thread group those of one voxel face. The first thread gets their sum.
static float3 groupSum(float3 light, threadgroup float3* sums, uint simd, uint simdCount) {
    const float3 sum = simd_sum(light);
    if (simd_is_first()) sums[simd] = sum;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    float3 total = 0;
    for (uint i = 0; i < simdCount; i++) total += sums[i];
    return total;
}

static float4 blended(float4 history, float3 light, bool fresh, constant GIParams& p) {
    return float4(mix(history.rgb, light, fresh ? 1 : p.blend), 1);
}

// Does a ray come through the box around a moving object? True if it starts inside.
static bool hitsDragonBox(float3 origin, float3 dir, float end, constant GIParams& p) {
    for (uint i = 0; i < p.dynamicCount; i++) {
        const float3 a = (p.dynamics[i].boxMin.xyz - origin) / dir, b = (p.dynamics[i].boxMax.xyz - origin) / dir;
        const float3 enter = min(a, b), leave = max(a, b);
        if (max(max3(enter.x, enter.y, enter.z), p.rayStart) <= min(min3(leave.x, leave.y, leave.z), end)) return true;
    }
    return false;
}

// The street: only the dragon can have changed what a ray sees, so trace the dragon up to the cached hit.
// Threads: ray, face, list entry. The size of a group says how many of the 128 rays are cast (time split).
kernel void UpdateStatic(constant GIParams& p           [[buffer(0)]],
                         instance_acceleration_structure tlas [[buffer(8)]],
                         const device uint*   list         [[buffer(9)]],
                         const device uint*   voxels       [[buffer(10)]],
                         const device float4* directions   [[buffer(11)]],
                         const device uint*   rays         [[buffer(12)]],
                         const device uint*   staticIndex  [[buffer(13)]],
                         const device uint*   staticLight  [[buffer(14)]],
                         const device uint*   dragonState  [[buffer(15)]],
                         device float4*       history      [[buffer(16)]],
                         uint3 id        [[thread_position_in_grid]],
                         uint3 group     [[threads_per_threadgroup]],
                         uint  simd      [[simdgroup_index_in_threadgroup]],
                         uint  simdCount [[simdgroups_per_threadgroup]]) {
    if (list[id.z] & FRESH && group.x < RAYS) return;   // cast by the second dispatch, with all rays
    const uint   voxel  = list[id.z] & ~FRESH, face = id.y, slot = voxel * 6 + face;
    const float3 origin = FaceCenter(UnpackVoxel(voxels[voxel]), face, p);
    const uint   index  = FirstRay(voxel, group.x, p) + id.x;   // of the ray
    const float3 dir    = directions[face * RAYS + index].xyz;
    const uint   cached = rays[slot * RAYS + index];
    const float  end    = cached == NO_HIT ? p.rayLength : HitDistance(cached, p);

    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    intersector<triangle_data, instancing>::result_type hit;
    hit.type = intersection_type::none;
    if (hitsDragonBox(origin, dir, end, p))   // most rays miss it, and this is cheaper than a trace
        hit = tracer.intersect(ray(origin, dir, p.rayStart, end), tlas, MASK_DYNAMIC);

    float3 light;
    if (hit.type != intersection_type::none)
        light = dynamicRadiance(origin + dir * hit.distance, dir, hit.primitive_data, hit.instance_id, p, dragonState);
    else if (cached == NO_HIT) light = missRadiance(dir, p);
    else light = staticRadiance(origin + dir * end, HitNormal(cached), p, staticIndex, staticLight);

    threadgroup float3 sums[RAYS / 4];   // one per SIMD group, which has at least 4 threads
    light = groupSum(light, sums, simd, simdCount) / group.x;
    if (id.x == 0) history[slot] = blended(history[slot], light, list[id.z] & FRESH, p);
}

// The dragon: it moves, so nothing is cached and every ray goes through the whole scene. Threads: ray, face, list entry.
kernel void UpdateDynamic(constant GIParams& p           [[buffer(0)]],
                          instance_acceleration_structure tlas [[buffer(8)]],
                          const device uint*   list         [[buffer(9)]],
                          const device ushort2* slots       [[buffer(10)]],   // dragonSlots
                          const device float4* directions   [[buffer(11)]],
                          const device float4* lastHistory  [[buffer(12)]],
                          const device uint*   staticIndex  [[buffer(13)]],
                          const device uint*   staticLight  [[buffer(14)]],
                          const device uint*   dragonState  [[buffer(15)]],
                          device float4*       history      [[buffer(16)]],
                          uint3 id        [[thread_position_in_grid]],
                          uint3 group     [[threads_per_threadgroup]],
                          uint  simd      [[simdgroup_index_in_threadgroup]],
                          uint  simdCount [[simdgroups_per_threadgroup]]) {
    const uint   voxel  = list[id.z] & ~FRESH, face = id.y;
    const float3 origin = FaceCenter(VoxelFromIndex(voxel, p), face, p);
    const uint   index  = FirstRay(voxel, group.x, p) + id.x;   // of the ray
    const float3 dir    = directions[face * RAYS + index].xyz;

    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    const auto   hit = tracer.intersect(ray(origin, dir, p.rayStart, p.rayLength), tlas, MASK_ALL);
    const float3 pos = origin + dir * hit.distance;

    float3 light;
    if (hit.type == intersection_type::none) light = missRadiance(dir, p);
    else if (hit.instance_id > 0) light = dynamicRadiance(pos, dir, hit.primitive_data, hit.instance_id, p, dragonState);
    else light = staticRadiance(pos, StaticNormal(hit.primitive_data, dir), p, staticIndex, staticLight);

    threadgroup float3 sums[RAYS / 4];   // one per SIMD group, which has at least 4 threads
    light = groupSum(light, sums, simd, simdCount) / group.x;
    const uint2 slot = uint2(slots[voxel]) * 6 + face;   // in this frame, in the last one
    if (id.x == 0) history[slot.x] = blended(lastHistory[slot.y], light, list[id.z] & FRESH, p);
}

// 3x3x3 Gaussian over the neighbours updated in this frame; older values may be out of date. The street and the dragon
// are filtered separately. Threads: list entry.
kernel void FilterVoxels(constant GIParams& p           [[buffer(0)]],
                         constant uint&       isDynamic   [[buffer(1)]],
                         const device uint*   list        [[buffer(8)]],
                         const device uint*   staticIndex [[buffer(9)]],
                         const device uint*   voxels      [[buffer(10)]],
                         const device float4* history     [[buffer(11)]],
                         const device uint*   lastFrame   [[buffer(12)]],
                         const device ushort2* slots      [[buffer(13)]],   // dragonSlots
                         texture3d<float, access::write> irradiance [[texture(0)]],
                         uint id [[thread_position_in_grid]]) {
    const uint  entry  = list[id] & ~FRESH;
    const uint3 center = isDynamic ? VoxelFromIndex(entry, p) : UnpackVoxel(voxels[entry]);
    float4 sums[6] = {};
    for (int z = -1; z <= 1; z++)
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++) {
                const int3 coord = int3(center) + int3(x, y, z);
                if (!InGrid(coord, p)) continue;
                const uint index = VoxelIndex(uint3(coord), p);
                const uint voxel = isDynamic ? index : staticIndex[index];
                if (voxel == EMPTY || lastFrame[voxel] != p.frame) continue;
                const uint slot = isDynamic ? slots[voxel].x : voxel;
                for (uint face = 0; face < 6; face++)
                    sums[face] += history[slot * 6 + face] * float(8 >> (abs(x) + abs(y) + abs(z)));
            }
    for (uint face = 0; face < 6; face++) {
        const half3 rounded = half3(sums[face].rgb / sums[face].a);   // the texture write itself rounds down
        irradiance.write(float4(float3(rounded), 1), uint3(center.xy, center.z + face * p.gridSize));
    }
}

// Once at load: a = 0 marks voxels without a value.
kernel void ClearIrradiance(texture3d<float, access::write> irradiance [[texture(0)]],
                            uint3 id [[thread_position_in_grid]]) {
    irradiance.write(float4(0), id);
}
