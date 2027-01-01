// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive_hud.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <cstring>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>
#include <fs/jdlz.hpp>
#include <numbers>

namespace nfsmw::app {
namespace {

constexpr float kHalfHeight = 240.0f;  // design space is 854x480, centred

std::string upperOf(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::string stemOf(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = file.find_last_of('.');
    return dot == std::string::npos ? file : file.substr(0, dot);
}

core::Mat4 scaleMat(float sx, float sy, float sz) {
    core::Mat4 m = core::Mat4::identity();
    m.m[0] = sx;
    m.m[5] = sy;
    m.m[10] = sz;
    return m;
}

render::MeshData unitQuadMesh(float opacity) {
    render::MeshData mesh;
    mesh.transparent = true;
    mesh.opacity = opacity;
    mesh.positions = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0}};
    mesh.normals.assign(4, core::Vec3{0, 0, 1});
    mesh.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    mesh.colors.assign(4, core::Vec3{1, 1, 1});
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

// Textured disc (fan), radius 0.5, UVs inscribed in the unit square.
render::MeshData discMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    constexpr int kSeg = 40;
    mesh.positions.push_back({0, 0, 0});
    mesh.normals.push_back({0, 0, 1});
    mesh.uvs.push_back({0.5f, 0.5f});
    mesh.colors.push_back({1, 1, 1});
    for (int i = 0; i <= kSeg; ++i) {
        float a = static_cast<float>(i) / kSeg * 2.0f * std::numbers::pi_v<float>;
        float c = std::cos(a) * 0.5f, s = std::sin(a) * 0.5f;
        mesh.positions.push_back({c, s, 0});
        mesh.normals.push_back({0, 0, 1});
        mesh.uvs.push_back({c + 0.5f, s + 0.5f});
        mesh.colors.push_back({1, 1, 1});
    }
    for (int i = 1; i <= kSeg; ++i) {
        std::uint32_t a = static_cast<std::uint32_t>(i);
        mesh.indices.insert(mesh.indices.end(), {0, a, a + 1});
    }
    return mesh;
}

// Untextured dark box (LCD backings): the legacy shader ignores tint
// without a texture, so the colour lives in the vertex colours.
render::MeshData darkBoxMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    mesh.positions = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0}};
    mesh.normals.assign(4, core::Vec3{0, 0, 1});
    mesh.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    mesh.colors.assign(4, core::Vec3{0.055f, 0.04f, 0.018f});
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

// Solid dial fill disc, radius 1 (scaled per draw), dark warm tint.
render::MeshData fillDiscMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    constexpr int kSeg = 40;
    auto push = [&](core::Vec3 p) {
        mesh.positions.push_back(p);
        mesh.normals.push_back({0, 0, 1});
        mesh.uvs.push_back({0, 0});
        mesh.colors.push_back({0.09f, 0.07f, 0.045f});
        mesh.colorAlphas.push_back(0.9f);
    };
    push({0, 0, 0});
    for (int i = 0; i <= kSeg; ++i) {
        float a = static_cast<float>(i) / kSeg * 2.0f * std::numbers::pi_v<float>;
        push({std::cos(a), std::sin(a), 0});
    }
    for (int i = 1; i <= kSeg; ++i) {
        std::uint32_t a = static_cast<std::uint32_t>(i);
        mesh.indices.insert(mesh.indices.end(), {0, a, a + 1});
    }
    return mesh;
}

// Redline arc sector in design units around the origin: ring band
// r 54..63 spanning phi -14..24 deg (cw from +x in y-down space,
// ending at the max tick). Untextured red.
render::MeshData redlineArcMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    constexpr int kSeg = 10;
    for (int i = 0; i <= kSeg; ++i) {
        float phi = (-14.0f + 38.0f * static_cast<float>(i) / kSeg) * std::numbers::pi_v<float> / 180.0f;
        for (float r : {54.0f, 63.0f}) {
            mesh.positions.push_back({std::cos(phi) * r, std::sin(phi) * r, 0});
            mesh.normals.push_back({0, 0, 1});
            mesh.uvs.push_back({0, 0});
            mesh.colors.push_back({1.6f, 0.12f, 0.10f});
            mesh.colorAlphas.push_back(0.95f);
        }
    }
    for (int i = 0; i < kSeg; ++i) {
        std::uint32_t b = static_cast<std::uint32_t>(i * 2);
        mesh.indices.insert(mesh.indices.end(), {b, b + 1, b + 2, b + 1, b + 3, b + 2});
    }
    return mesh;
}

