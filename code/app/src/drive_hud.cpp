// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive_hud.hpp>
#include <assets/texture.hpp>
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

core::Mat4 scaleMat(float sx, float sy, float sz) {
    core::Mat4 m = core::Mat4::identity();
    m.m[0] = sx;
    m.m[5] = sy;
    m.m[10] = sz;
    return m;
}

std::string stemOf(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = file.find_last_of('.');
    return dot == std::string::npos ? file : file.substr(0, dot);
}

render::MeshData unitQuadMesh() {
    render::MeshData mesh;
    mesh.transparent = true;
    mesh.positions = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0}};
    mesh.normals.assign(4, core::Vec3{0, 0, 1});
    mesh.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    mesh.colors.assign(4, core::Vec3{1, 1, 1});
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

// Needle geometry: the texture's pivot is its centre (counterweight
// cap towards the top edge, needle tip at the bottom edge). Geometry
// spans y -64..64 around the origin; drawNeedle rotates by pi + sweep
// so the tip (+y end) follows the gauge sweep.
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
    backingTex_ = loadTexture(fs, renderer, "GLOBAL/HUDTEXRACE.BIN", "METER_BACKING", false);
    const char* linesPrefix = redlineRpm <= 7500.0f   ? "7000_LINES"
                              : redlineRpm <= 8500.0f ? "8000_LINES"
                              : redlineRpm <= 9500.0f ? "9000_LINES"
                                                      : "10000_LINES";
    linesTex_ = loadTexture(fs, renderer, "GLOBAL/HUDS_Custom_00.bin", linesPrefix, true);
    needleTex_ = loadTexture(fs, renderer, "GLOBAL/HUDS_Custom_00.bin", "TACH_NEEDLE", true);
    shiftTex_ = loadTexture(fs, renderer, "GLOBAL/InGameA.bun", "SHIFT_UP_ICON", false);
    if (backingTex_ != 0 && needleTex_ != 0) {
        unitQuad_ = renderer.uploadMesh(unitQuadMesh());
        needleQuad_ = renderer.uploadMesh(needleMesh());
        gaugeReady_ = unitQuad_ != 0 && needleQuad_ != 0;
    }
    if (!gaugeReady_) core::logWarn("drive hud: gauge textures unavailable, text-only HUD");
    else
        core::logInfo(std::format("drive hud: gauges ready (lines {}, shift {})",
                                  linesTex_ != 0 ? linesPrefix : "none",
                                  shiftTex_ != 0 ? "yes" : "no"));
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
    renderer.setTint({1, 1, 1});
    renderer.setWireframe(false);
    float order = 0.0f;

    auto drawQuad = [&](std::uint64_t tex, float cx, float cy, float w, float h) {
        if (tex == 0 || unitQuad_ == 0) return;
        core::Mat4 model = core::Mat4::translation({cx, cy, -1.0f + order * 0.05f}) *
                           scaleMat(w, h, 1.0f);
        renderer.setMatrices(core::Mat4::identity(), proj, model);
        renderer.bindTexture(tex);
        renderer.drawMesh(unitQuad_);
        ++order;
    };
    auto drawNeedle = [&](float cx, float cy, float frac) {
        if (needleTex_ == 0 || needleQuad_ == 0) return;
        constexpr float kSweep = 2.094f;  // 120 degrees each way from vertical
        float f = std::clamp(frac, 0.0f, 1.0f);
        float angle = std::numbers::pi_v<float> - kSweep + 2.0f * kSweep * f;
        core::Mat4 model = core::Mat4::translation({cx, cy, -1.0f + order * 0.05f}) *
                           core::Mat4::rotationZ(angle) * scaleMat(0.95f, 0.95f, 1.0f);
        renderer.setMatrices(core::Mat4::identity(), proj, model);
        renderer.bindTexture(needleTex_);
        renderer.drawMesh(needleQuad_);
        ++order;
    };

    if (gaugeReady_) {
        // Right dial: tachometer. Left dial: speedometer.
        drawQuad(backingTex_, 221, 141, 162, 160);
        drawQuad(linesTex_, 221, 141, 146, 146);
        drawNeedle(221, 141, state.rpmNorm);
        drawQuad(backingTex_, -221, 139, 162, 160);
        drawNeedle(-221, 139, state.speedKmh / 320.0f);
        if (shiftTex_ != 0 && state.rpmNorm > 0.9f) drawQuad(shiftTex_, 215, 120, 26, 26);
    }

    const core::Vec3 white{1, 1, 1};
    drawText(renderer, proj, order, std::to_string(static_cast<int>(std::lround(state.speedKmh))),
             221, 141 + 54, 34, white);
    drawText(renderer, proj, order, "KM/H", 221, 141 + 82, 15, {0.75f, 0.78f, 0.85f});
    std::string gearText = state.gear == -2 ? "R" : (state.gear == -1 ? "N" : std::to_string(state.gear));
    drawText(renderer, proj, order, gearText, 221, 141 - 34, 30, {1.0f, 0.8f, 0.25f});
    renderer.setDepthTestEnabled(true);
}

}  // namespace nfsmw::app
