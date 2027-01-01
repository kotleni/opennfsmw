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
    backdrop_.attach(fs, renderer);
    data_ = assets::loadFrontend(fs);
    if (!data_) {
        core::logError("frontend: failed to load frontend data");
        return false;
    }
    profilePath_ = defaultProfilePath();
    profile_ = loadProfile(profilePath_);
    if (profile_) {
        core::logInfo(std::format("frontend: profile {} loaded (owned={})", profile_->name,
                                  profile_->ownedCars.size()));
        if (!profile_->selectedCar.empty()) selectedCar_ = profile_->selectedCar;
    }
    // Shared frontend textures (logos, bars) also live in the global bundle.
    if (auto gbBytes = fs.read("GLOBAL/GlobalB.lzc")) {
        if (auto gbArchive = fs::openArchiveFromMemory(*gbBytes, "GlobalB.lzc")) {
            auto extra = assets::parseTextures(*gbArchive);
            core::logInfo(std::format("frontend: {} global textures merged", extra.size()));
            for (auto& t : extra) data_->textures.push_back(std::move(t));
        }
    }
    mergeGlobalTextureBundles(fs);
    for (auto& tex : data_->textures) {
        render::TextureData td;
        td.width = tex.width;
        td.height = tex.height;
        td.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                    : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                    : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                 : render::TextureFormat::Dxt5;
        td.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        td.pixels = tex.pixels;
        std::string key = normalizeName(tex.name);
        std::uint64_t id = renderer.uploadTexture(td);
        if (!textureByNormalizedName_.count(key)) {
            textureByNormalizedName_[key] = id;
            // Ot1 Oh == scriptHash(texture name) == bundle record hash.
            textureByHash_[tex.hash] = id;
            textureByHash_[scriptHash(normalizeName(stemOf(tex.name)))] = id;
        }
    }
    if (auto corner = textureByNormalizedName_.find("CORNERCROSSHAIR");
        corner != textureByNormalizedName_.end())
        cornerTexture_ = corner->second;
    // Garage inventory data and font glyph map for list text.
    vehicles_ = assets::loadFrontendVehicles(fs);
    if (auto attr = fs.read("GLOBAL/attributes.bin"); attr) {
        musicTracks_ = assets::loadMusicTracks(*attr);
        core::logInfo(std::format("frontend: {} music tracks", musicTracks_.size()));
    }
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
    for (auto& font : data_->fonts) {
        FontView view;
        view.font = &font;
        std::string fname = normalizeName(font.name);
        view.isTitle = fname.find("TITLE") != std::string::npos;
        view.cellH = 1.0f;
        for (const auto& g : font.glyphs) {
            view.glyphs[g.code] = &g;
            view.cellH = std::max(view.cellH, static_cast<float>(g.topOffset + g.height));
        }
        std::string stem = normalizeName(stemOf(font.bitmapName));
        if (auto it = textureByNormalizedName_.find(stem); it != textureByNormalizedName_.end())
            view.texture = it->second;
        else
            for (const auto& [name, id] : textureByNormalizedName_)
                if (name.find(stem) != std::string::npos) {
                    view.texture = id;
                    break;
                }
        for (const auto& t : data_->textures) {
            std::string tn = normalizeName(t.name);
            if (tn == stem || tn.find(stem) != std::string::npos) {
                view.atlasW = static_cast<float>(std::max(t.width, 1));
                view.atlasH = static_cast<float>(std::max(t.height, 1));
                break;
            }
        }
        int idx = static_cast<int>(fontViews_.size());
        fontViews_.push_back(std::move(view));
        if (fontViews_.back().isTitle) {
            if (titleFontView_ < 0) titleFontView_ = idx;
        } else if (fname.find("BODY") != std::string::npos) {
            bodyFontView_ = idx;
        } else if (bodyFontView_ < 0 && fname.find("NUMBER") == std::string::npos) {
            bodyFontView_ = idx;
        }
    }
    if (titleFontView_ >= 0) {
        const FontView& tv = fontViews_[static_cast<size_t>(titleFontView_)];
        titleFont_ = tv.font;
        glyphByCode_ = tv.glyphs;
        fontTexture_ = tv.texture;
        atlasW_ = tv.atlasW;
        atlasH_ = tv.atlasH;
    }
    core::logInfo(std::format("frontend: fonts={} bodyView={} titleView={}", fontViews_.size(),
                              bodyFontView_, titleFontView_));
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
std::string FrontendRunner::textForObject(const assets::FrontendObject& obj) const {
    // Profile-name slot (SH 13fdfa): only where the editor placeholder is a
    // name (empty or 'little timmy'), not prompt texts reusing the slot.
    if (profile_ && obj.hashSH && *obj.hashSH == 0x0013fdfau &&
        (!obj.text || obj.text->empty() || *obj.text == "little timmy"))
        return profile_->name;
    if (obj.hashSH) {
        if (auto it = stringsByHash_.find(*obj.hashSH); it != stringsByHash_.end())
            return it->second;
    }
    if (obj.text) return *obj.text;
    return {};
}
std::uint64_t FrontendRunner::textureForResource(const assets::FrontendScreen& screen,
                                                 std::uint32_t hashOh) const {
    // Ot1 Oh is the script hash of the texture record name (== record hash).
    if (auto it = textureByHash_.find(hashOh); it != textureByHash_.end()) return it->second;
    // Else Oh hashes a screen resource stem; RsRq carries its record hash
    // (record names may differ from resource names, e.g. Circle -> GREYCIRCLE).
    for (size_t i = 0; i < screen.resources.size(); ++i) {
        if (scriptHash(normalizeName(stemOf(screen.resources[i]))) != hashOh) continue;
        if (i < screen.resourceRequests.size()) {
            if (auto it = textureByHash_.find(screen.resourceRequests[i].hash);
                it != textureByHash_.end())
                return it->second;
        }
        if (auto it = textureByNormalizedName_.find(normalizeName(stemOf(screen.resources[i])));
            it != textureByNormalizedName_.end())
            return it->second;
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
    bool backdropDrawn = false;
    auto drawBackdrop = [&]() {
        if (!backdropDrawn && built.hasBackdrop) {
            std::string carName = selectedCar_.empty() ? "BMWM3GTR" : selectedCar_;
            std::string screenName = built.screen ? built.screen->name : std::string{};
            backdrop_.renderForScreen(*renderer_, screenName, carName, windowW, windowH);
        }
        backdropDrawn = true;
    };
    for (const DrawItem& item : built.items) {
        if (item.z <= built.backdropZ) drawBackdrop();
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(item.texture);
        renderer_->drawMesh(item.mesh);
        order += 1.0f;
    }
    drawBackdrop();
    drawTraxBar(built, proj, order);
    if (focusIndex >= 0 && focusIndex < static_cast<int>(built.focusables.size()) &&
        cornerTexture_ != 0) {
        const Focusable& f = built.focusables[static_cast<size_t>(focusIndex)];
        drawCentreIcon(built, &f, proj, order);
        renderer_->setMatrices(core::Mat4::identity(), proj,
                               core::Mat4::translation({0, 0, order * 0.05f}));
        renderer_->bindTexture(cornerTexture_);
        if (f.optionN > 0 && built.hasCentreIcon) {
            const auto& cc = centreCorners(built);
            for (int c = 0; c < 4; ++c) renderer_->drawMesh(cc[static_cast<size_t>(c)]);
        } else {
            for (int c = 0; c < 4; ++c) renderer_->drawMesh(f.corners[c]);
        }
    }
    if (inventoryOpen_) drawInventory(proj, order);
    if (nameEntryOpen_) drawNameEntry(proj, order);
    renderer_->bindTexture(0);
}
FrontendRunner::Result FrontendRunner::run(platform::IWindow& window, int maxFrames,
                                           const std::string& screenshotPath) {
    bool wideAspect = window.width() * 4 >= window.height() * 7;
    std::string startScreen = wideAspect && data_->screens.count("WS_Loading.fng")
                                  ? "WS_Loading.fng"
                              : data_->screens.count("Loading.fng")    ? "Loading.fng"
                              : data_->screens.count("PressStart.fng") ? "PressStart.fng"
                                                                       : "MainMenu.fng";
    if (!startScreen_.empty() && data_->screens.count(startScreen_)) startScreen = startScreen_;
    std::vector<std::string> stack{startScreen};
    const BuiltScreen* current = showScreen(startScreen);
    if (!current) return Result::Exit;
    if (forceNameEntry_ && !profile_) {
        if (const BuiltScreen* ne = showNameEntryScreen()) {
            stack.back() = ne->screen->name;
            current = ne;
            nameEntryBuilt_ = ne;
            nameEntryOpen_ = true;
        }
    }
    int focusIndex = initialFocusIndex(*current);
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
        bool enterPressed = pressed(platform::Key::Enter);
        const std::string keysBeforeUpdate = prevKeys;
        auto typed = [&](platform::Key k) {
            return window.isKeyDown(k) &&
                   keysBeforeUpdate.find(static_cast<char>(k)) == std::string::npos;
        };
        prevKeys.clear();
        for (auto k : {platform::Key::Left,   platform::Key::Right,  platform::Key::Up,
                       platform::Key::Down,   platform::Key::A,      platform::Key::D,
                       platform::Key::W,      platform::Key::S,      platform::Key::Enter,
                       platform::Key::Space,  platform::Key::Escape, platform::Key::Backspace,
                       platform::Key::Minus,  platform::Key::Digit0, platform::Key::Digit1,
                       platform::Key::Digit2, platform::Key::Digit3, platform::Key::Digit4,
                       platform::Key::Digit5, platform::Key::Digit6, platform::Key::Digit7,
                       platform::Key::Digit8, platform::Key::Digit9, platform::Key::KeyB,
                       platform::Key::KeyC,   platform::Key::KeyE,   platform::Key::KeyF,
                       platform::Key::KeyG,   platform::Key::KeyH,   platform::Key::KeyI,
                       platform::Key::KeyJ,   platform::Key::KeyK,   platform::Key::KeyL,
                       platform::Key::KeyM,   platform::Key::KeyN,   platform::Key::KeyO,
                       platform::Key::KeyP,   platform::Key::KeyQ,   platform::Key::KeyT,
                       platform::Key::KeyU,   platform::Key::KeyV,   platform::Key::KeyX,
                       platform::Key::KeyY,   platform::Key::KeyZ,   platform::Key::R})
            if (window.isKeyDown(k)) prevKeys += static_cast<char>(k);
        bool advancedFromTitle = false;
        bool nameEntryJustOpened = false;
        const std::string topName = stack.back();
        bool onLoading = topName == "Loading.fng" || topName == "WS_Loading.fng";
        if (onLoading && (confirm || navNext || navPrev || frame > 90)) {
            stack.push_back("PressStart.fng");
            current = showScreen("PressStart.fng");
            focusIndex = 0;
            advancedFromTitle = true;
        } else if (topName == "PressStart.fng" && (confirm || navNext || navPrev)) {
            if (!profile_) {
                if (const BuiltScreen* ne = showNameEntryScreen()) {
                    stack.push_back(ne->screen->name);
                    current = ne;
                    nameEntryBuilt_ = ne;
                }
                nameEntryOpen_ = true;
                nameEntryJustOpened = true;
                nameBuffer_.clear();
            } else {
                stack.push_back("MainMenu.fng");
                current = showScreen("MainMenu.fng");
            }
            focusIndex = initialFocusIndex(*current);
            advancedFromTitle = true;
        }
        bool nameEntryHandled = false;
        if (nameEntryOpen_) {
            nameEntryHandled = true;
            advancedFromTitle = true;
            auto appendKey = [&](platform::Key k, char c) {
                if (!nameEntryJustOpened && typed(k)) nameBuffer_ += c;
            };
            appendKey(platform::Key::A, 'a');
            appendKey(platform::Key::KeyB, 'b');
            appendKey(platform::Key::KeyC, 'c');
            appendKey(platform::Key::D, 'd');
            appendKey(platform::Key::KeyE, 'e');
            appendKey(platform::Key::KeyF, 'f');
            appendKey(platform::Key::KeyG, 'g');
            appendKey(platform::Key::KeyH, 'h');
            appendKey(platform::Key::KeyI, 'i');
            appendKey(platform::Key::KeyJ, 'j');
            appendKey(platform::Key::KeyK, 'k');
            appendKey(platform::Key::KeyL, 'l');
            appendKey(platform::Key::KeyM, 'm');
            appendKey(platform::Key::KeyN, 'n');
            appendKey(platform::Key::KeyO, 'o');
            appendKey(platform::Key::KeyP, 'p');
            appendKey(platform::Key::KeyQ, 'q');
            appendKey(platform::Key::R, 'r');
            appendKey(platform::Key::S, 's');
            appendKey(platform::Key::KeyT, 't');
            appendKey(platform::Key::KeyU, 'u');
            appendKey(platform::Key::KeyV, 'v');
            appendKey(platform::Key::W, 'w');
            appendKey(platform::Key::KeyX, 'x');
            appendKey(platform::Key::KeyY, 'y');
            appendKey(platform::Key::KeyZ, 'z');
            appendKey(platform::Key::Digit0, '0');
            appendKey(platform::Key::Digit1, '1');
            appendKey(platform::Key::Digit2, '2');
            appendKey(platform::Key::Digit3, '3');
            appendKey(platform::Key::Digit4, '4');
            appendKey(platform::Key::Digit5, '5');
            appendKey(platform::Key::Digit6, '6');
            appendKey(platform::Key::Digit7, '7');
            appendKey(platform::Key::Digit8, '8');
            appendKey(platform::Key::Digit9, '9');
            appendKey(platform::Key::Space, ' ');
            appendKey(platform::Key::Minus, '-');
            if (!nameEntryJustOpened && typed(platform::Key::Backspace) && !nameBuffer_.empty())
                nameBuffer_.pop_back();
            if (!nameEntryJustOpened && enterPressed) {
                std::string clean = sanitizeProfileName(nameBuffer_);
                while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
                while (!clean.empty() && clean.back() == ' ') clean.pop_back();
                if (!clean.empty()) {
                    Profile created;
                    created.name = clean;
                    created.ownedCars = {"PUNTO"};
                    created.selectedCar = "PUNTO";
                    profile_ = created;
                    saveProfile(profilePath_, created);
                    nameEntryOpen_ = false;
                    nameEntryBuilt_ = nullptr;
                    forceHiddenOps_.clear();
                    forceShowOp_ = 0;
                    stack.push_back("MainMenu.fng");
                    current = showScreen("MainMenu.fng");
                    focusIndex = initialFocusIndex(*current);
                }
            } else if (!nameEntryJustOpened && back) {
                nameEntryOpen_ = false;
                nameEntryBuilt_ = nullptr;
                forceHiddenOps_.clear();
                forceShowOp_ = 0;
                if (stack.size() > 1) {
                    stack.pop_back();
                    current = showScreen(stack.back());
                    focusIndex = 0;
                }
            }
        }
        bool wantInventory = current->screen && (current->screen->name == "GarageMain.fng" ||
                                                 current->screen->name == "Car_Select.fng" ||
                                                 current->screen->name == "MyCarsManager.fng");
        if (wantInventory && !inventoryOpen_ && !vehicles_.empty()) openInventory();
        if (!wantInventory) inventoryOpen_ = false;
        int nFocus = static_cast<int>(current->focusables.size());
        if (inventoryOpen_) {
            int n = static_cast<int>(inventoryVisible_.size());
            if (n > 0 && navNext) inventoryIndex_ = (inventoryIndex_ + 1) % n;
            if (n > 0 && navPrev) inventoryIndex_ = (inventoryIndex_ - 1 + n) % n;
            if (confirm && n > 0) {
                selectedCar_ = vehicleDirs_[static_cast<size_t>(
                    inventoryVisible_[static_cast<size_t>(inventoryIndex_)])];
                if (profile_) {
                    profile_->selectedCar = selectedCar_;
                    saveProfile(profilePath_, *profile_);
                }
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
                    focusIndex = initialFocusIndex(*next);
                }
            }
        }
        if (!nameEntryHandled && back && inventoryOpen_) {
            inventoryOpen_ = false;
        } else if (!nameEntryHandled && back) {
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
