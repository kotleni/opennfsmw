// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend.hpp>
#include <cctype>
#include <cmath>
#include <core/log.hpp>
#include <format>

namespace nfsmw::app {

namespace {

std::uint32_t scriptHashFE(const std::string& text) {
    std::uint32_t h = 0xFFFFFFFFu;
    for (char ch : text) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        h = h * 33u + c;
    }
    return h;
}

}  // namespace

namespace {

render::MeshData makeQuad(const core::Vec3 corners[4], const core::Vec2 uvs[4],
                          const core::Vec3& color, bool transparent) {
    render::MeshData mesh;
    mesh.transparent = transparent;
    for (int i = 0; i < 4; ++i) {
        mesh.positions.push_back(corners[i]);
        mesh.normals.push_back({0, 0, 1});
        mesh.uvs.push_back(uvs[i]);
        mesh.colors.push_back(color);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

std::string formatCost(std::int32_t cost) {
    std::string digits = std::to_string(cost);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ",";
        out += digits[i];
    }
    return "$" + out;
}

constexpr float kPanelHalfW = 320.0f;
constexpr float kPanelHalfH = 185.0f;
constexpr float kRowH = 28.0f;
constexpr int kVisibleRows = 12;

}  // namespace

void FrontendRunner::openInventory() {
    inventoryOpen_ = true;
    if (inventoryBuilt_ || vehicles_.empty()) return;
    inventoryBuilt_ = true;
    core::Vec3 panel[4] = {{-kPanelHalfW, -kPanelHalfH, 0},
                           {kPanelHalfW, -kPanelHalfH, 0},
                           {kPanelHalfW, kPanelHalfH, 0},
                           {-kPanelHalfW, kPanelHalfH, 0}};
    core::Vec2 zeroUv[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
    inventoryPanel_ = renderer_->uploadMesh(makeQuad(panel, zeroUv, {0.03f, 0.04f, 0.08f}, true));
    float cellH = 32.0f;
    for (const auto& g : titleFont_ ? titleFont_->glyphs : std::vector<assets::FrontendGlyph>{})
        cellH = std::max(cellH, static_cast<float>(g.topOffset + g.height));
    auto findGlyph = [&](unsigned char ch) -> const assets::FrontendGlyph* {
        auto it = glyphByCode_.find(ch);
        if (it != glyphByCode_.end()) return it->second;
        if (ch >= 'a' && ch <= 'z') {
            auto up = glyphByCode_.find(static_cast<unsigned char>(ch - 'a' + 'A'));
            if (up != glyphByCode_.end()) return up->second;
        }
        return nullptr;
    };
    auto upperCopy = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return s;
    };
    inventoryVisible_.clear();
    for (size_t i = 0; i < vehicles_.size(); ++i) {
        bool owned = !profile_ || std::find(profile_->ownedCars.begin(), profile_->ownedCars.end(),
                                            vehicleDirs_[i]) != profile_->ownedCars.end();
        if (owned) inventoryVisible_.push_back(static_cast<int>(i));
    }
    for (size_t vi = 0; vi < inventoryVisible_.size(); ++vi) {
        const auto& v = vehicles_[static_cast<size_t>(inventoryVisible_[vi])];
        std::string line =
            upperCopy(v.name) + "  " + upperCopy(v.manufacturer) + "  " + formatCost(v.cost);
        float centreY = -kPanelHalfH + kRowH * 0.5f + static_cast<float>(vi) * kRowH;
        render::MeshData mesh;
        mesh.transparent = true;
        float penX = -kPanelHalfW + 16.0f;
        for (unsigned char ch : line) {
            const assets::FrontendGlyph* gp = findGlyph(ch);
            if (!gp) {
                penX += 8.0f;
                continue;
            }
            const auto& g = *gp;
            float x0 = penX + g.bearingX;
            float y0 = centreY - cellH * 0.5f + g.topOffset;
            core::Vec3 corners[4] = {{x0, y0, 0},
                                     {x0 + g.width, y0, 0},
                                     {x0 + g.width, y0 + g.height, 0},
                                     {x0, y0 + g.height, 0}};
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
            mesh.indices.insert(mesh.indices.end(),
                                {base, base + 1, base + 2, base, base + 2, base + 3});
            penX += g.advance;
        }
        inventoryRowMeshes_.push_back(renderer_->uploadMesh(mesh));
        std::array<std::uint64_t, 4> cornersMeshes{};
        float rowTop = centreY - kRowH * 0.5f;
        float cx[4] = {-kPanelHalfW + 6, kPanelHalfW - 6, kPanelHalfW - 6, -kPanelHalfW + 6};
        float cy[4] = {rowTop + 6, rowTop + 6, rowTop + kRowH - 6, rowTop + kRowH - 6};
        for (int c = 0; c < 4; ++c) {
            float cs = std::cos(static_cast<float>(c) * 1.5707963f);
            float sn = std::sin(static_cast<float>(c) * 1.5707963f);
            core::Vec3 corners[4];
            for (int k = 0; k < 4; ++k) {
                float lx = (k == 1 || k == 2) ? 6.0f : -6.0f;
                float ly = k >= 2 ? 6.0f : -6.0f;
                corners[k] = {cx[c] + lx * cs - ly * sn, cy[c] + lx * sn + ly * cs, 0};
            }
            core::Vec2 uvs[4] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
            cornersMeshes[static_cast<size_t>(c)] =
                renderer_->uploadMesh(makeQuad(corners, uvs, {1, 1, 1}, true));
        }
        inventoryRowCorners_.push_back(cornersMeshes);
    }
}

void FrontendRunner::drawInventory(const core::Mat4& proj, float& order) {
    if (!inventoryOpen_ || !inventoryBuilt_ || vehicles_.empty()) return;
    auto drawWithOrder = [&](std::uint64_t mesh, std::uint64_t tex) {
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(tex);
        renderer_->drawMesh(mesh);
        order += 1.0f;
    };
    drawWithOrder(inventoryPanel_, 0);
    int n = static_cast<int>(inventoryVisible_.size());
    int start = std::clamp(inventoryIndex_ - 5, 0, std::max(0, n - kVisibleRows));
    int end = std::min(n, start + kVisibleRows);
    for (int i = start; i < end; ++i)
        drawWithOrder(inventoryRowMeshes_[static_cast<size_t>(i)], fontTexture_);
    if (cornerTexture_ != 0 && inventoryIndex_ >= 0 && inventoryIndex_ < n) {
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(cornerTexture_);
        for (int c = 0; c < 4; ++c)
            renderer_->drawMesh(
                inventoryRowCorners_[static_cast<size_t>(inventoryIndex_)][static_cast<size_t>(c)]);
    }
}

std::uint64_t FrontendRunner::buildTextMesh(const std::string& text, float centreX, float centreY,
                                            float scale, const core::Vec3& color) {
    if (!titleFont_) return 0;
    float cellH = 32.0f;
    for (const auto& g : titleFont_->glyphs)
        cellH = std::max(cellH, static_cast<float>(g.topOffset + g.height));
    auto findGlyph = [&](unsigned char ch) -> const assets::FrontendGlyph* {
        auto it = glyphByCode_.find(ch);
        if (it != glyphByCode_.end()) return it->second;
        if (ch >= 'a' && ch <= 'z') {
            auto up = glyphByCode_.find(static_cast<unsigned char>(ch - 'a' + 'A'));
            if (up != glyphByCode_.end()) return up->second;
        }
        return nullptr;
    };
    float total = 0.0f;
    for (unsigned char ch : text)
        if (const auto* g = findGlyph(ch)) total += g->advance * scale;
    render::MeshData mesh;
    mesh.transparent = true;
    float penX = centreX - total * 0.5f;
    for (unsigned char ch : text) {
        const assets::FrontendGlyph* gp = findGlyph(ch);
        if (!gp) {
            penX += 8.0f * scale;
            continue;
        }
        const auto& g = *gp;
        float gw = g.width * scale, gh = g.height * scale;
        float x0 = penX + g.bearingX * scale;
        float y0 = centreY - cellH * scale * 0.5f + g.topOffset * scale;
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
            mesh.colors.push_back(color);
        }
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
        penX += g.advance * scale;
    }
    return mesh.positions.empty() ? 0 : renderer_->uploadMesh(mesh);
}

