// DDS files through tinyddsloader: 2D BC7 textures with mips, which is all the Bistro colour maps use.
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace val_cg::image {

    struct DdsImage {
        int width     = 0;
        int height    = 0;
        int mipLevels = 0;
        std::vector<std::byte> data;   // all mips, tightly packed, largest first

        bool Empty() const { return data.empty(); }
    };

    // Returns an empty image if the file is missing, broken or not BC7.
    DdsImage LoadDdsBC7(const std::string& path);

}
