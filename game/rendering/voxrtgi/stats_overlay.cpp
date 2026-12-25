#include "stats_overlay.hpp"
#include "voxel_gi.hpp"
#include "game.hpp"
#include "Keys.h"
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace val_cg {
    namespace {
        struct Pass { const char* timer; const char* label; };
        constexpr Pass GI_PASSES[] = {
            {"tlas",            "ray scene (TLAS)"},
            {"voxelize dragon", "voxelize dragon"},
            {"lit test",        "sunlit voxels"},
            {"visible voxels",  "find visible voxels"},
            {"update static",   "rays, street voxels"},
            {"update dynamic",  "rays, dragon voxels"},
            {"filter",          "filter"},
        };
    }

    void StatsOverlay::Initialize() {
        auto* dev = game->GetDevice();
        static constexpr const char* SHADER = "./shaders/metal/voxrtgi/overlay.metal";
        rhi::PipelineDesc pd;
        pd.vs = dev->CreateShader(SHADER, "OverlayVS", rhi::ShaderStage::Vertex);
        pd.ps = dev->CreateShader(SHADER, "OverlayPS", rhi::ShaderStage::Pixel);
        pd.raster.cull      = rhi::CullMode::None;
        pd.depth.depthTest  = false;
        pd.depth.depthWrite = false;
        pd.blend.enable     = true;
        pd.blend.srcColor   = rhi::BlendFactor::SrcAlpha;
        pd.blend.dstColor   = rhi::BlendFactor::InvSrcAlpha;
        pipeline = dev->CreatePipeline(pd);
        panelCB  = dev->CreateBuffer({rhi::BufferType::Constant, sizeof(Panel), /*dynamic*/true});
        if (const char* v = std::getenv("VAL_OVERLAY"); v && std::atoi(v)) Show();
    }

    void StatsOverlay::Show() {
        visible = true;
        game->GetCommandList()->EnablePassTimers();
        sums.clear();
        frames  = 0;
        seconds = 0.f;
        Clear();
        Print("measuring...");
    }

    void StatsOverlay::Clear() {
        std::memset(panel.text, ' ', sizeof(panel.text));
        panel.marked = 0;
        line = 0;
        Print("");
    }

    void StatsOverlay::Update(float) {
        const bool down = game->InputHandler()->IsKeyDown(Keys::O);
        if (down && !keyWasDown)
        {
            if (visible) visible = false;
            else Show();
        }
        keyWasDown = down;
        if (!visible) return;

        // Real time, because VAL_FIXED_DT changes deltaTime
        static auto last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        seconds += std::chrono::duration<float>(now - last).count();
        last = now;

        const auto& times = game->GetCommandList()->PassTimes();
        if (times.size() < 2) return;   // the first frames after switching on only have the total
        for (const auto& pass : times)
        {
            const auto it = std::ranges::find_if(sums, [&](const auto& s) { return std::string_view(s.name) == pass.name; });
            if (it == sums.end()) sums.push_back(pass);
            else it->ms += pass.ms;
        }
        frames++;
        if (seconds < 0.5f || frames < 10) return;   // new numbers twice a second, so that one can read them
        WriteText();
        sums.clear();
        frames  = 0;
        seconds = 0.f;
    }

    void StatsOverlay::Print(const char* format, ...) {
        if (line + 1 >= ROWS) return;   // the last row stays empty as a margin
        char text[COLUMNS] = {};   // one shorter than a line, so there is always a margin
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        std::memset(panel.text[line], ' ', COLUMNS);
        std::memcpy(panel.text[line] + 1, text, std::strlen(text));
        line++;
    }

    void StatsOverlay::WriteText() {
        auto ms = [&](std::string_view name) {
            for (const auto& s : sums) if (name == s.name) return s.ms / frames;
            return 0.0;
        };
        Clear();
        Print("%u^3 voxels, %u rays per face%s", gi->GridSize(), gi->raysPerFrame, gi->TemporalDistribution() ? " (TD)" : "");
        Print("");
        Print("%-28s %8s", "GPU time", "ms");
        double sum = 0;
        for (const Pass& pass : GI_PASSES)
        {
            Print("  %-26s %8.2f", pass.label, ms(pass.timer));
            sum += ms(pass.timer);
        }
        Mark();
        Print("%-28s %8.2f", "VoxRTGI together", sum);
        Print("%-28s %8.2f", "shadows, G-buffer, lighting", ms("frame") - sum);
        Print("%-28s %8.2f", "whole frame", ms("frame"));
        static const char* vsync = std::getenv("VAL_VSYNC");
        if (!vsync || std::atoi(vsync)) Print("vsync on: GPU may run slower");
        Print("");

        constexpr double MB = 1e6;
        Print("%-28s %8s", "GPU memory", "MB");
        size_t giBytes = 0;
        for (const auto& use : gi->memory)
        {
            Print("  %-26s %8.0f", use.name, use.bytes / MB);
            giBytes += use.bytes;
        }
        const size_t all = game->GetDevice()->AllocatedBytes();
        Mark();
        Print("%-28s %8.0f", "VoxRTGI together", giBytes / MB);
        Print("%-28s %8.0f", "models, textures, targets", (all - giBytes) / MB);
        Print("%-28s %8.0f", "whole program", all / MB);
    }

    void StatsOverlay::Draw() {
        if (!visible) return;
        auto* cmd = game->GetCommandList();
        cmd->SetPipeline(pipeline);
        panelCB->Update(&panel, sizeof(panel));
        cmd->SetConstantBuffer(rhi::ShaderStage::Pixel, 0, panelCB);
        cmd->SetViewport(static_cast<float>(panel.x), static_cast<float>(panel.y),
                         static_cast<float>(COLUMNS * 8 * panel.scale), static_cast<float>((line + 1) * LINE * panel.scale));
        cmd->Draw(3);
        cmd->SetViewport(0.f, 0.f, static_cast<float>(game->GetWidth()), static_cast<float>(game->GetHeight()));
    }
}
