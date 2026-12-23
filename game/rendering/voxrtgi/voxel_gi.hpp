#pragma once
#include "math.hpp"
#include "rhi/graphics_device.hpp"

namespace val_cg {
    class Game;
    class SceneComponent;
    class LitModelComponent;
    class DirectionalLightComponent;

    // Voxel ray-traced global illumination (CGF 2024, "Dynamic Voxel-Based Global Illumination").
    // Owns every GI resource and pass, and the final lighting pass that uses the result.
    class VoxelGI {
    public:
        VoxelGI(Game* game, SceneComponent* scene, LitModelComponent* dynamicModel, DirectionalLightComponent* sun);

        void Initialize();
        // Fullscreen pass: direct + indirect light, tonemapped into the backbuffer.
        void Lighting();

        math::Float3 skyColor{0.45f, 0.6f, 0.9f};
        unsigned view = 0;

    private:
        // Mirrors GIParams in shaders/metal/voxrtgi/common.h.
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
        };
        void UpdateParams();

        Game*                      game;
        SceneComponent*            scene;
        LitModelComponent*         dynamicModel;
        DirectionalLightComponent* sun;

        rhi::GpuBuffer*   paramsCB     = nullptr;
        rhi::GpuPipeline* lightingPipe = nullptr;
    };
}
