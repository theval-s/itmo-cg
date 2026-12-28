// Which voxels contain geometry. The street once at load, with average colours; the dragon every frame.
#include "common.h"

// Voxels count as this much bigger on each side, in world units. A position rebuilt from
// the depth buffer is up to 0.02 off at 100 units, enough to land in the voxel next door.
constant float MARGIN = 0.02f;

// A triangle in voxel units, and the voxels its bounding box touches.
struct GridTriangle {
    float3 a, b, c;
    float  margin;
    uint3  lo, hi;
};

// From world positions. extra = additional margin in voxels.
static GridTriangle MakeTriangle(float3 a, float3 b, float3 c, float extra, constant GIParams& p) {
    GridTriangle tri;
    tri.a  = (a - p.grid.xyz) / p.grid.w;
    tri.b  = (b - p.grid.xyz) / p.grid.w;
    tri.c  = (c - p.grid.xyz) / p.grid.w;
    tri.margin = MARGIN / p.grid.w + extra;
    tri.lo = uint3(clamp(floor(min3(tri.a, tri.b, tri.c) - tri.margin), 0, p.gridSize - 1));
    tri.hi = uint3(clamp(floor(max3(tri.a, tri.b, tri.c) + tri.margin), 0, p.gridSize - 1));
    return tri;
}

static GridTriangle LoadTriangle(const device Vertex* vertices, uint3 t, constant GIParams& p) {
    return MakeTriangle(vertices[t.x].position, vertices[t.y].position, vertices[t.z].position, 0, p);
}

// Separating axis test, touching counts as overlap (Akenine-Moller 2001).
static bool Overlaps(GridTriangle tri, uint3 voxel) {
    const float  h = 0.5f + tri.margin;
    const float3 center = float3(voxel) + 0.5f;
    const float3 a = tri.a - center, b = tri.b - center, c = tri.c - center;

    if (any(min3(a, b, c) > h) || any(max3(a, b, c) < -h)) return false;   // faces of the voxel
    const float3 normal = cross(b - a, c - a);
    if (abs(dot(normal, a)) > h * dot(abs(normal), 1)) return false;       // plane of the triangle

    const float3 edges[3] = {b - a, c - b, a - c};
    for (int e = 0; e < 3; e++) {
        for (int i = 0; i < 3; i++) {
            float3 unit = 0;
            unit[i] = 1;
            const float3 axis = cross(unit, edges[e]);
            const float3 d = float3(dot(axis, a), dot(axis, b), dot(axis, c));
            const float  r = h * dot(abs(axis), 1);
            if (min3(d.x, d.y, d.z) > r || max3(d.x, d.y, d.z) < -r) return false;
        }
    }
    return true;
}

kernel void MarkVoxels(constant GIParams& p               [[buffer(0)]],
                       const device Vertex*       vertices  [[buffer(8)]],
                       const device packed_uint3* triangles [[buffer(9)]],
                       device atomic_uint*        occupied  [[buffer(16)]],
                       uint id [[thread_position_in_grid]]) {
    const GridTriangle tri = LoadTriangle(vertices, triangles[id], p);
    for (uint z = tri.lo.z; z <= tri.hi.z; z++)
        for (uint y = tri.lo.y; y <= tri.hi.y; y++)
            for (uint x = tri.lo.x; x <= tri.hi.x; x++)
                if (Overlaps(tri, uint3(x, y, z)))
                    atomic_store_explicit(&occupied[VoxelIndex(uint3(x, y, z), p)], 1, memory_order_relaxed);
}

// One linear colour per triangle: the texture at its centre, at the mip whose texel is as big as the triangle.
kernel void TriangleColors(constant uint&             first     [[buffer(1)]],   // first triangle of the submesh
                           const device Vertex*       vertices  [[buffer(8)]],
                           const device packed_uint3* triangles [[buffer(9)]],
                           device uint*               colors    [[buffer(16)]],
                           texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]],
                           uint id [[thread_position_in_grid]]) {
    const uint3  t = triangles[first + id];
    const float2 a = vertices[t.x].uv, b = vertices[t.y].uv, c = vertices[t.z].uv;
    const float2 u = (b - a) * float2(tex.get_width(), tex.get_height());
    const float2 v = (c - a) * float2(tex.get_width(), tex.get_height());
    const float texels = 0.5f * abs(u.x * v.y - u.y * v.x);
    const float mip    = 0.5f * log2(max(texels, 1.f));
    colors[first + id] = pack_float_to_unorm10a2(tex.sample(samp, (a + b + c) / 3, level(mip)));
}

