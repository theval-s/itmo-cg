// Debug views (VAL_GI_VIEW=n), drawn instead of the final image.
#include "common.h"
#include <metal_raytracing>
using namespace raytracing;

fragment float4 DebugPS(float4 pos [[position]],
                        constant GIParams& p [[buffer(0)]],
                        instance_acceleration_structure tlas [[buffer(8)]],
                        texture2d<float> normalTex [[texture(1)]],
                        depth2d<float>   depthTex  [[texture(2)]]) {
    const uint2  px    = uint2(pos.xy);
    const float  depth = depthTex.read(px);
    const float3 cam   = p.cameraPos.xyz;
    const float3 toPixel = WorldPosition(pos.xy, depth, p) - cam;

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
