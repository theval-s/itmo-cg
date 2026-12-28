#include <iostream>

#include "components/ball_component.hpp"
#include "components/3d/ball_3d_component.hpp"
#include "components/3d/paddle_3d_component.hpp"
#include "components/3d/planet_component.hpp"
#include "components/3d/model_component.hpp"
#include "components/3d/textured_model_component.hpp"
#include "components/3d/katamari_player_component.hpp"
#include "components/3d/lit_model_component.hpp"
#include "components/3d/lights/directional_light_component.hpp"
#include "components/3d/light_shooter_component.hpp"
#include "components/3d/shadow_map_component.hpp"
#include "components/3d/lights/spot_light_component.hpp"
#include "components/3d/particle_system_component.hpp"
#include "components/3d/moving_model_component.hpp"
#include "components/3d/scene_component.hpp"
#include "rendering/voxrtgi/voxel_gi.hpp"
#include "rendering/voxrtgi/benchmark.hpp"
#include "rendering/voxrtgi/view_switcher.hpp"
#include "rendering/voxrtgi/stats_overlay.hpp"
#include "game/game.hpp"
#include "game/components/paddle_component.hpp"
#include <random>
#include <cstdlib>
#include <string>
#include "game/components/camera_component.hpp"

void GenerateSolarSystem(val_cg::Game* game) {
    val_cg::PlanetComponent* Sun = new val_cg::PlanetComponent(game, 0.f, 0.f, 1.0f, 1.f, {1.f, 0.95f, 0.f, 1.f});
    Sun->MakeLineList({1.f, 0.95f, 0.f, 1.f});
    game->AddComponent(Sun);
    game->AddComponent(new val_cg::PlanetComponent(game, 15.f, 0.5f, 1.f, 0.5f, {1.f, 1.f, 1.f, 1.f}, Sun));

    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist1(0.1f, 1.f);
    std::uniform_real_distribution<float> dist5(0.1f, 5.f);
    val_cg::PlanetComponent *tmp = nullptr;
    for (int i = 0; i < 10; i++) {
        if (i%2 == 1) {
            auto temptemp = new val_cg::PlanetComponent(game, 1.f, 1.f, 1000.f, dist5(gen), {dist1(gen), dist1(gen), dist1(gen), 1}, tmp);
            game->AddComponent(temptemp);
            temptemp->MakeOrbit();
        } else {
            tmp = new val_cg::PlanetComponent(game, i+2.f, dist1(gen) , 1000.f, dist5(gen), {dist1(gen), dist1(gen), dist1(gen), 1}, Sun);
            game->AddComponent(tmp);
            tmp->MakeOrbit();
        }
    }
}

// Katamari scene, grown lab by lab
//   4  terrain + coloured/textured models + player       (forward, unlit)
//   5  + directional light                               (forward Phong)
//   6  + cascaded shadow maps                            (forward CSM)
//   7  + spot light, light shooter                       (deferred G-buffer + lighting)
//   8  + GPU particle fountain                           (deferred + compute)
void GenerateKatamari(val_cg::Game* game, int lab) {
    using namespace val_cg::math;

    struct ModelDef { const char* path; Float4 color; float scale; };
    static constexpr ModelDef defs[] = {
        {"./models/mouse.fbx", {0.8f, 0.7f, 0.6f, 1.f}, 0.004f},
        {"./models/pizza.fbx", {0.9f, 0.6f, 0.1f, 1.f}, 0.7f},
        {"./models/wolf.fbx",  {0.5f, 0.5f, 0.7f, 1.f}, 0.01f},
        {"./models/diamond.obj", {0.f, 0.82f, 1.f, 1.f}, 0.01f},
        {"./models/mushroom/mushroom.obj", {0.5f, 0.25f, 0.25f, 1.f}, 0.2f}
    };

    std::mt19937 gen(std::random_device{}());
    std::uniform_real_distribution<float> posDist(-12.f, 12.f);
    std::uniform_real_distribution<float> scaleMult(0.7f, 1.6f);

    auto* terrain = new val_cg::TerrainComponent(game,
        "./textures/heightmap.png",
        "./textures/terrain_diffuse.png",
        30.f, 30.f, 5.f);
    game->AddComponent(terrain);

    if (lab >= 5) {
        auto* sun = new val_cg::DirectionalLightComponent(game, {1,1.f,0}, {1.f,0.9f,0.8f});
        game->AddLight(sun);
        if (lab >= 6)
            game->SetShadowManager(new val_cg::ShadowMapComponent(game, sun));
    }

    for (int i = 0; i < 25; ++i) {
        const auto& def = defs[i % 5];
        Vector3 pos{posDist(gen), 0.f, posDist(gen)};
        if (pos.Length() < 2.f) { pos.Normalize(); pos *= 2.f; }
        pos.y = terrain->GetHeightAt(pos.x, pos.z);
        float s = def.scale * scaleMult(gen);
        if (i % 5 == 0) {
            game->AddComponent(new val_cg::TexturedModelComponent(
                game, def.path, "./models/mouse_diffuse.png", pos, s));
        } else if (lab < 5) {
            game->AddComponent(new val_cg::ModelComponent(game, def.path, pos, s, def.color));
        } else if (i%5 == 3) {
            game->AddComponent(new val_cg::LitModelComponent(game, "models/diamond.obj", pos, s));
        } else {
            game->AddComponent(new val_cg::LitModelComponent(game, def.path, pos, s));
        }
    }

    auto* player = new val_cg::KatamariPlayerComponent(game);
    player->SetTerrain(terrain);
    game->AddComponent(player);
    game->GetCamera()->SetOrbitTarget(&player->GetPosition(), &player->GetRadius(), 8.f);

    if (lab >= 7) {
        game->AddComponent(new val_cg::LightShooterComponent(game));

        // Spot light pointing straight down over the starting area
        game->AddLight(new val_cg::SpotLightComponent(
            game,
            Vector3{0.f, 6.f, 0.f},   // position: above centre
            Vector3{0.f, -1.f, 0.f},  // direction: straight down
            15.f,   // inner cone half-angle (degrees)
            35.f,   // outer cone half-angle (degrees)
            {0.9f, 0.8f, 1.0f}  // cool white
        ));
    }

    if (lab >= 8) {
        // Particle fountain at the centre of the scene.
        Vector3 fountainPos{0.f, 0.f, 0.f};
        fountainPos.y = terrain->GetHeightAt(fountainPos.x, fountainPos.z);
        game->AddComponent(new val_cg::ParticleSystemComponent(game, fountainPos));
    }
}

