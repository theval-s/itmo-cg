//
// Created by Volkov Sergey on 26/02/2026.
//
#pragma once

#include <chrono>

#include "game_component.hpp"
#include "InputDevice.h"
#include "platform.hpp"
#include "components/camera_component.hpp"
#include "components/3d/lights/light_component.hpp"
#include "../exports.h"

namespace val_cg {
    class ShadowMapComponent;  // forward declaration
    class RenderingSystem;     // forward declaration
    class VoxelGI;             // forward declaration

    class GAMEFRAMEWORK_API Game {
    public:
        std::chrono::steady_clock::time_point StartTime;
        std::chrono::steady_clock::time_point PrevTime;
        float TotalTime = 0;

        std::string Name;
        std::vector<GameComponent*> Components;

        Platform platform;   // OS window + graphics device (host layer)

    public:
        // deferred=false skips the RenderingSystem: every component draws itself in the
        // forward pass (labs 1–6). deferred=true is the Katamari G-buffer + lighting path.
        Game(const char* applicationName="Game", int clientWidth=800, int clientHeight=600,
             bool deferred=true);
        ~Game();

        // Host accessors used by every component — forward to the platform layer.
        rhi::GraphicsDevice* GetDevice()      const { return platform.Device(); }
        rhi::CommandList*    GetCommandList()  const { return platform.CommandList(); }
        int GetWidth()  const { return platform.Width(); }
        int GetHeight() const { return platform.Height(); }
        float GetDeltaTime() const { return deltaTime; }   // seconds since the previous frame
        Display& GetDisplay() const { return platform.Display(); }

        void DestroyResources();
        void Draw();
        void Exit();
        void Run();
        void Update(float deltaTime) const;
        void Initialize();
        void Scored();
        void CreateCamera();
        CameraData GetCameraData() const { return camera->GetCameraData();}
        CameraComponent* GetCamera() const { return camera; }
        bool IsCameraCreated() const { return isCameraCreated; }
        bool IsDebugDrawEnabled() const { return debugDraw; }

        // Register a component and stamp it with a unique object id (for GPU picking).
        // Prefer this over Components.push_back so ids stay unique and stable.
        template <typename T>
        T* AddComponent(T* c) {
            c->objectId = nextObjectId++;
            Components.push_back(c);
            return c;
        }

        void AddLight(LightComponent* l) {
            l->objectId = nextObjectId++;
            Components.push_back(l);
            lightSources.push_back(l);
        }
        //queue to add since those lights are added when loop is active
        void AddLightDeferred(LightComponent* l) const { pendingLights.push_back(l); }
        void FlushPendingLights();
        const std::vector<LightComponent*>& GetLights() const { return lightSources; }

        void SetShadowManager(ShadowMapComponent* sm) { shadowManager = sm; }
        ShadowMapComponent* GetShadowManager() const  { return shadowManager; }

        RenderingSystem* GetRenderingSystem() const { return renderingSystem; }

        // Replaces the per-light lighting pass with ray-traced GI. Game takes ownership.
        void SetVoxelGI(VoxelGI* gi) { voxelGI = gi; }

        InputDevice* InputHandler() const;

    private:
        void UpdateInternal();


    private:
        bool isExitRequested = false;
        float deltaTime = 0.f;
        int score = 0;
        bool isCameraCreated = false;
        bool debugDraw = false;
        int  nextObjectId = 1;   // 0 reserved for "background / nothing" in the id buffer

        // Left-click picking: edge-detect the button and stash the click pixel for Draw().
        bool prevLeftDown = false;
        bool pickPending  = false;
        int  pickX = 0, pickY = 0;

        CameraComponent* camera = nullptr;
        InputDevice* inputDevice = nullptr;
        std::vector<LightComponent*> lightSources;
        mutable std::vector<LightComponent*> pendingLights;
        ShadowMapComponent* shadowManager = nullptr;
        RenderingSystem*    renderingSystem = nullptr;
        VoxelGI*            voxelGI = nullptr;
    };
} // val_cg