// Adds the colour of each triangle to all its voxels, weighted by its area but at most one voxel face.
// sums: r, g, b, weight per occupied voxel. Floats, because the smallest triangles are far below 1/4096 of a face.
kernel void AddColors(constant GIParams& p                 [[buffer(0)]],
                      const device Vertex*       vertices    [[buffer(8)]],
                      const device packed_uint3* triangles   [[buffer(9)]],
                      const device uint*         colors      [[buffer(10)]],
                      const device uint*         staticIndex [[buffer(11)]],
                      device atomic_float*       sums        [[buffer(16)]],
                      uint id [[thread_position_in_grid]]) {
    const GridTriangle tri = LoadTriangle(vertices, triangles[id], p);
    const float  area   = 0.5f * length(cross(tri.b - tri.a, tri.c - tri.a));   // 1 = a voxel face
    const float  weight = clamp(area, 1e-6f, 1.f);
    const float4 value  = float4(unpack_unorm10a2_to_float(colors[id]).rgb, 1) * weight;
    for (uint z = tri.lo.z; z <= tri.hi.z; z++)
        for (uint y = tri.lo.y; y <= tri.hi.y; y++)
            for (uint x = tri.lo.x; x <= tri.hi.x; x++)
                if (Overlaps(tri, uint3(x, y, z))) {
                    device atomic_float* sum = sums + 4 * staticIndex[VoxelIndex(uint3(x, y, z), p)];
                    for (int i = 0; i < 4; i++) atomic_fetch_add_explicit(&sum[i], value[i], memory_order_relaxed);
                }
}

kernel void AverageColors(const device float4* sums   [[buffer(8)]],
                          device uint*         colors [[buffer(16)]],
                          uint id [[thread_position_in_grid]]) {
    colors[id] = pack_float_to_unorm10a2(float4(sums[id].rgb / sums[id].w, 1));
}

// Every frame: lists the voxels that contain the dragon and all their neighbours, for the lit test. A triangle
// touches the bigger box if it touches one of the 27 voxels around it.
constant float NEIGHBOURS = 1;   // in voxels

// One dispatch per object.
kernel void VoxelizeDynamic(constant GIParams& p               [[buffer(0)]],
                            constant uint&             object    [[buffer(1)]],
                            const device Vertex*       vertices  [[buffer(8)]],
                            const device packed_uint3* triangles [[buffer(9)]],
                            device atomic_uint*        state     [[buffer(16)]],   // dragonState
                            device uint*               list      [[buffer(17)]],
                            device atomic_uint*        args      [[buffer(18)]],
                            uint id [[thread_position_in_grid]]) {
    const uint3 t = triangles[id];
    constant float4x4& world = p.dynamics[object].world;
    const float3 a = (float4(vertices[t.x].position, 1) * world).xyz;
    const float3 b = (float4(vertices[t.y].position, 1) * world).xyz;
    const float3 c = (float4(vertices[t.z].position, 1) * world).xyz;
    const GridTriangle tri = MakeTriangle(a, b, c, NEIGHBOURS, p);
    for (uint z = tri.lo.z; z <= tri.hi.z; z++)
        for (uint y = tri.lo.y; y <= tri.hi.y; y++)
            for (uint x = tri.lo.x; x <= tri.hi.x; x++)
                if (Overlaps(tri, uint3(x, y, z))) {
                    const uint voxel = VoxelIndex(uint3(x, y, z), p);
                    if (atomic_load_explicit(&state[voxel], memory_order_relaxed) == p.frame) continue;   // cheaper than an exchange
                    if (atomic_exchange_explicit(&state[voxel], p.frame, memory_order_relaxed) == p.frame) continue;
                    const uint place = NextPlace(&args[NEAR_ARGS + 6], MAX_DRAGON_VOXELS);
                    if (place != EMPTY) list[place] = voxel;
                }
}
