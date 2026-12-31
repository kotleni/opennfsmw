// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend.hpp>
#include <cctype>
#include <cmath>

namespace nfsmw::app {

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
                                              const core::Vec3& color) {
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

}  // namespace nfsmw::app
