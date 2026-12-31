// SPDX-License-Identifier: GPL-2.0-only
#include <assets/texture.hpp>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/jdlz.hpp>

namespace nfsmw::assets {
namespace {

std::uint32_t readU32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

std::uint16_t readU16(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(d[off]) |
                                      (static_cast<std::uint16_t>(d[off + 1]) << 8));
}

constexpr size_t kTrailerSize = 156;

std::optional<DecodedTexture> decodeStream(const std::vector<std::byte>& plain) {
    if (plain.size() < kTrailerSize) return std::nullopt;
    const std::byte* trailer = plain.data() + plain.size() - kTrailerSize;
    DecodedTexture tex;
    if (std::memcmp(trailer + 144, "DXT1", 4) == 0)
        tex.format = TextureFormat::Dxt1;
    else if (std::memcmp(trailer + 144, "DXT3", 4) == 0)
        tex.format = TextureFormat::Dxt3;
    else if (std::memcmp(trailer + 144, "DXT5", 4) == 0)
        tex.format = TextureFormat::Dxt5;
    else
        return std::nullopt;
    tex.width = readU16(plain, plain.size() - kTrailerSize + 68);
    tex.height = readU16(plain, plain.size() - kTrailerSize + 70);
    if (tex.width <= 0 || tex.height <= 0) return std::nullopt;
    size_t pixelBytes = tex.format == TextureFormat::Dxt1
                            ? static_cast<size_t>(tex.width * tex.height / 2)
                            : static_cast<size_t>(tex.width * tex.height);
    if (pixelBytes == 0 || pixelBytes > plain.size() - kTrailerSize) return std::nullopt;
    tex.hash = readU32(plain, plain.size() - kTrailerSize + 36);
    size_t nameOffset = plain.size() - kTrailerSize + 12;
    size_t nameLength = 0;
    while (nameLength < 24 && plain[nameOffset + nameLength] != std::byte{0}) ++nameLength;
    tex.name.assign(reinterpret_cast<const char*>(plain.data() + nameOffset), nameLength);
    tex.pixels.assign(plain.begin(), plain.begin() + static_cast<long>(pixelBytes));
    return tex;
}

}  // namespace

std::vector<DecodedTexture> parseTextures(const fs::IArchive& archive) {
    std::vector<DecodedTexture> out;
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        if ((archive.entries()[i].typeId & 0x7fffffffu) != 0x33320002) continue;
        auto blob = archive.read(i);
        if (!blob) continue;
        size_t pos = 0;
        while (true) {
            const std::byte* found = nullptr;
            for (size_t j = pos; j + 16 <= blob->size(); ++j) {
                if (std::memcmp(blob->data() + j, "JDLZ", 4) == 0) {
                    found = blob->data() + j;
                    pos = j;
                    break;
                }
            }
            if (!found) break;
            size_t compLength = readU32(*blob, pos + 12);
            if (compLength < 16 || pos + compLength > blob->size()) break;
            auto plain =
                fs::decompressJdlz(std::span<const std::byte>(blob->data() + pos, compLength));
            if (plain) {
                if (auto tex = decodeStream(*plain); tex) {
                    out.push_back(std::move(*tex));
                } else {
                    core::logWarn(std::format("texture stream at {} in blob: bad trailer", pos));
                }
            }
            pos += compLength;
        }
    }
    return out;
}

}  // namespace nfsmw::assets
