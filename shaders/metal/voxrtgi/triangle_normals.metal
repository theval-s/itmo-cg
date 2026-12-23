// One packed normal per triangle, stored in the BLAS as primitive data.
#include "common.h"

// Both vertex formats (SceneComponent::Vertex, PhongVertex) are 32 bytes with the position first.
struct Vertex {
    packed_float3 position;
    float         rest[5];
};

kernel void TriangleNormals(const device Vertex*       vertices  [[buffer(8)]],
                            const device packed_uint3* triangles [[buffer(9)]],
                            device uint*               normals   [[buffer(16)]],
                            uint id [[thread_position_in_grid]]) {
    const uint3  t = triangles[id];
    const float3 a = vertices[t.x].position;
    const float3 n = cross(vertices[t.y].position - a, vertices[t.z].position - a);
    normals[id] = PackNormal(any(n != 0) ? n : float3(0, 1, 0));   // zero-area triangles
}