// Needle geometry: the texture's pivot is its centre (counterweight
// cap towards the top edge, needle tip at the bottom edge). Geometry
// spans y -64..64 around the origin; drawNeedle rotates by the sweep
// angle so the tip (+y end) follows the gauge sweep.
render::MeshData needleMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    mesh.positions = {{-16, -64, 0}, {16, -64, 0}, {16, 64, 0}, {-16, 64, 0}};
    mesh.normals.assign(4, core::Vec3{0, 0, 1});
    mesh.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    mesh.colors.assign(4, core::Vec3{1, 1, 1});
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

// simsurface Aud_Skid_Type loose hashes (same list as drive.cpp):
// grass/dirt-like surfaces are not roads for the minimap.
bool minimapSurfaceLoose(std::uint32_t hash,
                         const std::unordered_map<std::uint32_t, assets::SimSurface>& surfaces) {
    static constexpr std::uint32_t kLoose[] = {0x772fb736, 0xd929e923, 0x999acd78, 0xc1c577d6,
                                               0x3010962f, 0xef405bc5, 0x4511499e, 0x3e25caab,
                                               0x1a20e734, 0xa3840311, 0x58ec09dd, 0x93399738};
    for (std::uint32_t loose : kLoose)
        if (loose == hash) return true;
    auto it = surfaces.find(hash);
    return it != surfaces.end() &&
           (it->second.lateralGrip < 0.8f || it->second.rollingResistance > 2.0f);
}

struct MinimapPoi {
    float x, y;
    bool safehouse;
};
// Respawn-marker positions from gameplay.bin (see loadFirstGarageSpawn).
constexpr MinimapPoi kPois[] = {
    {1762.762f, 2508.818f, true},   // safehouse 1 (first garage)
    {4245.938f, 79.008f, true},     // safehouse 2
    {3623.124f, 3355.153f, true},   // safehouse 4
    {2329.800f, -82.489f, true},    // safehouse 5
    {986.669f, 2149.918f, false},   // car lot 1
};

}  // namespace

std::uint64_t DriveHud::loadTexture(fs::IFileSystem& fs, render::IRenderer& renderer,
                                    const char* bundle, const std::string& nameUpper,
                                    bool prefixMatch) {
    auto arc = fs::openArchive(fs, bundle);
    if (!arc) return 0;
    for (assets::DecodedTexture& tex : assets::parseTextures(*arc)) {
        std::string name = upperOf(tex.name);
        bool match = prefixMatch ? name.rfind(nameUpper, 0) == 0
                                 : name.find(nameUpper) != std::string::npos;
        if (!match) continue;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                      : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                      : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                   : render::TextureFormat::Dxt5;
        data.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        data.pixels = tex.pixels;
        return renderer.uploadTexture(data);
    }
    return 0;
}

