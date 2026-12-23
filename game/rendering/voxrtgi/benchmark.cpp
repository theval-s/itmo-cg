#include "benchmark.hpp"
#include "game.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace val_cg {
    using namespace val_cg::math;

    void Benchmark::SetDefaults() {
        if (!std::getenv("VAL_BENCH")) return;
        setenv("VAL_VSYNC", "0", 0);
        setenv("VAL_TIMERS", "1", 0);
        setenv("VAL_FIXED_DT", "0.016667", 0);
        setenv("VAL_EXIT_FRAME", std::to_string(WARMUP + FRAMES + 4).c_str(), 0);   // + 4: times arrive 4 frames late
    }

    // Follows the dragon from the start view, then turns round and looks back down the street.
    Benchmark::View Benchmark::Walk(float t) {
        static const View keys[] = {
            {{-23.6f, 10.f, -5.9f}, {5.f, 3.f, 15.f}},
            {{-14.f, 6.f, 3.f},     {-2.f, 3.f, 14.f}},
            {{0.f, 4.f, 10.f},      {14.f, 3.f, 20.f}},
            {{12.f, 4.f, 16.f},     {30.f, 4.f, 26.f}},
            {{16.f, 4.f, 19.f},     {6.f, 4.f, 24.f}},
            {{12.f, 5.f, 16.f},     {-10.f, 4.f, 10.f}},
            {{4.f, 6.f, 12.f},      {-24.f, 5.f, 0.f}},
        };
        const int   last = std::size(keys) - 1;
        const float s    = std::clamp(t, 0.f, 1.f) * static_cast<float>(last);
        const int   i    = std::min(static_cast<int>(s), last - 1);
        const View &a = keys[std::max(i - 1, 0)], &b = keys[i], &c = keys[i + 1], &d = keys[std::min(i + 2, last)];
        const float f = s - static_cast<float>(i);
        return {Vector3::CatmullRom(a.eye, b.eye, c.eye, d.eye, f), Vector3::CatmullRom(a.target, b.target, c.target, d.target, f)};
    }

    Benchmark::View Benchmark::Cuts(int frame) {
        static const View views[] = {
            {{-23.6f, 10.f, -5.9f}, {5.f, 3.f, 15.f}},      // start
            {{20.f, 3.f, 20.f},     {-10.f, 3.f, 10.f}},    // street
            {{20.f, 45.f, 30.f},    {-10.f, 0.f, -10.f}},   // roofs
            {{10.f, 4.f, 8.f},      {2.3f, 3.f, 15.4f}},    // close
            {{45.f, 45.f, -50.f},   {-10.f, 0.f, 0.f}},     // overview
        };
        return views[frame / 30 % std::size(views)];
    }

    void Benchmark::Update(float) {
        // The newest finished frame, 4 behind this one
        if (frame >= 4) times.push_back(game->GetCommandList()->PassTimes());
        if (const char* path = std::getenv("VAL_BENCH_PATH"))
        {
            const int  measured = std::max(frame - WARMUP, 0);
            const View view = std::string_view(path) == "cuts" ? Cuts(measured) : Walk(static_cast<float>(measured) / FRAMES);
            game->GetCamera()->SetPosition(view.eye);   // seen from the next frame on
            game->GetCamera()->LookTowards(view.target);
        }
        frame++;
    }

    void Benchmark::DestroyResources() {
        if (times.empty()) return;
        std::ofstream file(std::getenv("VAL_BENCH"));
        const auto& names = times.back();   // the first frame has more passes, from loading
        file << "frame";
        for (const auto& pass : names) file << ',' << pass.name;
        for (size_t i = 0; i < times.size(); i++)
        {
            file << '\n' << i;
            for (const auto& pass : names)
            {
                const auto it = std::ranges::find_if(times[i], [&](const auto& p) { return std::string_view(p.name) == pass.name; });
                file << ',' << (it == times[i].end() ? 0.0 : it->ms);
            }
        }
        file << '\n';
        times.clear();
    }
}
