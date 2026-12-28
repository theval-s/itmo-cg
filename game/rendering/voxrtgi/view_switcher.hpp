#pragma once
#include "game_component.hpp"
#include "Keys.h"
#include <unordered_map>
#include <vector>

namespace val_cg {
    class VoxelGI;
    class MovingModelComponent;
    class SunControl;

    // Keyboard control of what voxrtgi shows: 1-9 and 0 pick a view, left / right step through all of them,
    // R changes the rays per frame, M adds a dragon, P stops them all, L lets the mouse move the sun.
    // The window title says what is on.
    class ViewSwitcher : public GameComponent {
    public:
        ViewSwitcher(Game* game, VoxelGI* gi, std::vector<MovingModelComponent*> dragons, SunControl* sun);
        void Update(float deltaTime) override;
        void DestroyResources() override {}

    private:
        bool Pressed(Keys key);   // true only in the frame the key goes down
        void ShowTitle() const;

        VoxelGI* gi;
        std::vector<MovingModelComponent*> dragons;
        SunControl* sun;
        int      current = -1;   // index in VIEWS, -1 before the first frame
        std::unordered_map<Keys, bool> wasDown;
    };
}