bool DriveHud::init(fs::IFileSystem& fs, render::IRenderer& renderer, float redlineRpm) {
    backing2Tex_ = loadTexture(fs, renderer, "GLOBAL/HUDTEXRACE.BIN", "METER_BACKING2", false);
    const char* linesPrefix = redlineRpm <= 7500.0f   ? "7000_LINES"
                              : redlineRpm <= 8500.0f ? "8000_LINES"
                              : redlineRpm <= 9500.0f ? "9000_LINES"
                                                      : "10000_LINES";
    linesMaxRpm_ = redlineRpm <= 7500.0f ? 7000.0f : redlineRpm <= 8500.0f ? 8000.0f
                   : redlineRpm <= 9500.0f
                       ? 9000.0f
                       : 10000.0f;
    linesTex_ = loadTexture(fs, renderer, "GLOBAL/HUDS_Custom_00.bin", linesPrefix, true);
    needleTex_ = loadTexture(fs, renderer, "GLOBAL/HUDS_Custom_00.bin", "TACH_NEEDLE", true);
    shiftTex_ = loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "SHIFT_UP_ICON", false);
    n20Tex_ = loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "N20_ICON", false);
    minimapTex_ = loadTexture(fs, renderer, "GLOBAL/GlobalB.lzc", "MINIMAP_BACKING_COLOR", false);
    playerIconTex_ = loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "MINIMAP_ICON_CAR", false);
    safehouseIconTex_ =
        loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "MINIMAP_ICON_SAFE_HOUSE", false);
    carlotIconTex_ = loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "MINIMAP_ICON_CAR_LOT", false);
    chopshopIconTex_ =
        loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "MINIMAP_ICON_CHOP_SHOP", false);
    if (backing2Tex_ != 0 && linesTex_ != 0 && needleTex_ != 0) {
        unitQuad_ = renderer.uploadMesh(unitQuadMesh(1.0f));
        rimDimQuad_ = renderer.uploadMesh(unitQuadMesh(0.24f));
        needleQuad_ = renderer.uploadMesh(needleMesh());
        discQuad_ = renderer.uploadMesh(discMesh());
        fillDisc_ = renderer.uploadMesh(fillDiscMesh());
        darkBox_ = renderer.uploadMesh(darkBoxMesh());
        redlineArc_ = renderer.uploadMesh(redlineArcMesh());
        roadDisc_ = renderer.uploadMesh(discMesh());
        gaugeReady_ = unitQuad_ != 0 && needleQuad_ != 0 && discQuad_ != 0 && fillDisc_ != 0;
    }
    // Assembled whole-world minimap sheet from MINI_MAP.BIN: 64
    // 128x128 DXT3 chops (JDLZ leaves), 1024x1024 px over 6660 m,
    // centre render (2100, 1725), north-up. Sampled as a panned
    // window around the player; collision canvas is the fallback.
    if (auto mmArc = fs::openArchive(fs, "TRACKS/L2RA/MINI_MAP.BIN")) {
        constexpr int kSheetBlocks = 256;  // 1024px / 4px blocks
        std::vector<std::byte> sheet(static_cast<size_t>(kSheetBlocks * kSheetBlocks * 16));
        int chop = 0;
        bool ok = true;
        for (size_t i = 0; i < mmArc->entries().size() && ok; ++i) {
            if ((mmArc->entries()[i].typeId & 0x7fffffffu) != 0x3A100u) continue;
            auto leaf = mmArc->read(i);
            auto raw = leaf ? fs::decompressJdlz(*leaf) : std::nullopt;
            if (!raw || raw->size() < 768 + 16384) {
                ok = false;
                break;
            }
            const std::byte* src = raw->data() + 768;
            int r = chop / 8, c = chop % 8;
            for (int by = 0; by < 32; ++by) {
                for (int bx = 0; bx < 32; ++bx) {
                    size_t srcAt = static_cast<size_t>((by * 32 + bx) * 16);
                    size_t dstAt = static_cast<size_t>(((r * 32 + by) * kSheetBlocks + (c * 32 + bx)) * 16);
                    std::memcpy(sheet.data() + dstAt, src + srcAt, 16);
                }
            }
            ++chop;
        }
        if (ok && chop == 64) {
            render::TextureData tex;
            tex.width = 1024;
            tex.height = 1024;
            tex.format = render::TextureFormat::Dxt3;
            tex.hasAlpha = false;
            tex.pixels = std::move(sheet);
            minimapSheetTex_ = renderer.uploadTexture(tex);
            core::logInfo("drive hud: minimap sheet loaded (1024x1024, 6660 m span)");
        } else {
            core::logWarn("drive hud: minimap sheet assembly failed, collision canvas fallback");
        }
    }
    if (!gaugeReady_) core::logWarn("drive hud: gauge textures unavailable, text-only HUD");
    else
        core::logInfo(std::format("drive hud: gauges ready (lines {}, minimap {})", linesPrefix,
                                  minimapTex_ != 0 ? "yes" : "no"));
    initFont(fs, renderer);
    initDigitFont(fs, renderer);
    return gaugeReady_ || fontReady_;
}

bool DriveHud::initFont(fs::IFileSystem& fs, render::IRenderer& renderer) {
    auto ga = fs::openArchive(fs, "GLOBAL/GLOBALA.BUN");
    if (!ga) {
        core::logWarn("drive hud: GLOBAL/GLOBALA.BUN missing, HUD text disabled");
        return false;
    }
    std::optional<assets::FrontendFont> best;
    for (size_t i = 0; i < ga->entries().size(); ++i) {
        if ((ga->entries()[i].typeId & 0x7fffffffu) != 0x30201u) continue;
        auto payload = ga->read(i);
        if (!payload) continue;
        auto font = assets::parseFont(*payload);
        if (!font || font->glyphs.empty()) continue;
        if (!best || font->glyphs.size() > best->glyphs.size()) best = std::move(*font);
    }
    if (!best) {
        core::logWarn("drive hud: no font package in GLOBALA.BUN, HUD text disabled");
        return false;
    }
    const std::string stem = stemOf(best->bitmapName);
    for (assets::DecodedTexture& tex : assets::parseTextures(*ga)) {
        if (stem.empty() || upperOf(tex.name).find(upperOf(stem)) == std::string::npos) continue;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                      : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                      : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                   : render::TextureFormat::Dxt5;
        data.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        data.pixels = tex.pixels;
        fontTexture_ = renderer.uploadTexture(data);
        atlasW_ = static_cast<float>(std::max(tex.width, 1));
        atlasH_ = static_cast<float>(std::max(tex.height, 1));
        break;
    }
    if (fontTexture_ == 0) {
        core::logWarn("drive hud: font atlas texture not found, HUD text disabled");
        return false;
    }
    font_ = std::move(*best);
    cellH_ = 1.0f;
    for (const assets::FrontendGlyph& g : font_.glyphs) {
        glyphs_[g.code] = &g;
        cellH_ = std::max(cellH_, static_cast<float>(g.topOffset + g.height));
    }
    fontReady_ = true;
    return true;
}