// More dragons for the thesis scene (key M or VAL_DRAGONS=n): smaller, in the air above the street.
std::vector<val_cg::MovingModelComponent*> CopyDragons(val_cg::MovingModelComponent* first) {
    using namespace val_cg::math;
    const struct { Vector3 from, to; Float3 color; } flights[val_cg::VoxelGI::MAX_DYNAMIC - 1] = {
        {{-9.f, 13.f, 7.f},   {13.f, 13.f, 15.f},  {0.9f, 0.9f, 0.9f}},
        {{13.f, 17.f, 18.f},  {-4.f, 17.f, 11.f},  {0.08f, 0.2f, 0.9f}},
        {{-14.f, 5.f, 0.f},   {-4.f, 5.f, 12.f},   {0.95f, 0.7f, 0.05f}},
        {{-3.f, 9.f, 6.f},    {12.f, 9.f, 10.f},   {0.1f, 0.7f, 0.15f}},
        {{13.f, 13.f, 20.f},  {-2.f, 13.f, 16.f},  {0.6f, 0.1f, 0.8f}},
        {{-15.f, 10.f, -6.f}, {-9.f, 11.f, 3.f},   {0.05f, 0.7f, 0.8f}},
        {{12.f, 17.f, 13.f},  {-8.f, 15.f, 5.f},   {0.95f, 0.35f, 0.05f}},
    };
    std::vector dragons{first};
    for (const auto& f : flights)
    {
        const float yaw = -0.25f - std::atan2(f.to.z - f.from.z, f.to.x - f.from.x);   // looks where it flies
        dragons.push_back(first->Copy(f.from, f.to, yaw, 3.f, f.color));
    }
    return dragons;
}

