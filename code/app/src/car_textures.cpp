// SPDX-License-Identifier: GPL-2.0-only
#include <app/viewer.hpp>
#include <assets/texture.hpp>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/archive.hpp>
#include <unordered_set>

namespace nfsmw::app {

// True when the mip0 alpha channel encodes real transparency:
// bimodal cutout alpha (leaf cards, fences, barriers - texels near 0 or
// opaque, few in between) or mostly-opaque alpha with variation below it.
// Uniform alpha (an unused channel) and smooth gradient alpha (blend-mask
// textures rendered as opaque colour detail) do not count. DXT1 uses its
// 1-bit alpha: texels are transparent only in 3-colour blocks.
bool decodedTextureHasAlpha(assets::TextureFormat format, const std::vector<std::byte>& pixels) {
    if (format == assets::TextureFormat::Rgba8) {
        for (size_t i = 3; i < pixels.size(); i += 4)
            if (pixels[i] != std::byte{0xFF}) return true;
        return false;
    }
    float minA = 1.0f, maxA = 0.0f;
    double sum = 0.0;
    long long count = 0, mid = 0, zero = 0, opaque = 0;
    const size_t blockBytes = format == assets::TextureFormat::Dxt1 ? 8 : 16;
    size_t blocks = pixels.size() / blockBytes;
    auto add = [&](float a) {
        minA = std::min(minA, a);
        maxA = std::max(maxA, a);
        sum += a;
        ++count;
        if (a > 0.05f && a < 0.95f) ++mid;
        if (a <= 0.05f) ++zero;
        if (a >= 0.95f) ++opaque;
    };
    for (size_t b = 0; b < blocks; ++b) {
        const std::byte* blk = pixels.data() + b * blockBytes;
        if (format == assets::TextureFormat::Dxt1) {
            unsigned c0 =
                static_cast<unsigned char>(blk[0]) | (static_cast<unsigned char>(blk[1]) << 8);
            unsigned c1 =
                static_cast<unsigned char>(blk[2]) | (static_cast<unsigned char>(blk[3]) << 8);
            std::uint32_t bits = 0;
            std::memcpy(&bits, blk + 4, 4);
            for (int i = 0; i < 16; ++i) {
                unsigned idx = (bits >> (2 * i)) & 3u;
                add(c0 <= c1 && idx == 3 ? 0.0f : 1.0f);
            }
        } else if (format == assets::TextureFormat::Dxt3) {
            for (int i = 0; i < 8; ++i) {
                unsigned v = static_cast<unsigned char>(blk[i]);
                add(static_cast<float>(v & 0x0Fu) / 15.0f);
                add(static_cast<float>(v >> 4) / 15.0f);
            }
        } else {  // DXT5: interpolated alpha, 16 texels via 3-bit indices
            unsigned a0 = static_cast<unsigned char>(blk[0]);
            unsigned a1 = static_cast<unsigned char>(blk[1]);
            unsigned table[8];
            table[0] = a0;
            table[1] = a1;
            if (a0 > a1) {
                for (int i = 1; i <= 6; ++i) table[i + 1] = ((7 - i) * a0 + i * a1) / 7;
            } else {
                for (int i = 1; i <= 4; ++i) table[i + 1] = ((5 - i) * a0 + i * a1) / 5;
                table[6] = 0;
                table[7] = 255;
            }
            std::uint64_t bits = 0;
            std::memcpy(&bits, blk + 2, 6);
            for (int i = 0; i < 16; ++i)
                add(static_cast<float>(table[(bits >> (3 * i)) & 7]) / 255.0f);
        }
    }
    if (blocks == 0 || count == 0 || maxA <= minA) return false;
    double mean = sum / static_cast<double>(count);
    double midFrac = static_cast<double>(mid) / static_cast<double>(count);
    double zeroFrac = static_cast<double>(zero) / static_cast<double>(count);
    (void)mean;
    if (midFrac >= 0.6) return false;  // smooth gradient blend mask: opaque
    if (format == assets::TextureFormat::Dxt1) return zeroFrac >= 0.02;
    // Bimodal cutout only: a substantial opaque fraction AND a clear
    // fraction. DXT3/5 building textures often carry a low-valued
    // mask/spec alpha channel (max < 0.95, no opaque texels) — those
    // are opaque colour detail, not transparency.
    double opaqueFrac = static_cast<double>(opaque) / static_cast<double>(count);
    return opaqueFrac > 0.02 && zeroFrac > 0.02;
}

CarPartTexturePick pickCarPartTexture(const assets::GeometryPart& part, const std::string& car,
                                      const std::map<std::uint32_t, std::uint64_t>& byHash,
                                      const std::map<std::uint32_t, std::string>& nameByHash) {
    CarPartTexturePick pick;
    // Engine-generated window materials (identical hashes on every car;
    // no texture record exists in any bundle).
    static constexpr std::uint32_t kGlassGenerated[] = {0x4cdebfcau, 0x0ab88f5du, 0xe7e4ef49u,
                                                        0x60f8b13cu};
    // Generated paint/dirt layers referenced by body solids.
    static constexpr std::uint32_t kPaintGenerated[] = {0x7be6e55au, 0x70768157u, 0x3617dcfcu,
                                                        0xc6ede248u};
    auto nameOf = [&](std::uint32_t h) -> const std::string* {
        auto it = nameByHash.find(h);
        return it == nameByHash.end() ? nullptr : &it->second;
    };
    auto isMaskName = [](const std::string& n) {
        return n == "WINDOW_MASK" || n == "DOORLINE" || n == "CARBOTTOM";
    };
    auto isNormalName = [](const std::string& n) { return n.size() > 2 && n.ends_with("_N"); };
    const std::string* dname = nameOf(part.diffuseHash);
    if (dname && dname->rfind("DUMMY_", 0) == 0) {
        pick.skip = true;
        return pick;
    }
    if (part.name.find("WINDOW") != std::string::npos ||
        (dname && dname->find("WINDOW") != std::string::npos))
        pick.glass = true;
    for (std::uint32_t h : kGlassGenerated)
        if (part.diffuseHash == h) pick.glass = true;
    auto tryId = [&](std::uint32_t h, bool allowMask = false) {
        auto it = byHash.find(h);
        if (it == byHash.end()) return false;
        const std::string* n = nameOf(h);
        if (n && (isNormalName(*n) || (!allowMask && isMaskName(*n)))) return false;
        pick.id = it->second;
        return true;
    };
    // A window part's own diffuse may legitimately be the WINDOW_MASK
    // texture (the black frame shell group); bind it for those parts.
    bool windowPart = part.name.find("WINDOW") != std::string::npos;
    if (part.diffuseHash != 0 && tryId(part.diffuseHash, windowPart)) return pick;
    // Lens glass groups carry the per-car lens texture in a second slot.
    bool lensGlass = part.name.find("GLASS") != std::string::npos &&
                     (part.name.find("HEADLIGHT") != std::string::npos ||
                      part.name.find("BRAKELIGHT") != std::string::npos);
    if (lensGlass)
        for (std::uint32_t h : part.textureHashes)
            if (tryId(h)) return pick;
    // Head/brake lights reference generated materials; bind the per-car
    // lens texture by name instead (prefer this car's, then *_O opaque).
    auto nameFallback = [&](const char* needle) {
        const std::string* best = nullptr;
        std::uint64_t bestId = 0;
        int bestScore = -1;
        for (const auto& [h, id] : byHash) {
            const std::string* n = nameOf(h);
            if (!n || n->find(needle) == std::string::npos) continue;
            if (n->find("GLASS") != std::string::npos || n->find("GLOW") != std::string::npos ||
                n->find("FLARE") != std::string::npos)
                continue;
            int score = (n->rfind(car, 0) == 0 ? 2 : 0) + (n->ends_with("_O") ? 1 : 0);
            if (score > bestScore) {
                bestScore = score;
                best = n;
                bestId = id;
            }
        }
        if (best) pick.id = bestId;
        return best != nullptr;
    };
    if (!lensGlass && part.name.find("HEADLIGHT") != std::string::npos && nameFallback("HEADLIGHT"))
        return pick;
    if (!lensGlass && part.name.find("BRAKELIGHT") != std::string::npos &&
        nameFallback("BRAKELIGHT"))
        return pick;
    for (std::uint32_t h : kPaintGenerated)
        if (part.diffuseHash == h) pick.paint = true;
    if (!pick.paint)
        for (const char* kw : {"BODY", "HOOD", "BUMPER", "FENDER", "ROOF", "TRUNK", "MIRROR", "SPOILER"})
            if (part.name.find(kw) != std::string::npos) pick.paint = true;
    return pick;
}

std::uint64_t loadCarTextures(fs::IFileSystem& fs, render::IRenderer& renderer,
                              const std::string& car,
                              const std::vector<assets::GeometryPart>& parts,
                              const std::string& textureSubstring,
                              std::map<std::uint32_t, std::uint64_t>& byHash,
                              std::map<std::uint32_t, std::string>& nameByHash) {
    std::uint64_t forcedTexture = 0;
    std::unordered_set<std::uint32_t> referenced;
    for (const auto& part : parts) {
        referenced.insert(part.diffuseHash);
        for (std::uint32_t h : part.textureHashes) referenced.insert(h);
    }
    auto uploadTex = [&](assets::DecodedTexture& tex) {
        bool forced =
            !textureSubstring.empty() && tex.name.find(textureSubstring) != std::string::npos;
        if (!referenced.count(tex.hash) && !forced) return;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                      : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                      : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                   : render::TextureFormat::Dxt5;
        data.hasAlpha = decodedTextureHasAlpha(tex.format, tex.pixels);
        data.pixels = std::move(tex.pixels);
        std::uint64_t id = renderer.uploadTexture(data);
        if (!byHash.count(tex.hash)) {
            byHash[tex.hash] = id;
            nameByHash[tex.hash] = tex.name;
        }
        if (forced && forcedTexture == 0) {
            forcedTexture = id;
            core::logInfo(std::format("car textures: forced texture {} ({}x{})", tex.name,
                                      tex.width, tex.height));
        }
    };

    for (const char* texFile : {"TEXTURES.BIN", "VINYLS.BIN", "PREVINYL.BIN"}) {
        if (auto texArchive = fs::openArchive(fs, std::format("CARS/{}/{}", car, texFile))) {
            for (assets::DecodedTexture& tex : assets::parseTextures(*texArchive)) uploadTex(tex);
        }
    }
    // Shared car textures (glass, decals, masks) from global bundles.
    for (assets::DecodedTexture& tex : assets::loadSharedCarTextures(fs)) uploadTex(tex);
    return forcedTexture;
}

}  // namespace nfsmw::app
