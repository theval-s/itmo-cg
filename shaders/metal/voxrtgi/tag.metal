// Every frame: the lists of voxels that the visible pixels read, one of the street and one of the dragon.
#include "common.h"

// Once per frame, 54 threads. Three indirect dispatches per list (threads, then group size): one thread per ray, one per
// voxel, and all rays of the fresh voxels.
kernel void ResetLists(constant GIParams& p [[buffer(0)]], device uint* args [[buffer(16)]], uint id [[thread_position_in_grid]]) {
    const uint start[LIST_ARGS] = {p.raysPerFrame, 6, 0, p.raysPerFrame, 1, 1,  0, 1, 1, 64, 1, 1,  RAYS, 6, 0, RAYS, 1, 1};
    args[id] = start[id % LIST_ARGS];
}

// One thread per pixel. Trilinear sampling reads up to 8 voxels there: lists those of the street, marks those of the dragon.
kernel void TagVisible(constant GIParams& p           [[buffer(0)]],
                       const device uint*  staticIndex [[buffer(8)]],
                       device atomic_uint* args        [[buffer(16)]],
                       device atomic_uint* lastFrame   [[buffer(17)]],
                       device uint*        list        [[buffer(18)]],
                       device uint*        freshList   [[buffer(19)]],
                       device atomic_uint* dragonSeen  [[buffer(20)]],
                       depth2d<float>   depthTex [[texture(0)]],
                       texture2d<float> idTex    [[texture(1)]],
                       uint2 px [[thread_position_in_grid]]) {
    const float depth = depthTex.read(px);
    if (depth == 1) return;

    const bool   isStatic = uint(idTex.read(px).r) == p.sceneId;
    const float3 pos   = (WorldPosition(float2(px) + 0.5f, depth, p) - p.grid.xyz) / p.grid.w;
    const int3   first = int3(floor(pos - 0.5f));
    for (int i = 0; i < 8; i++) {
        const int3 coord = first + int3(i & 1, i >> 1 & 1, i >> 2);
        if (!InGrid(coord, p)) continue;
        const uint index = VoxelIndex(uint3(coord), p);
        if (!isStatic) atomic_store_explicit(&dragonSeen[index], p.frame, memory_order_relaxed);
        else if (staticIndex[index] != EMPTY) AddToList(staticIndex[index], lastFrame, list, freshList, args, EMPTY, p);   // has room for all
    }
}

// One thread per voxel near the dragon: lists those that pixels read, and their neighbours, which the filter mixes in.
// Without the neighbours the moving dragon flickers.
kernel void TagDragon(constant GIParams& p           [[buffer(0)]],
                      const device uint*  nearList    [[buffer(8)]],
                      const device uint*  dragonSeen  [[buffer(9)]],
                      device atomic_uint* args        [[buffer(16)]],
                      device atomic_uint* lastFrame   [[buffer(17)]],
                      device uint*        list        [[buffer(18)]],
                      device uint*        freshList   [[buffer(19)]],
                      device ushort2*     slots       [[buffer(20)]],   // dragonSlots
                      uint id [[thread_position_in_grid]]) {
    const int3 center = int3(VoxelFromIndex(nearList[id], p));
    bool seen = false;
    for (int i = 0; i < 27; i++) {
        const int3 coord = center + int3(i % 3, i / 3 % 3, i / 9) - 1;
        seen = seen || (InGrid(coord, p) && dragonSeen[VoxelIndex(uint3(coord), p)] == p.frame);
    }
    if (!seen) return;
    const uint voxel = nearList[id];
    const uint place = AddToList(voxel, lastFrame, list, freshList, args + DYNAMIC_ARGS, MAX_DRAGON_VOXELS, p);
    if (place != EMPTY) slots[voxel] = ushort2(place, slots[voxel].x);
}
