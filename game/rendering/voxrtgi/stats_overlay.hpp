#pragma once
#include "game_component.hpp"
#include "rhi/graphics_device.hpp"
#include <vector>

namespace val_cg {
    class VoxelGI;

    // O (or VAL_OVERLAY=1) shows the GPU time of the GI passes, their sum and the rest of the frame, and the GPU memory.
    // Add it last: it draws on top of everything.
    class StatsOverlay : public GameComponent {
    public:
        StatsOverlay(Game* game, VoxelGI* gi) : GameComponent(game), gi(gi) {}
        void Initialize() override;
        void Update(float deltaTime) override;
        void Draw() override;
        void DestroyResources() override {}

    private:
        // Mirrors Panel in shaders/metal/voxrtgi/overlay.metal.
        static constexpr unsigned COLUMNS = 40, ROWS = 26, LINE = 11;
        struct Panel {
            unsigned x = 16, y = 16, scale = 2;
            unsigned marked = 0;   // a bit per line: yellow
            char     text[ROWS][COLUMNS];
        };
        void Show();
        void Clear();
        void WriteText();
        void Print(const char* format, ...);   // one more line of text
        void Mark() { panel.marked |= 1u << line; }   // the next line

        VoxelGI*          gi;
        rhi::GpuPipeline* pipeline = nullptr;
        rhi::GpuBuffer*   panelCB  = nullptr;
        Panel             panel;
        unsigned          line     = 0;
        bool              visible  = false, keyWasDown = false;
        std::vector<rhi::PassTime> sums;   // since the text was last written
        int               frames   = 0;
        float             seconds  = 0.f;
    };
}
