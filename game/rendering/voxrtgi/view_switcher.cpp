#include "view_switcher.hpp"
#include "sun_control.hpp"
#include "voxel_gi.hpp"
#include "game.hpp"
#include "components/3d/moving_model_component.hpp"
#include <algorithm>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>

namespace val_cg {
    namespace {
        struct View { const char* name; unsigned view; bool gi = true; };   // view: see VAL_GI_VIEW
        // The first ten are on the keys 1-9 and 0.
        constexpr View VIEWS[] = {
            {"Final image", 0},
            {"Direct light only", 11},
            {"GI off, constant ambient light", 0, false},
            {"Indirect light only", 9},
            {"Indirect light without surface colours", 10},
            {"Voxels with light", 13},
            {"Voxels, colours only", 12},
            {"Surface colours, no light", 4},
            {"Lit voxels against the real sun", 7},
            {"Traced reference (about 1 s per frame, hold the next key)", 8},
            {"Voxel colours on the surface", 5},
            {"Cached ray length", 6},
            {"Ray distance against depth buffer", 1},
            {"Normals: rays left, G-buffer right", 2},
            {"Angle between the normals", 3},
        };
        constexpr int COUNT = std::size(VIEWS);
    }

    ViewSwitcher::ViewSwitcher(Game* game, VoxelGI* gi, std::vector<MovingModelComponent*> dragons, SunControl* sun)
        : GameComponent(game), gi(gi), dragons(std::move(dragons)), sun(sun) {
        std::cout << "[views] left / right = all views, R = rays per frame, M = one more dragon, P = stop the dragons, "
                     "L = the mouse moves the sun, O = times and memory\n";
        for (int i = 0; i < 10; i++) std::cout << "  " << (i + 1) % 10 << "  " << VIEWS[i].name << "\n";
    }

    bool ViewSwitcher::Pressed(Keys key) {
        const bool down = game->InputHandler()->IsKeyDown(key);
        return !std::exchange(wasDown[key], down) && down;
    }

    void ViewSwitcher::Update(float) {
        int next = current;
        if (current < 0)   // start with what the environment variables chose
        {
            next = 0;
            for (int i = 0; i < COUNT; i++) if (VIEWS[i].view == gi->view && VIEWS[i].gi == gi->enabled) next = i;
            current = next;
            ShowTitle();
        }
        for (int i = 0; i < 10; i++)
            if (Pressed(static_cast<Keys>(static_cast<int>(Keys::D0) + (i + 1) % 10))) next = i;
        if (Pressed(Keys::Right)) next = (current + 1) % COUNT;
        if (Pressed(Keys::Left))  next = (current + COUNT - 1) % COUNT;
        if (next != current)
        {
            current     = next;
            gi->view    = VIEWS[current].view;
            gi->enabled = VIEWS[current].gi;
            ShowTitle();
        }
        if (Pressed(Keys::R))
        {
            gi->raysPerFrame = gi->raysPerFrame == 16 ? 128 : gi->raysPerFrame / 2;
            ShowTitle();
        }
        if (Pressed(Keys::L))
        {
            sun->SetSteering(!sun->Steering());
            ShowTitle();
        }
        if (Pressed(Keys::P))
            for (auto* d : dragons) d->paused = !d->paused;
        if (Pressed(Keys::M))   // after the last one it starts again with one
        {
            const auto hidden = std::ranges::find_if(dragons, [](const auto* d) { return !d->visible; });
            if (hidden != dragons.end()) (*hidden)->visible = true;
            else for (size_t i = 1; i < dragons.size(); i++) dragons[i]->visible = false;
        }
    }

    void ViewSwitcher::ShowTitle() const {
        game->Name = std::string("VoxRTGI - ") + VIEWS[current].name + " - " + std::to_string(gi->raysPerFrame) + " rays"
                   + (gi->TemporalDistribution() ? " (TD)" : "")
                   + (sun->Steering() ? " - the mouse moves the sun" : "");
        game->GetDisplay().SetTitle(game->Name.c_str());
    }
}
