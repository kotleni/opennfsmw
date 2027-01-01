// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/texture.hpp>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/archive.hpp>
#include <fs/file_system.hpp>
#include <fs/jdlz.hpp>
#include <iterator>
#include <map>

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
    bool uncompressed = false;
    bool paletted = false;
    if (std::memcmp(trailer + 144, "DXT1", 4) == 0)
        tex.format = TextureFormat::Dxt1;
    else if (std::memcmp(trailer + 144, "DXT3", 4) == 0)
        tex.format = TextureFormat::Dxt3;
    else if (std::memcmp(trailer + 144, "DXT5", 4) == 0)
        tex.format = TextureFormat::Dxt5;
    else if (std::uint32_t fmt = readU32(plain, plain.size() - kTrailerSize + 144);
             fmt == 21 || fmt == 20) {  // D3DFMT_A8R8G8B8 / X8R8G8B8 (BGRA bytes)
        tex.format = TextureFormat::Rgba8;
        uncompressed = true;
    } else if (std::uint32_t fmt = readU32(plain, plain.size() - kTrailerSize + 144);
               fmt == 41) {  // D3DFMT_P8: 8-bit indices + 1024B palette after pixels
        tex.format = TextureFormat::Rgba8;
        paletted = true;
    } else
        return std::nullopt;
    tex.width = readU16(plain, plain.size() - kTrailerSize + 68);
    tex.height = readU16(plain, plain.size() - kTrailerSize + 70);
    if (tex.width <= 0 || tex.height <= 0) return std::nullopt;
    size_t pixelBytes = tex.format == TextureFormat::Dxt1
                            ? static_cast<size_t>(tex.width * tex.height / 2)
                        : uncompressed ? static_cast<size_t>(tex.width * tex.height * 4)
                                       : static_cast<size_t>(tex.width * tex.height);
    if (paletted && pixelBytes + 1024 > plain.size() - kTrailerSize) return std::nullopt;
    if (pixelBytes == 0 || pixelBytes > plain.size() - kTrailerSize) return std::nullopt;
    tex.hash = readU32(plain, plain.size() - kTrailerSize + 36);
    size_t nameOffset = plain.size() - kTrailerSize + 12;
    size_t nameLength = 0;
    while (nameLength < 24 && plain[nameOffset + nameLength] != std::byte{0}) ++nameLength;
    tex.name.assign(reinterpret_cast<const char*>(plain.data() + nameOffset), nameLength);
    if (paletted) {
        const std::byte* palette = plain.data() + pixelBytes;
        tex.pixels.resize(pixelBytes * 4);
        for (size_t i = 0; i < pixelBytes; ++i) {
            unsigned idx = static_cast<unsigned char>(plain[i]);
            const std::byte* e = palette + idx * 4;
            tex.pixels[i * 4 + 0] = e[0];
            tex.pixels[i * 4 + 1] = e[1];
            tex.pixels[i * 4 + 2] = e[2];
            tex.pixels[i * 4 + 3] = e[3];
        }
        return tex;
    }
    tex.pixels.assign(plain.begin(), plain.begin() + static_cast<long>(pixelBytes));
    if (uncompressed) {
        for (size_t i = 0; i + 2 < tex.pixels.size(); i += 4)
            std::swap(tex.pixels[i], tex.pixels[i + 2]);  // BGRA -> RGBA
    }
    return tex;
}

std::optional<TextureFormat> formatFromFourCc(std::uint32_t fourcc) {
    switch (fourcc) {
        case 0x31545844u:
            return TextureFormat::Dxt1;  // 'DXT1'
        case 0x33545844u:
            return TextureFormat::Dxt3;  // 'DXT3'
        case 0x35545844u:
            return TextureFormat::Dxt5;  // 'DXT5'
        case 21u:
            return TextureFormat::Rgba8;  // D3DFMT_A8R8G8B8
        case 20u:
            return TextureFormat::Rgba8;  // D3DFMT_X8R8G8B8
        default:
            return std::nullopt;
    }
}

std::optional<TextureFormat> formatFromTexComp(std::uint8_t value) {
    switch (value) {
        case 0x22:
            return TextureFormat::Dxt1;
        case 0x24:
            return TextureFormat::Dxt3;
        case 0x26:
            return TextureFormat::Dxt5;
        case 0x20:
            return TextureFormat::Rgba8;
        default:
            return std::nullopt;
    }
}

struct TextureBundle {
    std::optional<size_t> info04;    // 124-byte records
    std::optional<size_t> comps05;   // 32-byte records
    std::optional<size_t> pixels02;  // raw pixel array
};

