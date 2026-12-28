#define STB_IMAGE_IMPLEMENTATION
// Only the formats this project ships (textures/ and the heightmap): smaller, faster compile,
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include "stb_image.h"

#include "image_loader.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

namespace val_cg::image {

    namespace {
        Image Load(const char* path, int wantChannels) {
            Image img;
            int fileChannels = 0;   // what the file actually had; we ask stb to convert
            stbi_uc* data = stbi_load(path, &img.width, &img.height, &fileChannels, wantChannels);
            if (!data) {
                std::cerr << "[image] failed to load '" << path << "': " << stbi_failure_reason() << "\n";
                return {};
            }
            img.channels = wantChannels;
            const size_t bytes = static_cast<size_t>(img.width) * img.height * wantChannels;
            img.pixels.resize(bytes);
            //copy it to cpp container and free the mallocd piece
            std::memcpy(img.pixels.data(), data, bytes);
            stbi_image_free(data);
            return img;
        }
    }

    Image LoadRGBA8(const char* path) { return Load(path, 4); }
    Image LoadGray8(const char* path) { return Load(path, 1); }

    int AddMips(Image& img) {
        int    levels = 1;
        size_t start  = 0;   // of the previous level
        for (int w = img.width, h = img.height; w > 1 || h > 1; levels++)
        {
            const int    nextW = std::max(w / 2, 1), nextH = std::max(h / 2, 1);
            const size_t end = img.pixels.size();
            img.pixels.resize(end + size_t(nextW) * nextH * 4);
            for (int i = 0; i < nextW * nextH * 4; i++)
            {
                const int x = i / 4 % nextW * 2, y = i / 4 / nextW * 2, c = i % 4;
                float sum = 0.f;
                for (const int py : {y, std::min(y + 1, h - 1)})
                    for (const int px : {x, std::min(x + 1, w - 1)})
                    {
                        const float v = img.pixels[start + (size_t(py) * w + px) * 4 + c];
                        sum += c == 3 ? v : v * v;   // colours are averaged as light: sRGB is close to a square root
                    }
                img.pixels[end + i] = static_cast<std::uint8_t>((c == 3 ? sum / 4 : std::sqrt(sum / 4)) + 0.5f);
            }
            start = end;
            w = nextW;
            h = nextH;
        }
        return levels;
    }

}
