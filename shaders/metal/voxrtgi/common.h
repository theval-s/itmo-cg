// Shared by all VoxRTGI shaders. Must match VoxelGI::Params in voxel_gi.hpp.
#pragma once
#include <metal_stdlib>
using namespace metal;

constant uint MAX_DYNAMIC = 8;   // same in voxel_gi.hpp

// A moving object. "The dragon" in these shaders means all of them: they share their voxels and lists.
struct DynamicObject {
    float4x4 world;
    float4   color;           // one colour per object, linear
    float4   boxMin, boxMax;  // around it, world space
};

struct GIParams {
    float4x4 invViewProj;
    float4x4 view;
    float4x4 lightViewProj[3];
    float4   cascadeSplits;
    float4   cameraPos;
    float4   sunDir;          // towards the sun
    float4   sunColor;
    float4   skyColor;
    uint     width;
    uint     height;
    uint     sceneId;         // object id of the static scene in the G-buffer
    uint     debugView;
    float4   grid;            // xyz = lowest corner, w = size of a voxel
    uint     gridSize;        // voxels per side
    float    rayStart;        // rays from a voxel skip everything nearer than this: half its diagonal (D19)
    float    rayLength;       // diagonal of the grid
    uint     frame;           // starts at 2, see TagVisible
    float    blend;           // share of the new value when it is blended into the history
    uint     giOff;           // constant ambient light instead
    uint     whiteTest;       // every correct ray returns 1, so all irradiance must be 1
    uint     skyLight;        // rays that hit nothing see the sky
    uint     raysPerFrame;    // time split: rays per voxel face and frame, out of 128
    uint     dynamicCount;
    DynamicObject dynamics[MAX_DYNAMIC];
};

// Both vertex formats are 32 bytes with the position first. normal and uv are only right for the street.
struct Vertex {
    packed_float3 position;
    packed_float3 normal;
    packed_float2 uv;
};

// World position of a pixel from its depth.
inline float3 WorldPosition(float2 pixel, float depth, constant GIParams& p) {
    const float2 uv = pixel / float2(p.width, p.height);
    const float4 h = float4(uv * float2(2, -2) + float2(-1, 1), depth, 1) * p.invViewProj;
    return h.xyz / h.w;
}

// Instance masks in the TLAS. instance_id 0 = street, i + 1 = dynamics[i]. Must match VoxelGI::BuildScene.
constant uint MASK_STATIC  = 1;
constant uint MASK_DYNAMIC = 2;
constant uint MASK_ALL     = 3;

// Unit vector <-> two numbers in -1..1 (octahedral mapping).
inline float2 OctEncode(float3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    const float2 folded = (1 - abs(n.yx)) * select(float2(-1), float2(1), n.xy >= 0);
    return n.z >= 0 ? n.xy : folded;
}

inline float3 OctDecode(float2 e) {
    float3 n = float3(e, 1 - abs(e.x) - abs(e.y));
    if (n.z < 0) n.xy = (1 - abs(n.yx)) * select(float2(-1), float2(1), n.xy >= 0);
    return normalize(n);
}

inline uint   PackNormal(float3 n)      { return pack_float_to_snorm2x16(OctEncode(n)); }
inline float3 UnpackNormal(uint packed) { return OctDecode(unpack_snorm2x16_to_float(packed)); }

// ---- Voxel grid ----
constant uint EMPTY = 0xFFFFFFFF;   // staticIndex of a voxel without geometry

inline int3 VoxelAt(float3 worldPos, constant GIParams& p) { return int3(floor((worldPos - p.grid.xyz) / p.grid.w)); }
inline bool InGrid(int3 v, constant GIParams& p)           { return all(v >= 0) && all(v < int(p.gridSize)); }
inline uint VoxelIndex(uint3 v, constant GIParams& p)      { return v.x + p.gridSize * (v.y + p.gridSize * v.z); }
inline uint3 UnpackVoxel(uint packed)                      { return uint3(packed, packed >> 8, packed >> 16) & 0xFF; }
inline uint3 VoxelFromIndex(uint i, constant GIParams& p)  { return uint3(i, i / p.gridSize, i / p.gridSize / p.gridSize) % p.gridSize; }

// ---- Voxel faces and their rays ----
constant uint RAYS = 128;   // per face. Faces are +x -x +y -y +z -z

inline float3 FaceNormal(uint face) {
    float3 n = 0;
    n[face / 2] = face % 2 ? -1 : 1;
    return n;
}

inline uint DominantFace(float3 n) {
    const float3 a = abs(n);
    const uint axis = a.x >= a.y && a.x >= a.z ? 0 : a.y >= a.z ? 1 : 2;
    return axis * 2 + (n[axis] < 0);
}

inline float3 FaceCenter(uint3 voxel, uint face, constant GIParams& p) {
    return p.grid.xyz + (float3(voxel) + 0.5f + 0.5f * FaceNormal(face)) * p.grid.w;
}

// Cached ray: low 16 bits = normal of the hit, high 16 bits = distance / rayLength, 65535 = no hit.
constant uint NO_HIT = 0xFFFFFFFF;

