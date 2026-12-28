//
// Created by Val on 23.03.2026.
//

#include "math.hpp"
#include "camera_component.hpp"

#include <iostream>
#include <algorithm>
#include <cmath>

#include "game.hpp"

using namespace val_cg::math;

val_cg::CameraComponent::CameraComponent(Game *game): GameComponent(game) {
    cameraRotation = Vector3(0.f, 0.f, 0.f);
    cameraPosition = Vector3(0.f, 0.f, 0.f);
    float aspect = static_cast<float>(game->GetWidth()) / game->GetHeight();
    projMatrix = Matrix::CreatePerspectiveFieldOfView(math::PI_DIV2, aspect, 0.001f, 100.0f);
}

void val_cg::CameraComponent::SetPosition(const Vector3 &position) {
    cameraPosition = position;
}

void val_cg::CameraComponent::SetClipPlanes(float nearZ, float farZ, float fovY) {
    const float aspect = static_cast<float>(game->GetWidth()) / game->GetHeight();
    projMatrix = Matrix::CreatePerspectiveFieldOfView(fovY, aspect, nearZ, farZ);
}

void val_cg::CameraComponent::LookTowards(const Vector3& target) {
    Vector3 d = target - cameraPosition;
    d.Normalize();
    cameraRotation = Vector3(std::asin(d.y), std::atan2(-d.x, -d.z), 0.f);   // forward is -Z
}

void val_cg::CameraComponent::Initialize() {
    GameComponent::Initialize();
    auto input = game->InputHandler();
    if (input) {
        std::cout << "Added delegate subscription\n";
        input->MouseMove.AddLambda([this](const InputDevice::MouseMoveEventArgs& args) {
            this->OnMouseMove(args);
        });
    }
}

void val_cg::CameraComponent::SetOrbitTarget(const Vector3* target, const float* radius = nullptr, float distance = 5.f) {
    orbitTarget = target;
    orbitTargetRadius = radius;
    orbitDistance = distance;
}

void val_cg::CameraComponent::Update(float deltaTime) {
    auto input = game->InputHandler();
    if (!input) return;

    auto rot = Matrix::CreateFromYawPitchRoll(cameraRotation);
    forward = rot.Forward();

    if (orbitTarget) {
        constexpr float zoomSpeed = 5.f;
        if (input->IsKeyDown(Keys::W)) orbitDistance -= zoomSpeed * deltaTime;
        if (input->IsKeyDown(Keys::S)) orbitDistance += zoomSpeed * deltaTime;
        float minDistance = orbitTargetRadius ? (*orbitTargetRadius + 0.3f) : 0.5f;
        orbitDistance = std::max(minDistance, orbitDistance);

        cameraPosition = *orbitTarget - rot.Forward() * orbitDistance;
        viewMatrix = Matrix::CreateLookAt(cameraPosition, *orbitTarget, rot.Up());
        return;
    }

    const float moveSpeed = moveSpeedPerSecond > 0.f ? moveSpeedPerSecond * deltaTime : 0.2f;
    if (input->IsKeyDown(Keys::W)) {
        //std::cout << "camera forward" << cameraPosition.x << " " <<  cameraPosition.y << " " << cameraPosition.z <<"\n";
        cameraPosition += rot.Forward() * moveSpeed;
    }
    if (input->IsKeyDown(Keys::S)) {
        //std::cout << "camera backward" << cameraPosition.x << " " <<  cameraPosition.y << " " << cameraPosition.z <<"\n";
        cameraPosition -= rot.Forward() * moveSpeed;
    }
    if (input->IsKeyDown(Keys::A)) cameraPosition -= rot.Right() * moveSpeed;
    if (input->IsKeyDown(Keys::D)) cameraPosition += rot.Right() * moveSpeed;
    if (input->IsKeyDown(Keys::Space)) cameraPosition += rot.Up() * moveSpeed;
    if (input->IsKeyDown(Keys::LeftShift)) cameraPosition -= rot.Up() * moveSpeed;

    viewMatrix = Matrix::CreateLookAt(cameraPosition, cameraPosition+rot.Forward(),rot.Up());
}

val_cg::CameraData val_cg::CameraComponent::GetCameraData() const {
    return {viewMatrix, projMatrix};
}

void val_cg::CameraComponent::OnMouseMove(const InputDevice::MouseMoveEventArgs &args) {
    if (!mouseLook) return;
    float mouseSpeed = 0.005f;
    //yes, y-x and x-y is right
    cameraRotation.y -= args.Offset.x * mouseSpeed;
    cameraRotation.x = std::clamp(cameraRotation.x - args.Offset.y * mouseSpeed,
                                  -math::PI_DIV2 + 0.01f,
                                   math::PI_DIV2 - 0.01f);
}
