#pragma once
#include "lit_model_component.hpp"
#include <cmath>

namespace val_cg {
    // A model that glides back and forth between two points: the dynamic object of the GI scene.
    class MovingModelComponent : public LitModelComponent {
    public:
        MovingModelComponent(Game* game, const std::string& filePath, math::Vector3 from, math::Vector3 to,
                             float yaw, float scale, float secondsPerPass, math::Float3 color);

        void Initialize() override;
        void Update(float deltaTime) override;

        bool  paused   = false;
        float time     = 0.f;        // seconds along the path
        float stopTime = INFINITY;   // stands still from then on

    private:
        math::Vector3 from, to;
        math::Float3  color;
        float yaw;
        float secondsPerPass;
    };
}
