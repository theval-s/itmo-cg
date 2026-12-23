#pragma once
#include "game_component.hpp"
#include "math.hpp"
#include "rhi/rhi_descs.hpp"
#include <vector>

namespace val_cg {
    // VAL_BENCH=file.csv: GPU ms of every pass in every frame, written when the run ends.
    // VAL_BENCH_PATH=walk: the camera walks down the street. =cuts: it jumps to another view every half second.
    class Benchmark : public GameComponent {
    public:
        static constexpr int WARMUP = 200, FRAMES = 1200;   // at 60 fps the dragon needs 1200 frames for one pass

        using GameComponent::GameComponent;
        static void SetDefaults();   // before the Game exists: vsync off, timers on, fixed time step, length of the run
        void Update(float deltaTime) override;
        void DestroyResources() override;

    private:
        struct View { math::Vector3 eye, target; };
        static View Walk(float t);   // t = 0..1
        static View Cuts(int frame);

        int frame = 0;
        std::vector<std::vector<rhi::PassTime>> times;   // one entry per finished frame
    };
}
