// Debug views (VAL_GI_VIEW=n), drawn instead of the final image.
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

fragment float4 DebugPS(float4 pos [[position]],
                        constant GIParams& p [[buffer(0)]],
                        instance_acceleration_structure tlas [[buffer(8)]],
                        const device uint* staticIndex [[buffer(9)]],
                        const device uint* voxelColors [[buffer(10)]],
                        const device uint* rayCache    [[buffer(11)]],
                        const device uint* light       [[buffer(12)]],
                        texture2d<float> diffuseTex [[texture(0)]],
                        texture2d<float> normalTex  [[texture(1)]],
                        depth2d<float>   depthTex   [[texture(2)]],
                        texture2d<float> idTex      [[texture(6)]]) {
    const uint2  px    = uint2(pos.xy);
    const float  depth = depthTex.read(px);
    const float3 cam   = p.cameraPos.xyz;
    const float3 worldPos = WorldPosition(pos.xy, depth, p);
    const float3 toPixel  = worldPos - cam;

    if (p.debugView >= 4) {
        if (depth == 1) return float4(0, 0, 0, 1);
        const float3 stored   = diffuseTex.read(px).rgb;
        const bool   isStatic = uint(idTex.read(px).r) == p.sceneId;
        const float3 normal   = normalize(normalTex.read(px).xyz);
        if (p.debugView == 7) return float4(isStatic ? LitView(worldPos, normal, p, tlas, staticIndex, light) : 0, 1);
        return float4(VoxelView(worldPos, normal, isStatic ? stored * stored : stored, isStatic, p,
                                staticIndex, voxelColors, rayCache), 1);
    }

    ray r(cam, normalize(toPixel));
    intersector<triangle_data, instancing, world_space_data> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    const auto hit = tracer.intersect(r, tlas, MASK_ALL);
    const bool found = hit.type == intersection_type::triangle;
    if (depth == 1 || !found) return float4(found, 0, depth < 1, 1);   // red: only the ray hit, blue: only the raster
    const float3 base = float3(0, hit.instance_id == 1 ? 0.15f : 0, 0);   // dark green: the dragon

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