// Thesis scene: the Bistro street with moving dragons, lit by the sun and voxel ray-traced GI.
void GenerateVoxRTGI(val_cg::Game* game) {
    using namespace val_cg::math;

    auto* sun = new val_cg::DirectionalLightComponent(game, {-0.53f, 0.63f, 0.56f}, {4.f, 3.7f, 3.2f});
    game->AddLight(sun);
    auto* shadows = new val_cg::ShadowMapComponent(game, sun);
    shadows->SetRange(120.f, 200.f, 100.f);
    game->SetShadowManager(shadows);

    auto* scene = game->AddComponent(new val_cg::SceneComponent(game,
        "./models/voxrtgi/bistro/exterior_scaled_3_tunnel_cover_cut.obj",
        "./models/voxrtgi/bistro/Textures", "./models/voxrtgi/bistro.bin"));
    auto* dragon = game->AddComponent(new val_cg::MovingModelComponent(game,
        "./models/voxrtgi/dragon/dragon_uv_manual_add_2.obj",
        Vector3{-12.5f, 0.75f, 9.6f}, Vector3{34.2f, 0.75f, 27.9f},
        -0.2f * PI, 7.5f, 20.f, {0.9f, 0.08f, 0.06f}));
    if (const char* t = std::getenv("VAL_DRAGON_TIME"))   // stands still where it would be after t seconds
    {
        dragon->time   = static_cast<float>(std::atof(t));
        dragon->paused = true;
    }
    if (const char* t = std::getenv("VAL_DRAGON_STOP"))   // moves from the start and stops after t seconds
        dragon->stopTime = static_cast<float>(std::atof(t));
    const auto dragons = CopyDragons(dragon);
    const char* count  = std::getenv("VAL_DRAGONS");
    for (size_t i = 1; i < dragons.size(); i++)
    {
        game->AddComponent(dragons[i]);
        dragons[i]->visible = count && static_cast<int>(i) < std::atoi(count);
    }

    game->GetCamera()->SetClipPlanes(0.1f, 200.f, PI / 3.f);
    game->GetCamera()->SetMoveSpeed(15.f);
    Vector3 eye{-23.6f, 10.f, -5.9f}, target{5.f, 3.f, 15.f};
    if (const char* c = std::getenv("VAL_CAMERA"))   // "x,y,z,targetX,targetY,targetZ"
        std::sscanf(c, "%f,%f,%f,%f,%f,%f", &eye.x, &eye.y, &eye.z, &target.x, &target.y, &target.z);
    game->GetCamera()->SetPosition(eye);
    game->GetCamera()->LookTowards(target);

    auto* gi = new val_cg::VoxelGI(game, scene, dragons, sun);
    game->SetVoxelGI(gi);
    if (std::getenv("VAL_BENCH")) game->AddComponent(new val_cg::Benchmark(game));
    else
    {
        game->AddComponent(new val_cg::ViewSwitcher(game, gi, dragons));
        game->AddComponent(new val_cg::StatsOverlay(game, gi));
    }
}

// Lab selection: `./itmo_cg.exe <lab>` or env ITMO_LAB=<lab>; default is 8.
//   1      triangle
//   2      pong (3D paddles/ball)      2d  pong (2D, lab 2 first half)
//   3      solar system
//   4..8   Katamari (see GenerateKatamari)
//   voxrtgi  Bistro with ray-traced GI (Metal 4 only)
// Labs 1–6 run the forward path (no RenderingSystem); 7–8 run deferred.
std::string SelectLab(int argc, char** argv) {
    if (argc > 1 && argv[1][0] != '\0') return argv[1];
    if (const char* env = std::getenv("ITMO_LAB"); env && env[0] != '\0') return env;
    return "8";
}

int main(int argc, char** argv) {
    srand(time(NULL));

    const std::string labStr = SelectLab(argc, argv);
    const bool pong3d = (labStr == "3d");
    const int  lab    = pong3d ? 2 : std::atoi(labStr.c_str());
    if (labStr == "voxrtgi") {
        setenv("VAL_METAL4", "1", 1);   // the GI only exists on the Metal 4 backend
        val_cg::Benchmark::SetDefaults();
        auto* game = new val_cg::Game("VoxRTGI", 960, 540, /*deferred*/ true);
        GenerateVoxRTGI(game);
        game->Run();
        delete game;
        return 0;
    }
    if (lab < 1 || lab > 8) {
        std::cerr << "Unknown lab '" << labStr << "' (expected 1..8, 3d or voxrtgi)\n";
        return 1;
    }
    std::cout << "Lab " << labStr << (lab >= 7 ? " (deferred)" : " (forward)") << "\n";

    val_cg::Game* game = new val_cg::Game("Game", 1600, 900, /*deferred*/ lab >= 7);

    switch (lab) {
        case 1:
            game->AddComponent(new val_cg::TriangleComponent(game));
            break;
        case 2:
            if (!pong3d) {
                game->AddComponent(new val_cg::PaddleComponent(game, val_cg::PaddleComponent::Left));
                game->AddComponent(new val_cg::PaddleComponent(game, val_cg::PaddleComponent::Right));
                game->AddComponent(new val_cg::BallComponent(game));
            } else {
                game->GetCamera()->SetPosition({0.f, 0.f, 12.f});
                game->AddComponent(new val_cg::Paddle3DComponent(game, val_cg::Paddle3DComponent::Left));
                game->AddComponent(new val_cg::Paddle3DComponent(game, val_cg::Paddle3DComponent::Right));
                game->AddComponent(new val_cg::Ball3DComponent(game));
            }
            break;
        case 3:
            GenerateSolarSystem(game);
            break;
        default:
            GenerateKatamari(game, lab);
            break;
    }

    game->Run();
    delete game;
    return 0;
}
