// Debug views 1 to 8, 12 and 13 (VAL_GI_VIEW=n), drawn instead of the final image. 9 to 11 are in lighting.metal.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

// Views of the voxel data. Magenta = the street is in an empty voxel, which must never happen.
static float3 VoxelView(float3 worldPos, float3 normal, float3 albedo, bool isStatic, constant GIParams& p,
                        const device uint* staticIndex, const device uint* voxelColors, const device uint* rayCache) {
    // 4: plain colour of the surface, to compare with 5
    if (p.debugView == 4 || !isStatic) return pow(albedo, 1 / 2.2f);

    const int3 coord = VoxelAt(worldPos, p);
    const uint voxel = InGrid(coord, p) ? staticIndex[VoxelIndex(uint3(coord), p)] : EMPTY;
    if (voxel == EMPTY) return float3(1, 0, 1);

    // 5: colour of the voxel
    if (p.debugView == 5) return pow(unpack_unorm10a2_to_float(voxelColors[voxel]).rgb, 1 / 2.2f);

    // 6: average cached hit distance of the voxel face that looks the same way. White = 20 units or more, or no hit.
    const device uint* hits = rayCache + (voxel * 6 + DominantFace(normal)) * RAYS;
    float sum = 0;
    for (uint i = 0; i < RAYS; i++) sum += hits[i] == NO_HIT ? 1 : min(HitDistance(hits[i], p) / 20, 1.f);
    return sum / RAYS;
}

// 7: lit voxels against the sun on the surface itself. Yellow = both lit, black = both dark, red = only the voxel,
// green = only the surface. Grey = the surface faces away from the sun, so its shadow doesn't matter.
static float3 LitView(float3 worldPos, float3 normal, constant GIParams& p, instance_acceleration_structure tlas,
                      const device uint* staticIndex, const device uint* light) {
    if (dot(normal, p.sunDir.xyz) <= 0) return 0.2f;
    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    tracer.accept_any_intersection(true);
    const ray r(worldPos + normal * 0.02f, p.sunDir.xyz);
    const bool surfaceLit = tracer.intersect(r, tlas, MASK_ALL).type == intersection_type::none;
    const uint voxel = staticIndex[VoxelIndex(uint3(VoxelAt(worldPos, p)), p)];
    return float3(light[voxel] != 0, surfaceLit, 0);
}

// 8: what the irradiance should be: rays from the pixel itself and a shadow ray from each hit. Only the colour of the
// street comes from the voxels. Slow, only for comparison.
static float3 Reference(float3 worldPos, float3 normal, uint2 px, constant GIParams& p, instance_acceleration_structure tlas,
                        const device uint* staticIndex, const device uint* voxelColors) {
    constexpr uint COUNT = 256;
    const float3 t = normalize(abs(normal.x) > 0.5f ? cross(normal, float3(0, 1, 0)) : cross(normal, float3(1, 0, 0)));
    const float3 b = cross(normal, t);
    const float2 shift = fract(sin(float2(dot(float2(px), float2(12.9898f, 78.233f)), dot(float2(px), float2(39.346f, 11.135f)))) * 43758.5453f);
    intersector<triangle_data, instancing> nearest, any;
    nearest.assume_geometry_type(geometry_type::triangle);
    any.assume_geometry_type(geometry_type::triangle);
    any.accept_any_intersection(true);

    float3 sum = 0;
    for (uint i = 0; i < COUNT; i++) {
        const float2 u = fract(shift + float(i) * float2(0.7548776662f, 0.5698402910f));   // R2 sequence
        const float  angle = 2 * M_PI_F * u.y;
        const float3 dir = sqrt(u.x) * (cos(angle) * t + sin(angle) * b) + sqrt(1 - u.x) * normal;
        const ray r(worldPos + normal * 0.02f, dir);
        const auto hit = nearest.intersect(r, tlas, MASK_ALL);
        if (hit.type == intersection_type::none) {
            sum += Sky(dir, p);
            continue;
        }
        const bool   isDynamic = hit.instance_id > 0;
        const float3 n   = isDynamic ? DynamicNormal(hit.primitive_data, p.dynamics[hit.instance_id - 1]) : StaticNormal(hit.primitive_data, dir);
        const float  sun = dot(n, p.sunDir.xyz);
        const float3 pos = r.origin + dir * hit.distance;
        if (sun <= 0 || any.intersect(ray(pos + n * 0.02f, p.sunDir.xyz), tlas, MASK_ALL).type != intersection_type::none) continue;
        if (isDynamic) {
            sum += p.dynamics[hit.instance_id - 1].color.rgb * p.sunColor.rgb * sun;
            continue;
        }
        const uint voxel = staticIndex[VoxelIndex(uint3(VoxelAt(pos, p)), p)];
        if (voxel != EMPTY) sum += unpack_unorm10a2_to_float(voxelColors[voxel]).rgb * p.sunColor.rgb * sun;
    }
    return sum / COUNT;
}

