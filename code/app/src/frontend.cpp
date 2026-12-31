// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend.hpp>
#include <app/screenshot.hpp>
#include <cctype>
#include <cmath>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/archive.hpp>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace nfsmw::app {
namespace {

std::uint32_t scriptHash(const std::string& text) {
    std::uint32_t h = 0xFFFFFFFFu;
    for (char ch : text) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        h = h * 33u + c;
    }
    return h;
}

std::string normalizeName(const std::string& name) {
    std::string out;
    for (char ch : name) {
        unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            out += static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    return out;
}

std::string stemOf(const std::string& resource) {
    size_t slash = resource.find_last_of("\\/");
    std::string base = slash == std::string::npos ? resource : resource.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return normalizeName(base);
}

std::vector<std::string> splitTokens(const std::vector<std::byte>& data, size_t offset) {
    std::vector<std::string> out;
    if (offset >= data.size()) return out;
    const char* base = reinterpret_cast<const char*>(data.data());
    size_t start = offset;
    for (size_t i = offset; i < data.size(); ++i) {
        if (data[i] == std::byte{0}) {
            out.emplace_back(base + start, base + i);
            start = i + 1;
        }
    }
    if (start < data.size()) out.emplace_back(base + start, base + data.size());
    return out;
}

}  // namespace

