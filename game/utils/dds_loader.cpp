#include "dds_loader.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>

namespace val_cg::image {

    DdsImage LoadDdsBC7(const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        // magic (4) + DDS_HEADER (124) + DDS_HEADER_DXT10 (20), as 32-bit words
        std::uint32_t header[37] = {};
        if (!file.read(reinterpret_cast<char*>(header), sizeof(header)))
        {
            std::cerr << "[dds] can't read '" << path << "'\n";
            return {};
        }
        constexpr std::uint32_t MAGIC = 0x20534444, FOURCC_DX10 = 0x30315844;
        constexpr std::uint32_t DXGI_BC7_UNORM = 98, DXGI_BC7_UNORM_SRGB = 99;
        const std::uint32_t format = header[32];
        if (header[0] != MAGIC || header[21] != FOURCC_DX10 ||
            (format != DXGI_BC7_UNORM && format != DXGI_BC7_UNORM_SRGB))
        {
            std::cerr << "[dds] not BC7: '" << path << "'\n";
            return {};
        }

        DdsImage img;
        img.height    = static_cast<int>(header[3]);
        img.width     = static_cast<int>(header[4]);
        img.mipLevels = std::max(1, static_cast<int>(header[7]));

        size_t bytes = 0;
        for (int mip = 0; mip < img.mipLevels; mip++)
        {
            const int w = std::max(1, img.width >> mip), h = std::max(1, img.height >> mip);
            bytes += size_t((w + 3) / 4) * size_t((h + 3) / 4) * 16;
        }
        img.data.resize(bytes);
        if (!file.read(reinterpret_cast<char*>(img.data.data()), static_cast<std::streamsize>(bytes)))
        {
            std::cerr << "[dds] truncated: '" << path << "'\n";
            return {};
        }
        return img;
    }

}
