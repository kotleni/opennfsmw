// SPDX-License-Identifier: GPL-2.0-only
#include <assets/texture_info.hpp>
#include <cstring>

namespace nfsmw::assets {
namespace {

std::vector<std::string> printableStrings(const std::vector<std::byte>& data) {
    std::vector<std::string> out;
    std::string current;
    for (std::byte b : data) {
        unsigned char c = static_cast<unsigned char>(b);
        if (c >= 0x20 && c < 0x7f) {
            current.push_back(static_cast<char>(c));
        } else {
            if (current.size() >= 4) out.push_back(current);
            current.clear();
        }
    }
    if (current.size() >= 4) out.push_back(current);
    return out;
}

std::uint32_t readU32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

}  // namespace

TextureSetInfo parseTextureInfo(const fs::IArchive& archive) {
    TextureSetInfo info;
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        const fs::ArchiveEntry& entry = archive.entries()[i];
        std::uint32_t type = entry.typeId & 0x7fffffffu;
        auto data = archive.read(i);
        if (!data) continue;
        if (type == 0x33310001) {
            for (std::string& s : printableStrings(*data)) info.names.push_back(std::move(s));
        } else if (type == 0x33320002) {
            // JDLZ streams: [magic][0x1002][decompressedSize][compressedSize]
            for (size_t off = 0; off + 16 <= data->size(); ++off) {
                if (std::memcmp(data->data() + off, "JDLZ", 4) == 0)
                    info.jdlzDecompressedSizes.push_back(readU32(*data, off + 8));
            }
        }
    }
    return info;
}

}  // namespace nfsmw::assets