bool FrontendRunner::init(fs::IFileSystem& fs, render::IRenderer& renderer) {
    renderer_ = &renderer;
    data_ = assets::loadFrontend(fs);
    if (!data_) {
        core::logError("frontend: failed to load frontend data");
        return false;
    }
    // Shared frontend textures (logos, bars) also live in the global bundle.
    if (auto gbBytes = fs.read("GLOBAL/GlobalB.lzc")) {
        if (auto gbArchive = fs::openArchiveFromMemory(*gbBytes, "GlobalB.lzc")) {
            auto extra = assets::parseTextures(*gbArchive);
            core::logInfo(std::format("frontend: {} global textures merged", extra.size()));
            for (auto& t : extra) data_->textures.push_back(std::move(t));
        }
    }
    for (auto& tex : data_->textures) {
        render::TextureData td;
        td.width = tex.width;
        td.height = tex.height;
        td.format = tex.format == assets::TextureFormat::Dxt1   ? render::TextureFormat::Dxt1
                    : tex.format == assets::TextureFormat::Dxt3 ? render::TextureFormat::Dxt3
                                                                : render::TextureFormat::Dxt5;
        td.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        td.pixels = tex.pixels;
        std::string key = normalizeName(tex.name);
        std::uint64_t id = renderer.uploadTexture(td);
        if (!textureByNormalizedName_.count(key)) textureByNormalizedName_[key] = id;
    }
    for (auto& font : data_->fonts) {
        if (normalizeName(font.name).find("TITLE") != std::string::npos) titleFont_ = &font;
        std::string atlasKey = normalizeName(font.bitmapName);
        (void)atlasKey;
    }
    if (auto corner = textureByNormalizedName_.find("CORNERCROSSHAIR");
        corner != textureByNormalizedName_.end())
        cornerTexture_ = corner->second;
    // Garage inventory data and font glyph map for list text.
    vehicles_ = assets::loadFrontendVehicles(fs);
    vehicleDirs_.assign(vehicles_.size(), {});
    {
        std::vector<std::string> dirs;
        for (const std::string& entry : fs.list("CARS")) {
            if (fs.exists("CARS/" + entry + "/GEOMETRY.BIN")) dirs.push_back(entry);
        }
        for (size_t i = 0; i < vehicles_.size(); ++i) {
            std::string want = normalizeName(vehicles_[i].name);
            for (const std::string& dir : dirs) {
                std::string dn = normalizeName(dir);
                if (dn == want || dn.rfind(want, 0) == 0 || want.rfind(dn, 0) == 0 ||
                    dn.find(want) != std::string::npos || want.find(dn) != std::string::npos) {
                    vehicleDirs_[i] = dir;
                    break;
                }
            }
            if (vehicleDirs_[i].empty()) vehicleDirs_[i] = want;
        }
        core::logInfo(std::format("frontend: {} garage vehicles", vehicles_.size()));
    }
    if (titleFont_) {
        for (const auto& g : titleFont_->glyphs) glyphByCode_[g.code] = &g;
        std::string stem = normalizeName(
            titleFont_->bitmapName.substr(0, titleFont_->bitmapName.find_last_of('.')));
        for (const auto& [name, id] : textureByNormalizedName_) {
            if (name == stem || name.find(stem) != std::string::npos) {
                fontTexture_ = id;
                break;
            }
        }
        for (const auto& t : data_->textures) {
            if (normalizeName(t.name) == stem ||
                normalizeName(t.name).find(stem) != std::string::npos) {
                atlasW_ = static_cast<float>(std::max(t.width, 1));
                atlasH_ = static_cast<float>(std::max(t.height, 1));
                break;
            }
        }
    }
    // String tables: token-index aligned keys/values after a binary index.
    if (auto labels = fs.read("LANGUAGES/Labels.bin"); labels) {
        if (auto english = fs.read("LANGUAGES/English.bin"); english) {
            constexpr size_t kBlobOffset = 42331;
            auto keys = splitTokens(*labels, kBlobOffset);
            auto values = splitTokens(*english, kBlobOffset);
            size_t n = std::min(keys.size(), values.size());
            for (size_t i = 0; i < n; ++i) {
                std::string value = values[i];
                std::replace(value.begin(), value.end(), '^', '\n');
                stringsByHash_[scriptHash(keys[i])] = value;
            }
            core::logInfo(std::format("frontend: {} strings loaded", stringsByHash_.size()));
        }
    }
    core::logInfo(std::format("frontend: {} screens, {} textures, {} fonts", data_->screens.size(),
                              data_->textures.size(), data_->fonts.size()));
    return true;
}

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
    for (size_t vi = 0; vi < vehicles_.size(); ++vi) {
        const auto& v = vehicles_[vi];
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
    int n = static_cast<int>(vehicles_.size());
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

std::string FrontendRunner::textForObject(const assets::FrontendObject& obj) const {
    if (obj.hashSH) {
        if (auto it = stringsByHash_.find(*obj.hashSH); it != stringsByHash_.end())
            return it->second;
    }
    if (obj.text) return *obj.text;
    return {};
}

std::uint64_t FrontendRunner::textureForResource(const assets::FrontendScreen& screen,
                                                 std::uint32_t hashOh) const {
    auto upperCopy = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return s;
    };
    auto lookupByStem = [&](const std::string& want) -> std::uint64_t {
        if (auto it = textureByNormalizedName_.find(want); it != textureByNormalizedName_.end())
            return it->second;
        for (const auto& [name, id] : textureByNormalizedName_) {
            if (name.rfind(want, 0) == 0 || name.find(want) != std::string::npos) return id;
        }
        return 0;
    };
    for (const std::string& resource : screen.resources) {
        size_t slash = resource.find_last_of("\\/");
        std::string base = slash == std::string::npos ? resource : resource.substr(slash + 1);
        size_t dot = base.find_last_of('.');
        std::string stemOrig = dot == std::string::npos ? base : base.substr(0, dot);
        std::string want = stemOf(resource);
        if (scriptHash(upperCopy(stemOrig)) == hashOh || scriptHash(want) == hashOh ||
            scriptHash(upperCopy(base)) == hashOh)
            return lookupByStem(want);
    }
    for (const auto& tex : data_->textures) {
        if (tex.hash == hashOh || scriptHash(normalizeName(tex.name)) == hashOh)
            return lookupByStem(normalizeName(tex.name));
    }
    // RsRq requests carry the texture record hash for their resource.
    {
        size_t offset = 0;
        for (size_t i = 0; i < screen.resources.size(); ++i) {
            const std::string& resource = screen.resources[i];
            size_t slash = resource.find_last_of("\\/");
            std::string base = slash == std::string::npos ? resource : resource.substr(slash + 1);
            size_t dot = base.find_last_of('.');
            std::string stemOrig = dot == std::string::npos ? base : base.substr(0, dot);
            if (i < screen.resourceRequests.size() &&
                screen.resourceRequests[i].nameOffset == offset &&
                scriptHash(upperCopy(stemOrig)) == hashOh) {
                std::uint32_t reqHash = screen.resourceRequests[i].hash;
                for (const auto& tex : data_->textures)
                    if (tex.hash == reqHash) return lookupByStem(normalizeName(tex.name));
                return lookupByStem(stemOf(resource));
            }
            offset += resource.size() + 1;
        }
    }
    return 0;
}

void FrontendRunner::drawScreen(const BuiltScreen& built, int focusIndex, int windowW,
                                int windowH) {
    float aspect =
        windowH > 0 ? static_cast<float>(windowW) / static_cast<float>(windowH) : 16.0f / 9.0f;
    float scale =
        std::min(static_cast<float>(windowW) / 854.0f, static_cast<float>(windowH) / 480.0f);
    if (scale <= 0.0f) scale = 1.0f;
    float halfW = static_cast<float>(windowW) / (2.0f * scale);
    float halfH = static_cast<float>(windowH) / (2.0f * scale);
    (void)aspect;
    core::Mat4 proj = core::Mat4::orthographic(-halfW, halfW, halfH, -halfH, -1000.0f, 1000.0f);
    renderer_->setTint({1, 1, 1});
    renderer_->setWireframe(false);
    float order = 0.0f;
    for (const DrawItem& item : built.items) {
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(item.texture);
        renderer_->drawMesh(item.mesh);
        order += 1.0f;
    }
    if (focusIndex >= 0 && focusIndex < static_cast<int>(built.focusables.size()) &&
        cornerTexture_ != 0) {
        const Focusable& f = built.focusables[static_cast<size_t>(focusIndex)];
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(cornerTexture_);
        for (int c = 0; c < 4; ++c) renderer_->drawMesh(f.corners[c]);
    }
    if (inventoryOpen_) drawInventory(proj, order);
    renderer_->bindTexture(0);
}