std::uint64_t FrontendRunner::buildTextMeshAt(const FontView& view, const std::string& text,
                                              float x, float y, float scaleX, float scaleY,
                                              const core::Vec3& color, bool centre) {
    auto findGlyph = [&](unsigned char ch) -> const assets::FrontendGlyph* {
        auto it = view.glyphs.find(ch);
        if (it != view.glyphs.end()) return it->second;
        if (ch >= 'a' && ch <= 'z') {
            auto up = view.glyphs.find(static_cast<unsigned char>(ch - 'a' + 'A'));
            if (up != view.glyphs.end()) return up->second;
        }
        return nullptr;
    };
    render::MeshData mesh;
    mesh.transparent = true;
    float penX = x;
    if (centre) {
        float total = 0.0f;
        for (unsigned char ch : text)
            if (const auto* g = findGlyph(ch)) total += g->advance * scaleX;
        penX -= total * 0.5f;
    }
    for (unsigned char ch : text) {
        const assets::FrontendGlyph* gp = findGlyph(ch);
        if (!gp) {
            penX += 8.0f * scaleX;
            continue;
        }
        const auto& g = *gp;
        float gw = g.width * scaleX, gh = g.height * scaleY;
        float x0 = penX + g.bearingX * scaleX;
        float y0 = y - view.cellH * scaleY * 0.5f + g.topOffset * scaleY;
        core::Vec3 corners[4] = {
            {x0, y0, 0}, {x0 + gw, y0, 0}, {x0 + gw, y0 + gh, 0}, {x0, y0 + gh, 0}};
        float u0 = g.atlasX / view.atlasW, v0 = g.atlasY / view.atlasH;
        float u1 = (g.atlasX + g.width) / view.atlasW, v1 = (g.atlasY + g.height) / view.atlasH;
        core::Vec2 uvs[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size());
        for (int k = 0; k < 4; ++k) {
            mesh.positions.push_back(corners[k]);
            mesh.normals.push_back({0, 0, 1});
            mesh.uvs.push_back(uvs[k]);
            mesh.colors.push_back(color);
        }
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
        penX += g.advance * scaleX;
    }
    return mesh.positions.empty() ? 0 : renderer_->uploadMesh(mesh);
}

