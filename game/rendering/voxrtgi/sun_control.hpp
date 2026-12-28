#pragma once
#include "game_component.hpp"
#include "math.hpp"

namespace val_cg {
    class DirectionalLightComponent;

    // Moves the sun: while `steering` is on, the mouse turns the sun instead of the camera.
    class SunControl : public GameComponent {
    public:
        SunControl(Game* game, DirectionalLightComponent* sun);
        void Initialize() override;
        void Update(float) override {}
        void DestroyResources() override {}
        void SetSteering(bool on);
        bool Steering() const { return steering; }

    private:
        void SetDirection(float newYaw, float newHeight);

        DirectionalLightComponent* sun;
        bool  steering = false;
        float yaw, height;   // radians, around the vertical axis and above the horizon
    };
}
