#pragma once
#include "math.hpp"
#include "rhi/graphics_device.hpp"
#include <vector>

namespace val_cg {
    class Game;
    class SceneComponent;
    class MovingModelComponent;
    class LitMeshComponent;
    class DirectionalLightComponent;

    // Voxel ray-traced global illumination (CGF 2024, "Dynamic Voxel-Based Global Illumination").
    // Owns every GI resource and pass, and the final lighting pass that uses the result.
    class VoxelGI {
    public:
        static constexpr unsigned MAX_DYNAMIC = 8;   // moving objects, same in common.h
        VoxelGI(Game* game, SceneComponent* scene, std::vector<MovingModelComponent*> movers, DirectionalLightComponent* sun);

        void Initialize();
        // Every frame, after the G-buffer: light that arrives at the visible voxels.
        void UpdateIrradiance();
        // Fullscreen pass: direct + indirect light, tonemapped into the backbuffer.
        void Lighting();

        math::Float3 skyColor{0.45f, 0.6f, 0.9f};
        unsigned view      = 0;       // VAL_GI_VIEW: 0 = final image, 1-8, 12 and 13 in debug.metal, 9-11 in lighting.metal
        bool     enabled   = true;    // VAL_GI=0: constant ambient light
        bool     whiteTest = false;   // VAL_GI_WHITE=1: every correct ray returns 1, so all irradiance must be 1
        bool     skyLight  = true;    // VAL_GI_SKY=0: rays that hit nothing return 0, like the paper (D21)
        unsigned GridSize() const { return gridSize; }
        bool TemporalDistribution() const { return raysPerFrame < RAYS; }   // a face casts its rays over several frames
        struct MemoryUse { const char* name; size_t bytes; };
        std::vector<MemoryUse> memory;   // GPU memory by purpose, filled by Initialize
        unsigned raysPerFrame = 32;   // VAL_GI_RAYS: rays per voxel face and frame, 128 (all), 64, 32 or 16

    private:
        // Mirror DynamicObject and GIParams in shaders/metal/voxrtgi/common.h.
        struct DynamicObject {
            math::Matrix world;
            math::Float4 color;
            math::Float4 boxMin, boxMax;
        };
        struct Params {
            math::Matrix invViewProj;
            math::Matrix view;
            math::Matrix lightViewProj[3];
            math::Float4 cascadeSplits;
            math::Float4 cameraPos;
            math::Float4 sunDir;
            math::Float4 sunColor;
            math::Float4 skyColor;
            unsigned     width;
            unsigned     height;
            unsigned     sceneId;
            unsigned     debugView;
            math::Float4 grid;         // lowest corner, size of a voxel
            unsigned     gridSize;
            float        rayStart;
            float        rayLength;
            unsigned     frame;
            float        blend;
            unsigned     giOff;
            unsigned     whiteTest;
            unsigned     skyLight;
            unsigned     raysPerFrame;
            unsigned     dynamicCount;
            unsigned     padding[2];
            DynamicObject dynamics[MAX_DYNAMIC];
        };
        void UpdateParams();
        rhi::GpuBuffer* CreateGpuBuffer(size_t count, unsigned stride);   // GPU-only, zeroed
        rhi::GpuBuffer* CreateReadback(size_t bytes);
        void VoxelizeStatic();   // occupied voxels and their colours
        void CacheStaticRays();
        rhi::GpuAccelerationStructure* CreateBLAS(const LitMeshComponent& mesh);
        void BuildScene();   // TLAS with the moving objects where they are now
        void CreateIrradiance();   // everything below "Rewritten every frame"
        void VoxelizeDynamic();   // lists the voxels in and around the dragon
        void FindLitVoxels();
        void TagVisibleVoxels();
        void UpdateVoxels();   // new irradiance, blended into the history
        struct VoxelSet;
        void CastRays(const VoxelSet& set);   // time split: raysPerFrame rays per face, all 128 for fresh voxels
        void FilterVoxels();
        void PrintCounts();      // VAL_GI_COUNTS
        void DumpIrradiance();   // VAL_GI_DUMP

        Game*                      game;
        SceneComponent*            scene;
        DirectionalLightComponent* sun;

        rhi::GpuBuffer*   paramsCB     = nullptr;
        rhi::GpuPipeline* lightingPipe = nullptr;
        rhi::GpuPipeline* debugPipe    = nullptr;

