#define STB_IMAGE_IMPLEMENTATION
// Only the formats this project ships (textures/ and the heightmap): smaller, faster compile,
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include "stb_image.h"

#include "image_loader.hpp"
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

}
