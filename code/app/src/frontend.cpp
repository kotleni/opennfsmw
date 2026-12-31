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
        int nFocus = static_cast<int>(current->focusables.size());
        if (!advancedFromTitle && nFocus > 0) {
            if (navNext) focusIndex = (focusIndex + 1) % nFocus;
            if (navPrev) focusIndex = (focusIndex - 1 + nFocus) % nFocus;
        }
        if (!advancedFromTitle && confirm && focusIndex >= 0 && focusIndex < nFocus) {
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
        if (back) {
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
