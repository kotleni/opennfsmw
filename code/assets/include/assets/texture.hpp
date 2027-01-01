// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <fs/archive.hpp>
#include <fs/file_system.hpp>
#include <string>
#include <vector>

namespace nfsmw::assets {

enum class TextureFormat { Dxt1, Dxt3, Dxt5, Rgba8 };

struct DecodedTexture {
    std::string name;
    std::uint32_t hash = 0;  // trailer u32 at +36; geometry 0x134012 references these
    int width = 0;
    int height = 0;
    TextureFormat format = TextureFormat::Dxt1;
    std::vector<std::byte> pixels;  // DXT blocks, no trailer
};

// Decodes every JDLZ texture stream in a TEXTURES.BIN-style archive
// (pixel blob in the 0x33320002 leaf; 156-byte trailer per stream:
// name at +12, pixel size at +56, u16 width/height at +68, format
// magic "DXT1"/"DXT3"/"DXT5" at +144). Malformed streams are skipped.
std::vector<DecodedTexture> parseTextures(const fs::IArchive& archive);

// Shared car textures (decals, glass, detail masks) that live in global
// bundles rather than per-car TEXTURES.BIN: the decal atlas
// CARS/TEXTURES.BIN plus the raw bundles in the GLOBAL memory archives.
std::vector<DecodedTexture> loadSharedCarTextures(fs::IFileSystem& fs);

}  // namespace nfsmw::assets
