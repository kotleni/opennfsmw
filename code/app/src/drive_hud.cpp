// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive_hud.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>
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

// Solid dial fill disc, radius 1 (scaled per draw), dark warm tint.
render::MeshData fillDiscMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    constexpr int kSeg = 40;
    auto push = [&](core::Vec3 p) {
        mesh.positions.push_back(p);
        mesh.normals.push_back({0, 0, 1});
        mesh.uvs.push_back({0, 0});
        mesh.colors.push_back({0.13f, 0.105f, 0.065f});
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
            mesh.colors.push_back({0.85f, 0.08f, 0.08f});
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
    if (backing2Tex_ != 0 && linesTex_ != 0 && needleTex_ != 0) {
        unitQuad_ = renderer.uploadMesh(unitQuadMesh(1.0f));
        rimDimQuad_ = renderer.uploadMesh(unitQuadMesh(0.24f));
        needleQuad_ = renderer.uploadMesh(needleMesh());
        discQuad_ = renderer.uploadMesh(discMesh());
        fillDisc_ = renderer.uploadMesh(fillDiscMesh());
        redlineArc_ = renderer.uploadMesh(redlineArcMesh());
        gaugeReady_ = unitQuad_ != 0 && needleQuad_ != 0 && discQuad_ != 0 && fillDisc_ != 0;
    }
    if (!gaugeReady_) core::logWarn("drive hud: gauge textures unavailable, text-only HUD");
    else
        core::logInfo(std::format("drive hud: gauges ready (lines {}, minimap {})", linesPrefix,
                                  minimapTex_ != 0 ? "yes" : "no"));
    initFont(fs, renderer);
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
    const core::Vec3 kChartreuse{0.761f, 0.949f, 0.259f};
    const float kCx = 221.0f, kCy = 141.0f;  // tach dial centre (design coords)

    if (gaugeReady_) {
        // --- Tachometer dial (single circular cluster) ---
        // Fill disc (the P8 fill texture is HUFF-coded in this install).
        core::Mat4 fillModel = core::Mat4::translation({kCx, kCy, zOf()}) * scaleMat(74, 74, 1);
        drawMeshAt(fillDisc_, 0, fillModel, {1, 1, 1});
        // Rim arcs: two dim copies + two mirrored full copies tile the rim.
        quadAt(rimDimQuad_, backing2Tex_, 220, 140, 152, 150, -40, {1, 1, 1});
        quadAt(rimDimQuad_, backing2Tex_, 221.5f, 141.5f, 152, 150, 140, {1, 1, 1});
        quadAt(unitQuad_, backing2Tex_, 220, 140, 152, -150, 0, kOrange);
        quadAt(unitQuad_, backing2Tex_, 221.7f, 141.8f, -152, 150, 0, kChartreuse);
        // Redline sector + tick lines.
        core::Mat4 arcModel = core::Mat4::translation({kCx, kCy, zOf()});
        drawMeshAt(redlineArc_, 0, arcModel, {1, 1, 1});
        quadAt(unitQuad_, linesTex_, kCx, kCy - 1, 133, 128, 0, {0.92f, 0.92f, 0.92f});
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
            quadAt(unitQuad_, shiftTex_, 215, 120, 20, 20, 0, tint);
        }
        if (n20Tex_ != 0) quadAt(unitQuad_, n20Tex_, 155, 205, 30, 30, 0, {0.55f, 0.6f, 0.35f});

        // --- Minimap (backing disc + rim + player arrow; dynamic
        // road map texture is generated at runtime by the original
        // game and is not reproduced yet). ---
        const float mx = -221.0f, my = 139.0f;
        core::Mat4 mapModel = core::Mat4::translation({mx, my, zOf()}) * scaleMat(136, 136, 1);
        drawMeshAt(discQuad_, minimapTex_, mapModel, {0.02f, 0.02f, 0.02f});
        quadAt(unitQuad_, backing2Tex_, mx, my, 154, 152, 0, {0.72f, 0.58f, 0.38f});
        quadAt(unitQuad_, backing2Tex_, mx, my, 154, 152, 180, {0.72f, 0.58f, 0.38f});
        if (playerIconTex_ != 0) {
            float rotDeg = 90.0f - state.yawRad * 180.0f / std::numbers::pi_v<float>;
            quadAt(unitQuad_, playerIconTex_, mx - 1, my, 20, 22, rotDeg, kOrange);
        }
    }

    const core::Vec3 white{1, 1, 1};
    // Digital speed inside the dial, right-aligned ending at x=248.
    {
        std::string speedText = std::to_string(static_cast<int>(std::lround(state.speedKmh)));
        float scale = 22.0f / cellH_;
        float w = fontReady_ ? textWidth(speedText, scale) : 0.0f;
        drawText(renderer, proj, order, speedText, 248.0f - w * 0.5f, 151, 22, white);
    }
    drawText(renderer, proj, order, "KM/H", kCx, 180, 13, {0.85f, 0.85f, 0.85f});
    std::string gearText = state.gear == -2 ? "R" : (state.gear == -1 ? "N" : std::to_string(state.gear));
    drawText(renderer, proj, order, gearText, 232, 109, 16, {0.95f, 0.9f, 0.75f});
    renderer.setDepthTestEnabled(true);
}

}  // namespace nfsmw::app
