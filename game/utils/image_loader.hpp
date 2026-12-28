// stb image wrapper
//
// matching what WIC gave us
//   - rows top to bottom: pixels[0] is the TOP-LEFT pixel
//   - tightly packed: row r starts at r * width * channels
//
#pragma once
#include <cstdint>
#include <vector>

namespace val_cg::image {

    struct Image {
        int width    = 0;
        int height   = 0;
        int channels = 0;                 // bytes per pixel: 4 for RGBA8, 1 for Gray8
        std::vector<std::uint8_t> pixels; // width * height * channels bytes, top row first

        bool Empty() const { return pixels.empty(); }
    };

    // 8-bit RGBA, whatever the file holds (stb converts: RGB gets alpha 255, gray is
    // replicated). Matches TextureFormat::RGBA8_UNORM.
    // Returns an empty Image if the file can't be read or decoded.
    Image LoadRGBA8(const char* path);

    // 8-bit single channel (stb converts colour to luminance). Matches the WIC GUID_WICPixelFormat8bppGray
    Image LoadGray8(const char* path);

    // Adds all mips of an RGBA8 colour image behind its pixels, tightly packed, largest first. Returns the number of levels.
    int AddMips(Image& img);

}