float DriveHud::textWidth(const std::string& text, float scale) const {
    float total = 0.0f;
    for (unsigned char ch : text) {
        auto it = glyphs_.find(ch);
        if (it != glyphs_.end()) total += it->second->advance * scale;
    }
    return total;
}

std::uint64_t DriveHud::textMesh(render::IRenderer& renderer, const std::string& text, float scale) {
    std::string key = std::format("{}|{:.3f}", text, scale);
    auto cached = textCache_.find(key);
    if (cached != textCache_.end()) return cached->second;
    render::MeshData mesh;
    mesh.transparent = true;
    float penX = 0.0f;
    for (unsigned char ch : text) {
        auto it = glyphs_.find(ch);
        if (it == glyphs_.end()) {
            penX += 8.0f * scale;
            continue;
        }
        const assets::FrontendGlyph& g = *it->second;
        float gw = g.width * scale, gh = g.height * scale;
        float x0 = penX + g.bearingX * scale;
        float y0 = -cellH_ * scale * 0.5f + g.topOffset * scale;
        core::Vec3 corners[4] = {
            {x0, y0, 0}, {x0 + gw, y0, 0}, {x0 + gw, y0 + gh, 0}, {x0, y0 + gh, 0}};
        float u0 = g.atlasX / atlasW_, v0 = g.atlasY / atlasH_;
        float u1 = (g.atlasX + g.width) / atlasW_, v1 = (g.atlasY + g.height) / atlasH_;
        core::Vec2 uvs[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size());
        for (int k = 0; k < 4; ++k) {
            mesh.positions.push_back(corners[k]);
            mesh.normals.push_back({0, 0, 1});
            mesh.uvs.push_back(uvs[k]);
            mesh.colors.push_back({1, 1, 1});
        }
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        penX += g.advance * scale;
    }
    std::uint64_t id = mesh.positions.empty() ? 0 : renderer.uploadMesh(mesh);
    textCache_[key] = id;
    return id;
}

