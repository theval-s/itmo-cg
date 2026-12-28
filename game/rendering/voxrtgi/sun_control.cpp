#include "sun_control.hpp"
#include "game.hpp"
#include "components/3d/lights/directional_light_component.hpp"
#include <algorithm>
#include <cmath>

namespace val_cg {
    using namespace val_cg::math;

    SunControl::SunControl(Game* game, DirectionalLightComponent* sun) : GameComponent(game), sun(sun) {
        Vector3 d(sun->direction);
        d.Normalize();
        yaw    = std::atan2(d.x, d.z);
        height = std::asin(d.y);
    }

    void SunControl::Initialize() {
        game->InputHandler()->MouseMove.AddLambda([this](const InputDevice::MouseMoveEventArgs& args) {
            if (steering) SetDirection(yaw - args.Offset.x * 0.005f, height - args.Offset.y * 0.005f);   // as fast as the camera
        });
    }

    void SunControl::SetSteering(bool on) {
        steering = on;
        game->GetCamera()->SetMouseLook(!on);
    }

    void SunControl::SetDirection(float newYaw, float newHeight) {
        yaw    = newYaw;
        height = std::clamp(newHeight, 0.09f, 1.55f);   // 5 to 89 degrees: from below it would shine through the open ground
        sun->direction = {std::cos(height) * std::sin(yaw), std::sin(height), std::cos(height) * std::cos(yaw)};
    }
}