// Does the dragon fill this voxel? dragonState also has all voxels around it, so its own ones have no neighbour outside.
static bool IsDragon(int3 voxel, constant GIParams& p, const device uint* dragonState) {
    for (int i = 0; i < 27; i++) {
        const int3 v = voxel + int3(i % 3, i / 3 % 3, i / 9) - 1;
        if (!InGrid(v, p) || (dragonState[VoxelIndex(uint3(v), p)] & ~LIT) != p.frame) return false;
    }
    return true;
}

// Colour of the object in a voxel. Voxels don't store it, so take the box with the nearest centre.
static float3 DragonColor(int3 voxel, constant GIParams& p) {
    const float3 pos = p.grid.xyz + (float3(voxel) + 0.5f) * p.grid.w;
    float3 color = 0;
    float  nearest = INFINITY;
    for (uint i = 0; i < p.dynamicCount; i++) {
        const float3 lo = p.dynamics[i].boxMin.xyz, hi = p.dynamics[i].boxMax.xyz;
        const float  d  = length((pos - 0.5f * (lo + hi)) / (hi - lo));
        if (d < nearest) { nearest = d; color = p.dynamics[i].color.rgb; }
    }
    return color;
}

// 12 and 13: the voxels themselves as cubes, found by walking through the grid from the camera.
// 12: only their colours. 13: with the sun and the indirect light they store.
static float3 CubeView(float3 dir, constant GIParams& p, const device uint* staticIndex, const device uint* voxelColors,
                       const device uint* light, const device uint* dragonState,
                       texture3d<float> staticIrradiance, texture3d<float> dynamicIrradiance) {
    dir = select(dir, float3(1e-6f), abs(dir) < 1e-6f);
    const float3 pos   = (p.cameraPos.xyz - p.grid.xyz) / p.grid.w;   // in voxels, like all distances here
    const float3 perVoxel = abs(1 / dir);
    const float3 enter = min(-pos / dir, (p.gridSize - pos) / dir), leave = max(-pos / dir, (p.gridSize - pos) / dir);
    float t = max(0.f, max3(enter.x, enter.y, enter.z));
    if (t >= min3(leave.x, leave.y, leave.z)) return p.skyColor.rgb;

    const int3 step = int3(sign(dir));
    int3   voxel = clamp(int3(floor(pos + dir * t)), 0, int(p.gridSize) - 1);
    float3 next  = (float3(voxel) + float3(step > 0) - pos) / dir;   // distance to the next voxel on each axis
    uint   axis  = enter.x >= enter.y && enter.x >= enter.z ? 0 : enter.y >= enter.z ? 1 : 2;
    while (InGrid(voxel, p)) {
        const uint index  = VoxelIndex(uint3(voxel), p);
        const uint number = staticIndex[index];
        const bool dragon = IsDragon(voxel, p, dragonState);
        if (t > 0 && (dragon || number != EMPTY)) {   // t = 0: the camera is inside this voxel
            const uint   face  = axis * 2 + (step[axis] > 0);
            const float3 color = dragon ? DragonColor(voxel, p) : unpack_unorm10a2_to_float(voxelColors[number]).rgb;
            if (p.debugView == 12) return color * (axis == 1 ? 1.f : axis == 0 ? 0.7f : 0.5f);   // so that the faces differ
            const bool   lit = dragon ? (dragonState[index] & LIT) != 0 : light[number] != 0;
            const uint3  at(voxel.x, voxel.y, voxel.z + face * p.gridSize);
            const float3 indirect = dragon ? dynamicIrradiance.read(at).rgb : staticIrradiance.read(at).rgb;
            return color * (lit * saturate(dot(FaceNormal(face), p.sunDir.xyz)) * p.sunColor.rgb + indirect);
        }
        axis = next.x < next.y && next.x < next.z ? 0 : next.y < next.z ? 1 : 2;
        t = next[axis];
        voxel[axis] += step[axis];
        next[axis]  += perVoxel[axis];
    }
    return p.skyColor.rgb;
}