void FrontendRunner::drawNameEntry(const core::Mat4& proj, float& order) {
    auto drawWithOrder = [&](std::uint64_t mesh, std::uint64_t tex) {
        if (mesh == 0) return;
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(tex);
        renderer_->drawMesh(mesh);
        order += 1.0f;
    };
    const BuiltScreen* built = nameEntryBuilt_;
    if (built && built->hasNameField && built->nameFieldFont >= 0) {
        const FontView& view = fontViews_[static_cast<size_t>(built->nameFieldFont)];
        if (view.texture != 0) {
            if (nameBuffer_ != nameTextCached_) {
                nameTextCached_ = nameBuffer_;
                nameTextMesh_ =
                    buildTextMeshAt(view, nameBuffer_, built->nameFieldPos.x, built->nameFieldPos.y,
                                    built->nameFieldScaleX, built->nameFieldScaleY, {1, 1, 1});
            }
            drawWithOrder(nameTextMesh_, view.texture);
            return;
        }
    }
    if (namePanelMesh_ == 0) {
        core::Vec3 panel[4] = {{-280, -80, 0}, {280, -80, 0}, {280, 90, 0}, {-280, 90, 0}};
        core::Vec2 zeroUv[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
        namePanelMesh_ =
            renderer_->uploadMesh(makeQuad(panel, zeroUv, {0.02f, 0.03f, 0.06f}, true));
        namePromptMesh_ = buildTextMesh("ENTER YOUR NAME", 0, -35, 0.9f, {1, 1, 1});
    }
    if (nameBuffer_ != nameTextCached_) {
        nameTextCached_ = nameBuffer_;
        nameTextMesh_ =
            buildTextMesh(nameBuffer_.empty() ? "_" : nameBuffer_ + "_", 0, 25, 0.9f, {1, 1, 1});
    }
    drawWithOrder(namePanelMesh_, 0);
    drawWithOrder(namePromptMesh_, fontTexture_);
    drawWithOrder(nameTextMesh_, fontTexture_);
}

const FrontendRunner::BuiltScreen* FrontendRunner::showNameEntryScreen() {
    auto it = data_->screens.find("MC_Bootup.fng");
    if (it == data_->screens.end()) return showScreen("MC_ProfileManager.fng");
    const auto& objs = it->second.objects;
    std::unordered_map<std::uint32_t, int> byOp;
    for (int i = 0; i < static_cast<int>(objs.size()); ++i) byOp[objs[i].hashOP] = i;
    forceHiddenOps_.clear();
    forceShowOp_ = 0;
    for (const auto& o : objs) {
        if (o.typeOt != 2 || !o.paramPA || !o.text ||
            o.text->find("Enter Name") == std::string::npos)
            continue;
        auto git = byOp.find(*o.paramPA);
        if (git == byOp.end() || !objs[static_cast<size_t>(git->second)].paramPA) break;
        std::uint32_t groupOp = *o.paramPA;
        forceShowOp_ = groupOp;
        std::uint32_t rootOp = *objs[static_cast<size_t>(git->second)].paramPA;
        for (const auto& sibling : objs)
            if (sibling.typeOt == 5 && sibling.paramPA && *sibling.paramPA == rootOp &&
                sibling.hashOP != groupOp)
                forceHiddenOps_.insert(sibling.hashOP);
        break;
    }
    builtByName_.erase("MC_Bootup.fng");
    return showScreen("MC_Bootup.fng");
}

int FrontendRunner::initialFocusIndex(const BuiltScreen& built) {
    for (int i = 0; i < static_cast<int>(built.focusables.size()); ++i)
        if (built.focusables[static_cast<size_t>(i)].optionN == 1) return i;
    return 0;
}

const std::array<std::uint64_t, 4>& FrontendRunner::centreCorners(const BuiltScreen& built) {
    std::string key = built.screen ? built.screen->name : std::string();
    auto it = centreCornerMeshes_.find(key);
    if (it != centreCornerMeshes_.end()) return it->second;
    std::array<std::uint64_t, 4> meshes{};
    float w = built.centreX1 - built.centreX0, h = built.centreY1 - built.centreY0;
    float cx[4] = {built.centreX0 + 6, built.centreX1 - 6, built.centreX1 - 6, built.centreX0 + 6};
    float cy[4] = {built.centreY0 + 6, built.centreY0 + 6, built.centreY1 - 6, built.centreY1 - 6};
    (void)w;
    (void)h;
    for (int c = 0; c < 4; ++c) {
        float cs = std::cos(static_cast<float>(c) * 1.5707963f);
        float sn = std::sin(static_cast<float>(c) * 1.5707963f);
        core::Vec3 corners[4];
        for (int k = 0; k < 4; ++k) {
            float lx = (k == 1 || k == 2) ? 6.0f : -6.0f;
            float ly = (k >= 2) ? 6.0f : -6.0f;
            corners[k] = {cx[c] + lx * cs - ly * sn, cy[c] + lx * sn + ly * cs, 0};
        }
        core::Vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        meshes[static_cast<size_t>(c)] =
            renderer_->uploadMesh(makeQuad(corners, uvs, {1, 1, 1}, true));
    }
    centreCornerMeshes_[key] = meshes;
    return centreCornerMeshes_[key];
}

void FrontendRunner::drawCentreIcon(const BuiltScreen& built, const Focusable* foc,
                                    const core::Mat4& proj, float& order) {
    if (!built.hasCentreIcon || !foc || foc->optionN < 1 || foc->optionN > 5) return;
    static const char* kIconNames[] = {"",
                                       "MAIN_ICON_CAREER",
                                       "MAIN_ICON_QUICK_RACE",
                                       "MAIN_ICON_OPTIONS",
                                       "MAIN_ICON_CUSTOMIZE_CAR",
                                       "MAIN_ICON_BOUNTY"};
    static const char* kTitleKeys[] = {
        "", "MAIN_CAREER", "MAIN_QUICK_RACE", "MAIN_OPTIONS", "MAIN_CUSTOMIZE", "MAIN_RAP_SHEET"};
    int n = foc->optionN;
    std::string screenName = built.screen ? built.screen->name : std::string();
    float cx = (built.centreX0 + built.centreX1) * 0.5f;
    float cy = (built.centreY0 + built.centreY1) * 0.5f;
    float baseSize = built.centreX1 - built.centreX0;
    auto drawWithOrder = [&](std::uint64_t mesh, std::uint64_t tex, float opacity) {
        if (mesh == 0) return;
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(tex);
        // Opacity is baked per-mesh for neighbours; centre uses 1.
        (void)opacity;
        renderer_->drawMesh(mesh);
        order += 1.0f;
    };
    auto iconTexture = [&](int opt) -> std::uint64_t {
        if (opt < 1 || opt > 5) return 0;
        if (auto th = textureByHash_.find(scriptHashFE(kIconNames[opt]));
            th != textureByHash_.end())
            return th->second;
        return 0;
    };
    auto quadMeshAt = [&](float centreX, float size, const core::Vec3& tint,
                          float opacity) -> std::uint64_t {
        core::Vec3 corners[4] = {{centreX - size * 0.5f, cy - size * 0.5f, 0},
                                 {centreX + size * 0.5f, cy - size * 0.5f, 0},
                                 {centreX + size * 0.5f, cy + size * 0.5f, 0},
                                 {centreX - size * 0.5f, cy + size * 0.5f, 0}};
        core::Vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        auto mesh = makeQuad(corners, uvs, tint, true);
        mesh.opacity = opacity;
        return renderer_->uploadMesh(mesh);
    };
    // Carousel neighbours: smaller and more faded with distance from centre.
    for (int k = -3; k <= 3; ++k) {
        if (k == 0) continue;
        int opt = n + k;
        std::uint64_t tex = iconTexture(opt);
        if (tex == 0) continue;
        float scale = std::pow(0.72f, static_cast<float>(std::abs(k)));
        float opacity = k == -1 || k == 1 ? 0.55f : (std::abs(k) == 2 ? 0.35f : 0.2f);
        std::string key = screenName + "#" + std::to_string(opt) + "#" + std::to_string(k);
        std::uint64_t& mesh = carouselMeshes_[key];
        if (mesh == 0) mesh = quadMeshAt(cx + k * 78.0f, baseSize * scale, {1, 1, 1}, opacity);
        drawWithOrder(mesh, tex, opacity);
    }
    // Centre selected icon.
    if (std::uint64_t tex = iconTexture(n); tex != 0) {
        auto key = std::make_pair(screenName, n);
        std::uint64_t& mesh = centreIconMeshes_[key];
        if (mesh == 0) mesh = quadMeshAt(cx, baseSize, {1, 1, 1}, 1.0f);
        drawWithOrder(mesh, tex, 1.0f);
    }
    // Option title in the body font, centred under the icon.
    if (built.hasOptionTitle && bodyFontView_ >= 0) {
        const FontView& view = fontViews_[static_cast<size_t>(bodyFontView_)];
        if (view.texture != 0) {
            if (auto sit = stringsByHash_.find(scriptHashFE(kTitleKeys[n]));
                sit != stringsByHash_.end() && !sit->second.empty()) {
                auto key = std::make_pair(screenName, n);
                std::uint64_t& mesh = optionTitleMeshes_[key];
                if (mesh == 0)
                    mesh = buildTextMeshAt(view, sit->second, built.optionTitlePos.x,
                                           built.optionTitlePos.y, built.optionTitleScale,
                                           built.optionTitleScale, {1, 1, 1}, true);
                drawWithOrder(mesh, view.texture, 1.0f);
            }
        }
    }
    // Side arrows when more mapped options lie beyond the visible neighbours.
    if (bodyFontView_ >= 0) {
        const FontView& view = fontViews_[static_cast<size_t>(bodyFontView_)];
        if (view.texture != 0) {
            struct Arrow {
                const char* glyph;
                float x;
                bool show;
            };
            Arrow arrows[2] = {{"\xBB", cx + 3 * 78.0f + 30.0f, n + 3 < 5},
                               {"\xAB", cx - 3 * 78.0f - 30.0f, n - 3 > 1}};
            for (const Arrow& ar : arrows) {
                if (!ar.show) continue;
                std::string key = screenName + "#arrow" + ar.glyph;
                std::uint64_t& mesh = carouselMeshes_[key];
                if (mesh == 0)
                    mesh = buildTextMeshAt(view, ar.glyph, ar.x, cy, 2.2f, 2.2f,
                                           {1.0f, 0.75f, 0.1f}, true);
                drawWithOrder(mesh, view.texture, 1.0f);
            }
        }
    }
}

// EA TRAX ticker on MainMenu.fng: group OP 0xf994d (only screen carrying it)
// has no static children; the runtime bar is BASEPOLY object [64] just below
// it, 285x26 at (-153,209) with SA alpha 160. Text slots are runtime-filled.
void FrontendRunner::drawTraxBar(const BuiltScreen& built, const core::Mat4& proj, float& order) {
    if (!built.screen || built.screen->name != "MainMenu.fng" || musicTracks_.empty() ||
        bodyFontView_ < 0)
        return;
    const FontView& view = fontViews_[static_cast<size_t>(bodyFontView_)];
    if (view.texture == 0) return;

    constexpr float kBarCx = -153.0f, kBarCy = 209.0f;
    constexpr float kBarW = 285.0f, kBarH = 26.0f;
    constexpr float kTextX = kBarCx - kBarW * 0.5f + 34.0f;  // EA logo circle space at left
    constexpr float kMaxTextW = kBarW - 34.0f - 8.0f;
    constexpr int kFramesPerTrack = 720;  // ~12 s per track at 60 fps

    const int trackIndex =
        static_cast<int>((traxFrame_ / kFramesPerTrack) % static_cast<int>(musicTracks_.size()));
    ++traxFrame_;

    if (traxPanelMesh_ == 0) {
        float x0 = kBarCx - kBarW * 0.5f, x1 = kBarCx + kBarW * 0.5f;
        float y0 = kBarCy - kBarH * 0.5f, y1 = kBarCy + kBarH * 0.5f;
        core::Vec3 panel[4] = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
        core::Vec2 zeroUv[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
        render::MeshData mesh = makeQuad(panel, zeroUv, {0, 0, 0}, true);
        mesh.opacity = 160.0f / 255.0f;  // BASEPOLY SA alpha
        traxPanelMesh_ = renderer_->uploadMesh(mesh);
    }
    if (trackIndex != traxCachedTrack_) {
        traxCachedTrack_ = trackIndex;
        const assets::MusicTrack& track = musicTracks_[static_cast<size_t>(trackIndex)];
        auto findGlyph = [&](unsigned char ch) -> const assets::FrontendGlyph* {
            auto it = view.glyphs.find(ch);
            if (it != view.glyphs.end()) return it->second;
            if (ch >= 'a' && ch <= 'z') {
                auto up = view.glyphs.find(static_cast<unsigned char>(ch - 'a' + 'A'));
                if (up != view.glyphs.end()) return up->second;
            }
            return nullptr;
        };
        auto fit = [&](std::string text, float scale) {
            auto measure = [&](const std::string& s) {
                float total = 0.0f;
                for (unsigned char ch : s)
                    if (const auto* g = findGlyph(ch)) total += g->advance * scale;
                return total;
            };
            if (measure(text) <= kMaxTextW) return text;
            while (text.size() > 3 && measure(text + "...") > kMaxTextW) text.pop_back();
            return text + "...";
        };
        traxTextMeshes_[0] = buildTextMeshAt(view, fit(track.title, 0.55f), kTextX, kBarCy - 8.0f,
                                             0.55f, 0.55f, {1, 1, 1});
        traxTextMeshes_[1] =
            buildTextMeshAt(view, fit(track.artist, 0.5f), kTextX, kBarCy, 0.5f, 0.5f, {1, 1, 1});
        traxTextMeshes_[2] = buildTextMeshAt(view, fit(track.album, 0.5f), kTextX, kBarCy + 7.5f,
                                             0.5f, 0.5f, {1, 1, 1});
    }
    auto drawWithOrder = [&](std::uint64_t mesh, std::uint64_t tex) {
        if (mesh == 0) return;
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(tex);
        renderer_->drawMesh(mesh);
        order += 1.0f;
    };
    drawWithOrder(traxPanelMesh_, 0);
    for (std::uint64_t mesh : traxTextMeshes_) drawWithOrder(mesh, view.texture);
}

void FrontendRunner::mergeGlobalTextureBundles(fs::IFileSystem& fs) {
    // Frontend backdrop/dynamic textures (CAREER_XNEG etc.) live in DYNTEX.BIN.
    if (auto dt = fs::openArchive(fs, "GLOBAL/DYNTEX.BIN")) {
        auto extra = assets::parseTextures(*dt);
        core::logInfo(std::format("frontend: DYNTEX merged {} textures", extra.size()));
        for (auto& t : extra) data_->textures.push_back(std::move(t));
    }
    // Body font + atlas live in GLOBALA.BUN (title font is in FrontB).
    if (auto ga = fs::openArchive(fs, "GLOBAL/GLOBALA.BUN")) {
        auto extra = assets::parseTextures(*ga);
        for (auto& t : extra) data_->textures.push_back(std::move(t));
        int fontsAdded = 0;
        for (size_t i = 0; i < ga->entries().size(); ++i) {
            if ((ga->entries()[i].typeId & 0x7FFFFFFFu) != 0x30201) continue;
            auto payload = ga->read(i);
            if (!payload) continue;
            auto font = assets::parseFont(*payload);
            if (!font) continue;
            bool dup = false;
            for (const auto& f : data_->fonts) dup = dup || f.name == font->name;
            if (!dup) {
                data_->fonts.push_back(std::move(*font));
                ++fontsAdded;
            }
        }
        core::logInfo(std::format("frontend: GLOBALA merged {} textures, {} fonts", extra.size(),
                                  fontsAdded));
    }
}

}  // namespace nfsmw::app