void DriveHud::updateMinimap(
    render::IRenderer& renderer, const assets::CollisionWorld* world,
    const std::unordered_map<std::uint32_t, assets::SimSurface>& surfaces,
    const core::Vec3& playerPos) {
    if (roadDisc_ == 0) return;
    if (minimapSheetTex_ != 0) {
        constexpr float kSheetSpanM = 6660.0f;
        constexpr float kDisplaySpanM = 256.0f;
        const float pxPerM = 1024.0f / kSheetSpanM;
        float playerPx = 512.0f + (playerPos.x - 2100.0f) * pxPerM;
        float playerPy = 512.0f + (1725.0f - playerPos.y) * pxPerM;
        float winHalfPx = kDisplaySpanM * 0.5f * pxPerM;
        playerPx = std::clamp(playerPx, winHalfPx, 1024.0f - winHalfPx);
        playerPy = std::clamp(playerPy, winHalfPx, 1024.0f - winHalfPx);
        render::MeshData mesh = discMesh();
        const float uvScale = (kDisplaySpanM / kSheetSpanM);
        for (size_t i = 0; i < mesh.positions.size(); ++i) {
            mesh.uvs[i] = {(playerPx / 1024.0f) + mesh.positions[i].x * uvScale,
                           (playerPy / 1024.0f) + mesh.positions[i].y * uvScale};
        }
        renderer.updateMesh(roadDisc_, mesh);
        return;
    }
    if (!world) return;
    constexpr float kCanvasSpan = 384.0f;  // metres across the 256px canvas
    constexpr float kDisplaySpan = 256.0f; // metres across the disc
    constexpr int kCanvas = 512;
    const bool needCanvas = !canvasReady_ ||
                            std::abs(playerPos.x - canvasCentre_.x) > 64.0f ||
                            std::abs(playerPos.y - canvasCentre_.y) > 64.0f;
    if (needCanvas) {
        canvasCentre_ = playerPos;
        std::vector<std::byte> pixels(static_cast<size_t>(kCanvas * kCanvas * 4));
        for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
            pixels[i] = std::byte{18};
            pixels[i + 1] = std::byte{20};
            pixels[i + 2] = std::byte{24};
            pixels[i + 3] = std::byte{255};
        }
        const float scale = kCanvas / kCanvasSpan;  // px per metre
        auto projPt = [&](const core::Vec3& w, float& px, float& py) {
            px = (w.x - canvasCentre_.x) * scale + kCanvas * 0.5f;
            py = kCanvas * 0.5f - (w.y - canvasCentre_.y) * scale;
        };
        for (const assets::CollisionTriangle& tri : world->triangles) {
            if (std::abs(tri.normal.z) < 0.2f || (tri.flags & 0x08u) != 0) continue;
            core::Vec3 c{(tri.v[0].x + tri.v[1].x + tri.v[2].x) / 3.0f,
                         (tri.v[0].y + tri.v[1].y + tri.v[2].y) / 3.0f,
                         (tri.v[0].z + tri.v[1].z + tri.v[2].z) / 3.0f};
            if (std::abs(c.x - canvasCentre_.x) > 210.0f || std::abs(c.y - canvasCentre_.y) > 210.0f)
                continue;
            if (c.z < playerPos.z - 30.0f || c.z > playerPos.z + 12.0f) continue;
            if (tri.surfaceHash == 0 || minimapSurfaceLoose(tri.surfaceHash, surfaces)) continue;
            float xs[3], ys[3];
            for (int k = 0; k < 3; ++k) projPt(tri.v[k], xs[k], ys[k]);
            int x0 = std::max(0, static_cast<int>(std::floor(std::min({xs[0], xs[1], xs[2]}))));
            int x1 = std::min(kCanvas - 1, static_cast<int>(std::ceil(std::max({xs[0], xs[1], xs[2]}))));
            int y0 = std::max(0, static_cast<int>(std::floor(std::min({ys[0], ys[1], ys[2]}))));
            int y1 = std::min(kCanvas - 1, static_cast<int>(std::ceil(std::max({ys[0], ys[1], ys[2]}))));
            float denom = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2]);
            if (std::abs(denom) < 1e-9f) continue;
            for (int py = y0; py <= y1; ++py) {
                for (int px = x0; px <= x1; ++px) {
                    float fx = px + 0.5f, fy = py + 0.5f;
                    float w0 = ((ys[1] - ys[2]) * (fx - xs[2]) + (xs[2] - xs[1]) * (fy - ys[2])) / denom;
                    float w1 = ((ys[2] - ys[0]) * (fx - xs[2]) + (xs[0] - xs[2]) * (fy - ys[2])) / denom;
                    float w2 = 1.0f - w0 - w1;
                    if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                    size_t at = static_cast<size_t>((py * kCanvas + px) * 4);
                    const bool asphalt = tri.surfaceHash == 0x19db2f1eu;
                    pixels[at] = std::byte{static_cast<unsigned char>(asphalt ? 172 : 128)};
                    pixels[at + 1] = std::byte{static_cast<unsigned char>(asphalt ? 166 : 124)};
                    pixels[at + 2] = std::byte{static_cast<unsigned char>(asphalt ? 154 : 116)};
                    pixels[at + 3] = std::byte{255};
                }
            }
        }
        render::TextureData tex;
        tex.width = kCanvas;
        tex.height = kCanvas;
        tex.format = render::TextureFormat::Rgba8;
        tex.hasAlpha = false;
        tex.pixels = std::move(pixels);
        std::uint64_t fresh = renderer.uploadTexture(tex);
        if (fresh != 0) {
            if (minimapCanvasTex_ != 0) renderer.deleteTexture(minimapCanvasTex_);
            minimapCanvasTex_ = fresh;
            canvasReady_ = true;
        }
    }
    if (!canvasReady_) return;
    // Pan UVs: disc centre samples the player position in the canvas.
    render::MeshData mesh = discMesh();
    float cu = 0.5f + (playerPos.x - canvasCentre_.x) / kCanvasSpan;
    float cv = 0.5f - (playerPos.y - canvasCentre_.y) / kCanvasSpan;
    const float uvScale = kDisplaySpan / kCanvasSpan;
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        mesh.uvs[i] = {cu + mesh.positions[i].x * uvScale, cv + mesh.positions[i].y * uvScale};
    }
    renderer.updateMesh(roadDisc_, mesh);
}