// VAL_GI_DUMP: irradiance of every pixel (the reference in view 8).
// w = number of the voxel + 1 on the street, -(index in the grid + 1) on the dragon, 0 = sky.
kernel void DumpIrradiance(constant GIParams& p [[buffer(0)]],
                           instance_acceleration_structure tlas [[buffer(8)]],
                           const device uint* staticIndex [[buffer(9)]],
                           const device uint* voxelColors [[buffer(10)]],
                           device float4*     result      [[buffer(16)]],
                           texture2d<float> normalTex  [[texture(1)]],
                           depth2d<float>   depthTex   [[texture(2)]],
                           texture2d<float> idTex      [[texture(6)]],
                           texture3d<float> staticIrradiance  [[texture(7)]],
                           texture3d<float> dynamicIrradiance [[texture(8)]],
                           uint2 px [[thread_position_in_grid]]) {
    const float depth = depthTex.read(px);
    float4 e = 0;
    if (depth < 1) {
        const bool   isStatic = uint(idTex.read(px).r) == p.sceneId;
        const float3 worldPos = WorldPosition(float2(px) + 0.5f, depth, p);
        const float3 normal   = normalize(normalTex.read(px).xyz);
        e.rgb = p.debugView == 8 ? Reference(worldPos, normal, px, p, tlas, staticIndex, voxelColors)
              : isStatic         ? Irradiance(worldPos, normal, staticIrradiance, p)
                                 : Irradiance(worldPos, normal, dynamicIrradiance, p);
        const uint index = VoxelIndex(uint3(VoxelAt(worldPos, p)), p);
        e.w = isStatic ? float(staticIndex[index]) + 1 : -float(index) - 1;
    }
    result[px.y * p.width + px.x] = e;
}

fragment float4 DebugPS(float4 pos [[position]],
                        constant GIParams& p [[buffer(0)]],
                        instance_acceleration_structure tlas [[buffer(8)]],
                        const device uint* staticIndex [[buffer(9)]],
                        const device uint* voxelColors [[buffer(10)]],
                        const device uint* rayCache    [[buffer(11)]],
                        const device uint* light       [[buffer(12)]],
                        const device uint* dragonState [[buffer(13)]],
                        texture2d<float> diffuseTex [[texture(0)]],
                        texture2d<float> normalTex  [[texture(1)]],
                        depth2d<float>   depthTex   [[texture(2)]],
                        texture2d<float> idTex      [[texture(6)]],
                        texture3d<float> staticIrradiance  [[texture(7)]],
                        texture3d<float> dynamicIrradiance [[texture(8)]]) {
    const uint2  px    = uint2(pos.xy);
    const float  depth = depthTex.read(px);
    const float3 cam   = p.cameraPos.xyz;
    const float3 worldPos = WorldPosition(pos.xy, depth, p);
    const float3 toPixel  = worldPos - cam;

    if (p.debugView >= 12) {
        const float3 color = CubeView(normalize(toPixel), p, staticIndex, voxelColors, light, dragonState,
                                      staticIrradiance, dynamicIrradiance);
        return float4(pow(p.debugView == 13 ? 1 - exp(-color) : color, 1 / 2.2f), 1);
    }
    if (p.debugView >= 4) {
        if (depth == 1) return float4(0, 0, 0, 1);
        const float3 stored   = diffuseTex.read(px).rgb;
        const bool   isStatic = uint(idTex.read(px).r) == p.sceneId;
        const float3 normal   = normalize(normalTex.read(px).xyz);
        if (p.debugView == 7) return float4(isStatic ? LitView(worldPos, normal, p, tlas, staticIndex, light) : 0, 1);
        if (p.debugView == 8)
            return float4(pow(1 - exp(-Reference(worldPos, normal, px, p, tlas, staticIndex, voxelColors)), 1 / 2.2f), 1);
        return float4(VoxelView(worldPos, normal, isStatic ? stored * stored : stored, isStatic, p,
                                staticIndex, voxelColors, rayCache), 1);
    }

    ray r(cam, normalize(toPixel));
    intersector<triangle_data, instancing, world_space_data> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    const auto hit = tracer.intersect(r, tlas, MASK_ALL);
    const bool found = hit.type == intersection_type::triangle;
    if (depth == 1 || !found) return float4(found, 0, depth < 1, 1);   // red: only the ray hit, blue: only the raster
    const float3 base = float3(0, hit.instance_id > 0 ? 0.15f : 0, 0);   // dark green: the dragon

    // 1: ray distance against depth buffer. Black = equal, red = ray is nearer, blue = farther, full colour from 1%.
    if (p.debugView == 1) {
        const float error = (length(toPixel) - hit.distance) / length(toPixel) * 100;
        return float4(base + saturate(float3(error, 0, -error)), 1);
    }

    float3 rayNormal = UnpackNormal(*(const device uint*)hit.primitive_data);
    rayNormal = normalize(hit.object_to_world_transform * float4(rayNormal, 0));
    if (dot(rayNormal, r.direction) > 0) rayNormal = -rayNormal;   // triangles have two sides
    const float3 rasterNormal = normalTex.read(px).xyz;

    // 2: normals, left half from the ray hits (flat per triangle), right half from the G-buffer.
    if (p.debugView == 2) return float4((pos.x < p.width / 2 ? rayNormal : rasterNormal) * 0.5f + 0.5f, 1);

    // 3: angle between the two. Black = equal, white = 90 degrees or more.
    const float angle = acos(clamp(dot(rayNormal, rasterNormal), 0.f, 1.f)) / M_PI_2_F;
    return float4(max(base, angle), 1);
}
