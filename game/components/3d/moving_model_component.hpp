#pragma once
#include "lit_model_component.hpp"
#include <cmath>

namespace val_cg {
    // A model that glides back and forth between two points: a dynamic object of the GI scene.
    class MovingModelComponent : public LitModelComponent {
    public:
        MovingModelComponent(Game* game, const std::string& filePath, math::Vector3 from, math::Vector3 to,
                             float yaw, float scale, float secondsPerPass, math::Float3 color);
        // Another one of the same model on its own path. It uses the buffers of the original, which must be initialized first.
        MovingModelComponent* Copy(math::Vector3 from, math::Vector3 to, float yaw, float scale, math::Float3 color) const;

        void Initialize() override;
        void Update(float deltaTime) override;
        void DrawDepth(rhi::CommandList* cmd) override;
        void DrawDeferred(rhi::CommandList* cmd, rhi::GpuBuffer* gbufferCB) override;

        bool  visible  = true;       // invisible = not in the scene at all, also not for the GI
        bool  paused   = false;
        float time     = 0.f;        // seconds along the path
        float stopTime = INFINITY;   // stands still from then on

    private:
        math::Vector3 from, to;
        math::Float3  color;
        float yaw;
        float secondsPerPass;
        const MovingModelComponent* original = nullptr;   // set in copies
    };
}