bool DriveHud::initDigitFont(fs::IFileSystem& fs, render::IRenderer& renderer) {
    auto arc = fs::openArchive(fs, "FRONTEND/FrontB.lzc");
    if (!arc) return false;
    std::optional<assets::FrontendFont> found;
    for (size_t i = 0; i < arc->entries().size(); ++i) {
        if ((arc->entries()[i].typeId & 0x7fffffffu) != 0x30201u) continue;
        auto payload = arc->read(i);
        if (!payload) continue;
        auto font = assets::parseFont(*payload);
        if (!font || font->glyphs.empty()) continue;
        if (upperOf(font->name).find("CUSTOM_NUMBERS") != std::string::npos) {
            found = std::move(*font);
            break;
        }
    }
    if (!found) return false;
    for (assets::DecodedTexture& tex : assets::parseTextures(*arc)) {
        if (upperOf(tex.name).find("CUSTOM_NUMBERS") == std::string::npos) continue;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                      : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                      : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                   : render::TextureFormat::Dxt5;
        data.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        data.pixels = tex.pixels;
        digitTexture_ = renderer.uploadTexture(data);
        digitAtlasW_ = static_cast<float>(std::max(tex.width, 1));
        digitAtlasH_ = static_cast<float>(std::max(tex.height, 1));
        break;
    }
    if (digitTexture_ == 0) return false;
    digitFont_ = std::move(*found);
    digitCellH_ = 1.0f;
    for (const assets::FrontendGlyph& g : digitFont_.glyphs) {
        digitGlyphs_[g.code] = &g;
        digitCellH_ = std::max(digitCellH_, static_cast<float>(g.topOffset + g.height));
    }
    core::logInfo(std::format("drive hud: digit font {} ({} glyphs)", digitFont_.name,
                              digitFont_.glyphs.size()));
    return true;
}

