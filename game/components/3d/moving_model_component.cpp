#include "moving_model_component.hpp"
#include <cmath>

namespace val_cg {
    using namespace val_cg::math;

    MovingModelComponent::MovingModelComponent(Game* game, const std::string& filePath, Vector3 from, Vector3 to,
                                               float yaw, float scale, float secondsPerPass, Float3 color)
        : MeshComponent(game), LitModelComponent(game, filePath, from, scale)
        , from(from), to(to), color(color), yaw(yaw), secondsPerPass(secondsPerPass)
    {}

    void MovingModelComponent::Initialize() {
        LitModelComponent::Initialize();
        cbData.matDiffuse = {color.x, color.y, color.z, 0.f};
        Update(0.f);
    }

    void MovingModelComponent::Update(float deltaTime) {
        if (!paused) time = std::fmin(time + deltaTime, stopTime);
        const float phase = std::fmod(time / secondsPerPass, 2.f);        // 0..2
        const float t     = phase < 1.f ? phase : 2.f - phase;            // there and back
        worldPos    = Vector3::Lerp(from, to, t * t * (3.f - 2.f * t));   // slow down at the ends
        worldMatrix = Matrix::CreateScale(scaleVal) * Matrix::CreateRotationY(yaw) * Matrix::CreateTranslation(worldPos);
        MeshComponent::Update(deltaTime);
    }
}