FrontendRunner::Result FrontendRunner::run(platform::IWindow& window, int maxFrames,
                                           const std::string& screenshotPath) {
    std::string startScreen =
        data_->screens.count("PressStart.fng") ? "PressStart.fng" : "MainMenu.fng";
    std::vector<std::string> stack{startScreen};
    const BuiltScreen* current = showScreen(startScreen);
    if (!current) return Result::Exit;
    int focusIndex = 0;
    std::string prevKeys;
    int frame = 0;
    while (!window.shouldClose()) {
        window.pollEvents();
        auto pressed = [&](platform::Key k) {
            bool now = window.isKeyDown(k);
            bool was = prevKeys.find(static_cast<char>(k)) != std::string::npos;
            return now && !was;
        };
        bool navPrev = pressed(platform::Key::Left) || pressed(platform::Key::A) ||
                       pressed(platform::Key::Up) || pressed(platform::Key::W);
        bool navNext = pressed(platform::Key::Right) || pressed(platform::Key::D) ||
                       pressed(platform::Key::Down) || pressed(platform::Key::S);
        bool confirm = pressed(platform::Key::Enter) || pressed(platform::Key::Space);
        bool back = pressed(platform::Key::Escape);
        prevKeys.clear();
        for (auto k :
             {platform::Key::Left, platform::Key::Right, platform::Key::Up, platform::Key::Down,
              platform::Key::A, platform::Key::D, platform::Key::W, platform::Key::S,
              platform::Key::Enter, platform::Key::Space, platform::Key::Escape})
            if (window.isKeyDown(k)) prevKeys += static_cast<char>(k);

        bool advancedFromTitle = false;
        if (stack.size() == 1 && stack.back() == "PressStart.fng" &&
            (confirm || navNext || navPrev)) {
            stack.push_back("MainMenu.fng");
            current = showScreen("MainMenu.fng");
            focusIndex = 0;
            advancedFromTitle = true;
        }
        bool wantInventory = current->screen && (current->screen->name == "GarageMain.fng" ||
                                                 current->screen->name == "Car_Select.fng" ||
                                                 current->screen->name == "MyCarsManager.fng");
        if (wantInventory && !inventoryOpen_ && !vehicles_.empty()) openInventory();
        if (!wantInventory) inventoryOpen_ = false;
        int nFocus = static_cast<int>(current->focusables.size());
        if (inventoryOpen_) {
            int n = static_cast<int>(vehicles_.size());
            if (navNext) inventoryIndex_ = (inventoryIndex_ + 1) % n;
            if (navPrev) inventoryIndex_ = (inventoryIndex_ - 1 + n) % n;
            if (confirm) {
                selectedCar_ = vehicleDirs_[static_cast<size_t>(inventoryIndex_)];
                return Result::LaunchDrive;
            }
        } else if (!advancedFromTitle && nFocus > 0) {
            if (navNext) focusIndex = (focusIndex + 1) % nFocus;
            if (navPrev) focusIndex = (focusIndex - 1 + nFocus) % nFocus;
        }
        if (!inventoryOpen_ && !advancedFromTitle && confirm && focusIndex >= 0 &&
            focusIndex < nFocus) {
            const Focusable& f = current->focusables[static_cast<size_t>(focusIndex)];
            if (f.action == 1) return Result::Exit;
            if (f.action == 2) return Result::LaunchDrive;
            if (f.action == 3 && !f.screen.empty()) {
                if (const BuiltScreen* next = showScreen(f.screen)) {
                    stack.push_back(f.screen);
                    current = next;
                    focusIndex = 0;
                }
            }
        }
        if (back && inventoryOpen_) {
            inventoryOpen_ = false;
        } else if (back) {
            if (stack.size() > 1) {
                stack.pop_back();
                current = showScreen(stack.back());
                focusIndex = 0;
            } else {
                return Result::Exit;
            }
        }
        if (window.width() != 0 && window.height() != 0) {
            static int lastW = 0, lastH = 0;
            if (window.width() != lastW || window.height() != lastH) {
                lastW = window.width();
                lastH = window.height();
                renderer_->resize(lastW, lastH);
            }
        }
        renderer_->beginFrame();
        renderer_->clear({0.04f, 0.05f, 0.09f, 1.0f});
        drawScreen(*current, focusIndex, window.width(), window.height());
        renderer_->endFrame();
        if (maxFrames >= 0 && frame >= maxFrames) {
            if (!screenshotPath.empty()) {
                if (auto capture = renderer_->captureFrame())
                    writePngFile(screenshotPath, *capture);
            }
            return Result::Exit;
        }
        window.swapBuffers();
        ++frame;
    }
    return Result::Exit;
}

}  // namespace nfsmw::app