void DriveHud::drawDigitText(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                             const std::string& text, float cx, float cy, float heightUnits,
                             const core::Vec3& color, bool rightAlign) {
    if (digitTexture_ == 0 || text.empty()) {
        drawText(renderer, proj, order, text, cx, cy, heightUnits, color);
        return;
    }
    float scale = heightUnits / digitCellH_;
    float totalW = 0.0f;
    for (unsigned char ch : text) {
        auto it = digitGlyphs_.find(ch);
        totalW += (it != digitGlyphs_.end() ? it->second->advance : 26) * scale;
    }
    float penX = rightAlign ? cx - totalW : cx - totalW * 0.5f;
    for (unsigned char ch : text) {
        auto git = digitGlyphs_.find(ch);
        if (git == digitGlyphs_.end()) {
            penX += 26.0f * scale;
            continue;
        }
        std::string key = std::format("{}|{:.3f}", std::string(1, static_cast<char>(ch)), scale);
        std::uint64_t meshId = 0;
        auto cached = digitCache_.find(key);
        if (cached != digitCache_.end()) {
            meshId = cached->second;
        } else {
            render::MeshData mesh;
            mesh.transparent = true;
            const assets::FrontendGlyph& g = *git->second;
            float gw = g.width * scale, gh = g.height * scale;
            float x0 = g.bearingX * scale;
            float y0 = -digitCellH_ * scale * 0.5f + g.topOffset * scale;
            core::Vec3 corners[4] = {
                {x0, y0, 0}, {x0 + gw, y0, 0}, {x0 + gw, y0 + gh, 0}, {x0, y0 + gh, 0}};
            float u0 = g.atlasX / digitAtlasW_, v0 = g.atlasY / digitAtlasH_;
            float u1 = (g.atlasX + g.width) / digitAtlasW_, v1 = (g.atlasY + g.height) / digitAtlasH_;
            core::Vec2 uvs[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
            for (int k = 0; k < 4; ++k) {
                mesh.positions.push_back(corners[k]);
                mesh.normals.push_back({0, 0, 1});
                mesh.uvs.push_back(uvs[k]);
                mesh.colors.push_back({1, 1, 1});
            }
            mesh.indices = {0, 1, 2, 0, 2, 3};
            meshId = mesh.positions.empty() ? 0 : renderer.uploadMesh(mesh);
            digitCache_[key] = meshId;
        }
        if (meshId != 0) {
            renderer.setTint(color);
            renderer.setMatrices(core::Mat4::identity(), proj,
                                 core::Mat4::translation({penX, cy, -1.0f + order * 0.05f}));
            renderer.bindTexture(digitTexture_);
            renderer.drawMesh(meshId);
            ++order;
        }
        penX += git->second->advance * scale;
    }
}

void DriveHud::drawText(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                        const std::string& text, float cx, float cy, float heightUnits,
                        const core::Vec3& color) {
    if (!fontReady_ || text.empty()) return;
    float scale = heightUnits / cellH_;
    std::uint64_t mesh = textMesh(renderer, text, scale);
    if (mesh == 0) return;
    float offsetX = cx - textWidth(text, scale) * 0.5f;
    auto pass = [&](float ox, float oy, const core::Vec3& tint) {
        renderer.setTint(tint);
        renderer.setMatrices(core::Mat4::identity(), proj,
                             core::Mat4::translation({offsetX + ox, cy + oy, -1.0f + order * 0.05f}));
        renderer.bindTexture(fontTexture_);
        renderer.drawMesh(mesh);
        ++order;
    };
    pass(2.0f, 2.0f, {0.05f, 0.05f, 0.06f});
    pass(0.0f, 0.0f, color);
}

void DriveHud::draw(render::IRenderer& renderer, float aspect, const DriveHudState& state) {
    if (!gaugeReady_ && !fontReady_) return;
    if (const char* e = std::getenv("NFSMW_HUD")) {
        if (std::atoi(e) == 0) return;
    }
    float halfW = kHalfHeight * (aspect > 0.0f ? aspect : 1.0f);
    core::Mat4 proj =
        core::Mat4::orthographic(-halfW, halfW, kHalfHeight, -kHalfHeight, -1000.0f, 1000.0f);
    renderer.setDepthTestEnabled(false);
    float order = 0.0f;
    auto zOf = [&]() { return -1.0f + order * 0.05f; };
    auto drawMeshAt = [&](std::uint64_t meshId, std::uint64_t tex, const core::Mat4& model,
                          const core::Vec3& tint) {
        if (meshId == 0) return;
        renderer.setTint(tint);
        renderer.setMatrices(core::Mat4::identity(), proj, model);
        renderer.bindTexture(tex);
        renderer.drawMesh(meshId);
        ++order;
    };
    auto quadAt = [&](std::uint64_t meshId, std::uint64_t tex, float cx, float cy, float w, float h,
                      float rotDeg, const core::Vec3& tint) {
        float rot = rotDeg * std::numbers::pi_v<float> / 180.0f;
        core::Mat4 model = core::Mat4::translation({cx, cy, zOf()}) * core::Mat4::rotationZ(rot) *
                           scaleMat(w, h, 1.0f);
        drawMeshAt(meshId, tex, model, tint);
    };

    const core::Vec3 kOrange{1.0f, 0.765f, 0.45f};
    // Corner-anchored clusters: dial/minimap centres sit 102 units
    // in from the right/bottom screen edges at any aspect, instead
    // of fixed design-space centres that leave huge side gaps on
    // wider screens.
    const float kCx = halfW - 102.0f, kCy = kHalfHeight - 102.0f;

    if (gaugeReady_) {
        // --- Tachometer dial (single circular cluster) ---
        // Fill disc (the P8 fill texture is HUFF-coded in this install).
        core::Mat4 fillModel = core::Mat4::translation({kCx, kCy, zOf()}) * scaleMat(74, 74, 1);
        drawMeshAt(fillDisc_, 0, fillModel, {1, 1, 1});
        // Rim arcs: two dim copies + two mirrored full copies tile the rim.
        quadAt(rimDimQuad_, backing2Tex_, kCx - 1, kCy - 1, 152, 150, -40, {1, 1, 1});
        quadAt(rimDimQuad_, backing2Tex_, kCx + 0.5f, kCy + 0.5f, 152, 150, 140, {1, 1, 1});
        quadAt(unitQuad_, backing2Tex_, kCx - 1, kCy - 1, 152, -150, 0, {0.88f, 0.52f, 0.22f});
        // Tick lines, then the redline sector over them.
        quadAt(unitQuad_, linesTex_, kCx, kCy - 1, 133, 128, 0, {0.92f, 0.92f, 0.92f});
        core::Mat4 arcModel = core::Mat4::translation({kCx, kCy, zOf()});
        drawMeshAt(redlineArc_, 0, arcModel, {1, 1, 1});
        // Needle: sweep 230 deg starting at 64 deg (cw-positive).
        {
            float frac = std::clamp(state.rpm / std::max(linesMaxRpm_, 1.0f), 0.0f, 1.0f);
            float angle = (64.0f + 230.0f * frac) * std::numbers::pi_v<float> / 180.0f;
            core::Mat4 model = core::Mat4::translation({kCx, kCy - 1, zOf()}) *
                               core::Mat4::rotationZ(angle) * scaleMat(0.95f, 0.95f, 1.0f);
            drawMeshAt(needleQuad_, needleTex_, model, kOrange);
        }
        // Shift light inside the dial + N2O pod icon (dimmed).
        if (shiftTex_ != 0) {
            core::Vec3 tint = state.rpmNorm > 0.9f ? core::Vec3{1, 1, 1} : core::Vec3{0.3f, 0.3f, 0.3f};
            quadAt(unitQuad_, shiftTex_, kCx - 6, kCy - 21, 20, 20, 0, tint);
        }
        if (n20Tex_ != 0) quadAt(unitQuad_, n20Tex_, kCx - 66, kCy + 64, 30, 30, 0, {0.55f, 0.6f, 0.35f});

        // --- Minimap (backing disc + rim + player arrow; dynamic
        // road map texture is generated at runtime by the original
        // game and is not reproduced yet). ---
        const float mx = -kCx, my = kCy;
        core::Mat4 mapModel = core::Mat4::translation({mx, my, zOf()}) * scaleMat(136, 136, 1);
        drawMeshAt(discQuad_, minimapTex_, mapModel, {0.02f, 0.02f, 0.02f});
        if (minimapSheetTex_ != 0)
            drawMeshAt(roadDisc_, minimapSheetTex_, mapModel, {1, 1, 1});
        else if (canvasReady_)
            drawMeshAt(roadDisc_, minimapCanvasTex_, mapModel, {1, 1, 1});
        quadAt(unitQuad_, backing2Tex_, mx, my, 142, 140, 0, {0.45f, 0.38f, 0.28f});
        quadAt(unitQuad_, backing2Tex_, mx, my, 142, 140, 180, {0.45f, 0.38f, 0.28f});
        auto drawPoi = [&](float px, float py, std::uint64_t tex) {
            if (tex == 0) return;
            float dx = px - state.playerPos.x;
            float dy = py - state.playerPos.y;
            if (dx * dx + dy * dy > 128.0f * 128.0f) return;
            quadAt(unitQuad_, tex, mx + dx / 256.0f * 136.0f, my - dy / 256.0f * 136.0f, 15, 15, 0,
                   {1, 1, 1});
        };
        if (!pois_.empty()) {
            for (const assets::MinimapPoiPos& poi : pois_) {
                std::uint64_t tex = poi.kind == 0   ? safehouseIconTex_
                                    : poi.kind == 1 ? carlotIconTex_
                                                    : chopshopIconTex_;
                drawPoi(poi.position.x, poi.position.y, tex);
            }
        } else {
            for (const MinimapPoi& poi : kPois)
                drawPoi(poi.x, poi.y, poi.safehouse ? safehouseIconTex_ : carlotIconTex_);
        }
        if (playerIconTex_ != 0) {
            float rotDeg = 90.0f - state.yawRad * 180.0f / std::numbers::pi_v<float>;
            quadAt(unitQuad_, playerIconTex_, mx - 1, my, 14.5f, 16.5f, rotDeg, kOrange);
        }
    }

    const core::Vec3 amber{1.0f, 0.72f, 0.3f};
    // Digital speed inside the dial, right-aligned ending at x=248,
    // on a dark amber LCD box.
    {
        std::string speedText = std::to_string(static_cast<int>(std::lround(state.speedKmh)));
        float scale = 22.0f / cellH_;
        float w = fontReady_ ? textWidth(speedText, scale) : 34.0f;
        quadAt(darkBox_, 0, kCx + 18.0f - w * 0.5f, kCy + 20, w + 12, 30, 0, {1, 1, 1});
        drawDigitText(renderer, proj, order, speedText, kCx + 18.0f, kCy + 20, 24, amber, true);
    }
    drawText(renderer, proj, order, "KM/H", kCx, kCy + 41, 13, {0.8f, 0.75f, 0.65f});
    // Gear digit in a small box, upper-right inside the dial.
    {
        std::string gearText = state.gear == -2 ? "R" : (state.gear == -1 ? "N" : std::to_string(state.gear));
        quadAt(darkBox_, 0, kCx + 26, kCy - 18, 30, 26, 0, {1, 1, 1});
        drawDigitText(renderer, proj, order, gearText, kCx + 26, kCy - 18, 20, amber, false);
    }
    renderer.setDepthTestEnabled(true);
}

}  // namespace nfsmw::app
