#define TINYDDSLOADER_IMPLEMENTATION
#include <cstdint>
#include <cstring>   // the library uses both without including them
#include "tinyddsloader/tinyddsloader.h"

#include "dds_loader.hpp"
#include <iostream>

namespace val_cg::image {

    DdsImage LoadDdsBC7(const std::string& path) {
        using tinyddsloader::DDSFile;
        DDSFile file;
        if (const auto result = file.Load(path.c_str()); result != tinyddsloader::Success)
        {
            std::cerr << "[dds] can't load '" << path << "' (tinyddsloader error " << result << ")\n";
            return {};
        }
        const auto format = file.GetFormat();
        if (format != DDSFile::DXGIFormat::BC7_UNorm && format != DDSFile::DXGIFormat::BC7_UNorm_SRGB)
        {
            std::cerr << "[dds] not BC7: '" << path << "'\n";
            return {};
        }

        DdsImage img;
        img.width     = static_cast<int>(file.GetWidth());
        img.height    = static_cast<int>(file.GetHeight());
        img.mipLevels = static_cast<int>(file.GetMipCount());
        for (std::uint32_t mip = 0; mip < file.GetMipCount(); mip++)
        {
            const auto* level = file.GetImageData(mip);
            const auto* bytes = static_cast<const std::byte*>(level->m_mem);
            img.data.insert(img.data.end(), bytes, bytes + level->m_memSlicePitch);
        }
        return img;
    }

}