inline uint PackHit(float distance, float3 normal, constant GIParams& p) {
    const uint d = uint(round(saturate(distance / p.rayLength) * 65534));
    return d << 16 | (pack_float_to_snorm4x8(float4(OctEncode(normal), 0, 0)) & 0xFFFF);
}

inline float  HitDistance(uint hit, constant GIParams& p) { return float(hit >> 16) / 65534 * p.rayLength; }
inline float3 HitNormal(uint hit)                         { return OctDecode(unpack_snorm4x8_to_float(hit).xy); }

// Normals of a ray hit in world space. The street can be seen from both sides, so its normal is turned against the ray.
inline float3 StaticNormal(const device void* primitiveData, float3 dir) {
    const float3 n = UnpackNormal(*(const device uint*)primitiveData);
    return dot(n, dir) > 0 ? -n : n;
}
// The dragon is closed: its normals always point out of the body.
inline float3 DynamicNormal(const device void* primitiveData, constant DynamicObject& object) {
    return normalize((float4(UnpackNormal(*(const device uint*)primitiveData), 0) * object.world).xyz);
}

// ---- Light arriving at the voxels ----
// Voxels of the street are numbered (staticIndex), those of the dragon use their index in the grid.
// dragonState: frame in which a voxel was last near the dragon, and LIT. Rays that hit the dragon read it.
constant uint FRESH = 0x80000000;   // in an update list: the voxel has no value from the previous frame
constant uint LIT   = 0x80000000;   // in dragonState: the sun reaches the voxel

// Indirect arguments of all lists, 18 uints each: visible street voxels, visible dragon voxels, all voxels near the dragon.
constant uint LIST_ARGS = 18, DYNAMIC_ARGS = 18, NEAR_ARGS = 36;

// Room in the lists and the history of the dragon. Voxels beyond it get no new light.
constant uint MAX_DRAGON_VOXELS = 65536;   // same in voxel_gi.hpp. At most 65536: dragonSlots has 16 bits

// Takes the next place in a list with room for `size`. EMPTY if it is full.
inline uint NextPlace(device atomic_uint* count, uint size) {
    const uint place = atomic_fetch_add_explicit(count, 1, memory_order_relaxed);
    if (place < size) return place;
    atomic_fetch_sub_explicit(count, 1, memory_order_relaxed);
    return EMPTY;
}

// Adds a voxel to an update list, once per frame, and to freshList if it has no history. args: see ResetLists.
// Returns its place in the list, EMPTY if it is there already or the list is full.
inline uint AddToList(uint voxel, device atomic_uint* lastFrame, device uint* list, device uint* freshList,
                      device atomic_uint* args, uint size, constant GIParams& p) {
    if (atomic_load_explicit(&lastFrame[voxel], memory_order_relaxed) == p.frame) return EMPTY;   // cheaper than an exchange
    const uint last = atomic_exchange_explicit(&lastFrame[voxel], p.frame, memory_order_relaxed);
    if (last == p.frame) return EMPTY;
    const uint place = NextPlace(&args[2], size);
    if (place == EMPTY) {
        atomic_store_explicit(&lastFrame[voxel], 0, memory_order_relaxed);   // not updated after all
        return EMPTY;
    }
    const uint entry = voxel | (last + 1 != p.frame ? FRESH : 0);
    list[place] = entry;
    atomic_fetch_add_explicit(&args[6], 1, memory_order_relaxed);
    if (entry & FRESH) freshList[atomic_fetch_add_explicit(&args[14], 1, memory_order_relaxed)] = entry;
    return place;
}

// Time split: a voxel casts `count` rays in this frame, from this one on. The hash (murmur3) gives neighbours different ones.
inline uint FirstRay(uint voxel, uint count, constant GIParams& p) {
    uint h = voxel;
    h = (h ^ h >> 16) * 0x85ebca6b;
    h = (h ^ h >> 13) * 0xc2b2ae35;
    return (p.frame + (h ^ h >> 16)) * count % RAYS;
}

// Light of a ray that hits nothing. Only above the horizon: rays that start under the street leave through its open underside.
inline float3 Sky(float3 dir, constant GIParams& p) { return p.skyLight && dir.y > 0 ? p.skyColor.rgb : 0; }

// Light arriving at a surface: the 3 faces its normal looks at, weighted with n^2 (adds up to 1).
inline float3 Irradiance(float3 worldPos, float3 normal, texture3d<float> irradiance, constant GIParams& p) {
    constexpr sampler linear(filter::linear);
    const float  size = p.gridSize;
    const float3 pos  = (worldPos - p.grid.xyz) / p.grid.w;
    float3 sum = 0;
    for (uint axis = 0; axis < 3; axis++) {
        const uint   face = axis * 2 + (normal[axis] < 0);
        const float  z    = clamp(pos.z, 0.5f, size - 0.5f) + face * size;   // stay inside the slab of this face
        const float4 s    = irradiance.sample(linear, float3(pos.xy, z) / float3(size, size, size * 6));
        if (s.a > 0) sum += normal[axis] * normal[axis] * s.rgb / s.a;   // a = 0 in empty voxels: leaves them out
    }
    return sum;
}