        rhi::GpuAccelerationStructure* staticBLAS  = nullptr;
        rhi::GpuAccelerationStructure* tlas        = nullptr;
        // Moving objects. "Dragon" in the names below means all visible ones: they share their voxels and lists.
        struct Mover {
            MovingModelComponent*          model;
            rhi::GpuAccelerationStructure* blas = nullptr;   // one for all that share a mesh
            math::BoundingBox              box;              // without the world matrix
        };
        std::vector<Mover>        movers;
        std::vector<const Mover*> visible;   // in this frame. instance_id - 1 in the shaders

        // ---- Static voxels: a cube of gridSize^3, V of them occupied ----
        static constexpr unsigned FACES = 6, RAYS = 128;   // RAYS: same in common.h
        unsigned      gridSize   = 128;   // VAL_GI_VOXELS
        unsigned      voxelCount = 0;     // V
        float         voxelSize  = 0.f;
        math::Vector3 gridMin;

        rhi::GpuBuffer* dispatchCB    = nullptr;   // one uint: first element of this dispatch
        rhi::GpuBuffer* staticIndex   = nullptr;   // gridSize^3: number of the voxel, 0xFFFFFFFF = empty
        rhi::GpuBuffer* staticVoxels  = nullptr;   // V: packed coordinates
        rhi::GpuBuffer* staticColors  = nullptr;   // V: linear rgb10a2
        rhi::GpuBuffer* rayDirections = nullptr;   // 6 * 128 float4, world space
        rhi::GpuBuffer* staticRays    = nullptr;   // V * 6 * 128: packed hits

        // ---- Rewritten every frame ----
        // The voxels of the street have a number (V of them), those of the dragon use their index in the grid (gridSize^3).
        // The dragon fills few of them, so its lists and history only have room for MAX_DRAGON_VOXELS.
        static constexpr unsigned MAX_DRAGON_VOXELS = 65536;   // same in common.h
        struct VoxelSet {
            rhi::GpuBuffer*  lastFrame  = nullptr;   // per voxel: frame of its last update
            rhi::GpuBuffer*  list       = nullptr;   // voxels to update: those that visible pixels read (dragon: and their neighbours). Highest bit = no history
            rhi::GpuBuffer*  freshList  = nullptr;   // those of them without history
            unsigned         args       = 0;         // where its indirect arguments start in listArgs, in bytes
            rhi::GpuBuffer*  history    = nullptr;   // 6 float4 per voxel: irradiance per face. Dragon: in the order of its list
            rhi::GpuTexture* irradiance = nullptr;   // filtered, N x N x 6N: the faces stacked in z, a = 0 in empty voxels
        };
        VoxelSet        statics, dynamics;
        rhi::GpuBuffer* listArgs    = nullptr;   // 3 x 18 uints: indirect arguments of statics, dynamics and dragonList, see ResetLists
        unsigned        frame       = 1;
        rhi::GpuBuffer* staticLight = nullptr;   // V: colour of the voxel if the sun reaches it, otherwise 0
        rhi::GpuBuffer* sunBlocked  = nullptr;   // V: bit per point of the lit test that the street hides from the sun
        math::Float4    cachedSun{};             // direction sunBlocked belongs to
        // All voxels in and around the dragon, visible or not, because rays hit them too.
        rhi::GpuBuffer* dragonState = nullptr;   // gridSize^3: frame in which the voxel was last listed, highest bit = the sun reaches it
        rhi::GpuBuffer* dragonList  = nullptr;
        rhi::GpuBuffer* dragonSeen  = nullptr;   // gridSize^3: frame in which a pixel of the dragon last read the voxel
        rhi::GpuBuffer* dragonSlots = nullptr;   // gridSize^3: place in dynamics.list, two shorts: when last listed, and before that
        rhi::GpuBuffer* lastHistory = nullptr;   // dynamics.history of the frame before, swapped with it in every frame

        // ---- Only for VAL_GI_DUMP and VAL_GI_COUNTS ----
        rhi::GpuBuffer* dump        = nullptr;   // float4 per pixel
        rhi::GpuBuffer* dumpStaging = nullptr;
        rhi::GpuBuffer* argsStaging = nullptr;
    };
}