// Raw track bundles: per-texture 124-byte records (hash +36, placement
// +48, image size +56, base size +64, u16 dims +68) indexed alongside
// 32-byte platform records (D3DFORMAT FourCC at +20). Pixel data sits
// after a 120-byte 0x11 head at the record's placement offset.
void parseRawBundles(const fs::IArchive& archive, std::vector<DecodedTexture>& out,
                     std::vector<size_t>& rawPixelEntries) {
    std::map<std::string, TextureBundle> bundles;
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        const std::string& name = archive.entries()[i].name;
        size_t slash = name.find('/');
        if (slash == std::string::npos) continue;
        std::string bundleKey = name.substr(0, slash);
        if (bundleKey.rfind("t33300000_", 0) != 0) continue;
        std::uint32_t type = archive.entries()[i].typeId & 0x7fffffffu;
        TextureBundle& b = bundles[bundleKey];
        if (type == 0x33310004)
            b.info04 = i;
        else if (type == 0x33310005)
            b.comps05 = i;
        else if (type == 0x33320002)
            b.pixels02 = i;
    }
    for (auto& [key, bundle] : bundles) {
        (void)key;
        if (!bundle.info04 || !bundle.comps05 || !bundle.pixels02) continue;
        auto infos = archive.read(*bundle.info04);
        auto comps = archive.read(*bundle.comps05);
        auto pixels = archive.read(*bundle.pixels02);
        if (!infos || !comps || !pixels) continue;
        size_t count = infos->size() / 124;
        if (comps->size() < count * 32) continue;
        rawPixelEntries.push_back(*bundle.pixels02);
        for (size_t r = 0; r < count; ++r) {
            size_t base = r * 124;
            DecodedTexture tex;
            tex.hash = readU32(*infos, base + 36);
            std::int32_t placement = static_cast<std::int32_t>(readU32(*infos, base + 48));
            std::int32_t imageSize = static_cast<std::int32_t>(readU32(*infos, base + 56));
            std::int32_t baseSize = static_cast<std::int32_t>(readU32(*infos, base + 64));
            tex.width = readU16(*infos, base + 68);
            tex.height = readU16(*infos, base + 70);
            std::uint32_t fourcc = readU32(*comps, r * 32 + 20);
            // Raw P8 records (fourcc 41) carry no palette in the bundle:
            // the single stored byte is a mask/grey level (tread, door
            // lines, rotors), expanded to RGBA grey below.
            bool greyPaletted = fourcc == 41u || (*infos)[base + 74] == std::byte{0x08};
            auto fmt = formatFromFourCc(fourcc);
            if (!fmt && !greyPaletted)
                fmt = formatFromTexComp(static_cast<std::uint8_t>((*infos)[base + 74]));
            if ((!fmt && !greyPaletted) || tex.width <= 0 || tex.height <= 0 || placement < 0 ||
                baseSize <= 0)
                continue;
            tex.format = fmt ? *fmt : TextureFormat::Rgba8;
            size_t nameLength = 0;
            while (nameLength < 24 && (*infos)[base + 12 + nameLength] != std::byte{0})
                ++nameLength;
            tex.name.assign(reinterpret_cast<const char*>(infos->data() + base + 12), nameLength);
            size_t start = 120 + static_cast<size_t>(placement);
            if (start > pixels->size() || static_cast<size_t>(baseSize) > pixels->size() - start)
                continue;
            (void)imageSize;
            if (greyPaletted) {
                size_t count = static_cast<size_t>(tex.width) * static_cast<size_t>(tex.height);
                if (static_cast<size_t>(baseSize) < count || start + count > pixels->size())
                    continue;
                tex.pixels.resize(count * 4);
                for (size_t i = 0; i < count; ++i) {
                    std::byte v = (*pixels)[start + i];
                    tex.pixels[i * 4 + 0] = v;
                    tex.pixels[i * 4 + 1] = v;
                    tex.pixels[i * 4 + 2] = v;
                    // Palette entry 0 is the transparency key (disc and
                    // cutout masks are bilevel in this range).
                    tex.pixels[i * 4 + 3] = v == std::byte{0} ? std::byte{0} : std::byte{0xFF};
                }
                out.push_back(std::move(tex));
                continue;
            }
            tex.pixels.assign(
                pixels->begin() + static_cast<long>(start),
                pixels->begin() + static_cast<long>(start + static_cast<size_t>(baseSize)));
            if (tex.format == TextureFormat::Rgba8) {
                for (size_t i = 0; i + 2 < tex.pixels.size(); i += 4)
                    std::swap(tex.pixels[i], tex.pixels[i + 2]);  // BGRA -> RGBA
            }
            out.push_back(std::move(tex));
        }
    }
}

}  // namespace

std::vector<DecodedTexture> parseTextures(const fs::IArchive& archive) {
    std::vector<DecodedTexture> out;
    std::vector<size_t> rawPixelEntries;
    parseRawBundles(archive, out, rawPixelEntries);
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        if ((archive.entries()[i].typeId & 0x7fffffffu) != 0x33320002) continue;
        if (std::find(rawPixelEntries.begin(), rawPixelEntries.end(), i) != rawPixelEntries.end())
            continue;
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

std::vector<DecodedTexture> loadSharedCarTextures(fs::IFileSystem& fs) {
    std::vector<DecodedTexture> out;
    for (const char* path :
         {"CARS/TEXTURES.BIN", "GLOBAL/GlobalB.lzc", "GLOBAL/InGameA.bun", "GLOBAL/InGameB.lzc"}) {
        auto arch = fs::openArchive(fs, path);
        if (!arch) continue;
        auto texs = parseTextures(*arch);
        out.insert(out.end(), std::make_move_iterator(texs.begin()),
                   std::make_move_iterator(texs.end()));
    }
    return out;
}

}  // namespace nfsmw::assets
