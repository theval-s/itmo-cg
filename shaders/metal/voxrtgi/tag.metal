// Every frame: the list of street voxels that the visible pixels read.
#include "common.h"

// Two indirect dispatches (threads, then group size): one thread per ray, and one per voxel. Then the number of fresh voxels.
kernel void ResetList(device uint* args [[buffer(16)]]) {
    const uint start[13] = {RAYS, 6, 0, RAYS, 1, 1,  0, 1, 1, 64, 1, 1,  0};
    for (uint i = 0; i < 13; i++) args[i] = start[i];
}

// One thread per pixel: adds the up to 8 voxels that trilinear sampling reads there, each once per frame.
kernel void TagVisible(constant GIParams& p           [[buffer(0)]],
                       const device uint*  staticIndex [[buffer(8)]],
                       device atomic_uint* lastFrame   [[buffer(16)]],
                       device uint*        list        [[buffer(17)]],
                       device atomic_uint* args        [[buffer(18)]],
                       depth2d<float>   depthTex [[texture(0)]],
                       texture2d<float> idTex    [[texture(1)]],
                       uint2 px [[thread_position_in_grid]]) {
    const float depth = depthTex.read(px);
    if (depth == 1 || uint(idTex.read(px).r) != p.sceneId) return;

    const float3 pos   = (WorldPosition(float2(px) + 0.5f, depth, p) - p.grid.xyz) / p.grid.w;
    const int3   first = int3(floor(pos - 0.5f));
    for (int i = 0; i < 8; i++) {
        const int3 coord = first + int3(i & 1, i >> 1 & 1, i >> 2);
        if (!InGrid(coord, p)) continue;
        const uint voxel = staticIndex[VoxelIndex(uint3(coord), p)];
        if (voxel != EMPTY) AddToList(voxel, lastFrame, list, args, p);
    }
}
