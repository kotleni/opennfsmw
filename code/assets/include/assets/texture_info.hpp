// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <fs/archive.hpp>
#include <string>
#include <vector>

namespace nfsmw::assets {

// Texture reconnaissance: names and JDLZ stream inventory.
// Pixel decoding waits on the JDLZ codec (see docs/FORMATS.md 3.3).
struct TextureSetInfo {
    std::vector<std::string> names;                    // strings from 0x33310001 leaves
    std::vector<std::uint32_t> jdlzDecompressedSizes;  // one per JDLZ stream found
};

TextureSetInfo parseTextureInfo(const fs::IArchive& archive);

}  // namespace nfsmw::assets
