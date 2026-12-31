// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <assets/frontend.hpp>
#include <cstdint>
#include <fs/file_system.hpp>
#include <map>
#include <optional>
#include <platform/window.hpp>
#include <render/renderer.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfsmw::app {

// Data-driven frontend (menus) runner: renders parsed screens as
// textured quads/text in design space, with keyboard focus navigation.
// Screen flow actions return to the caller (drive launch or exit).
class FrontendRunner {
   public:
    enum class Result { Exit, LaunchDrive };

    bool init(fs::IFileSystem& fs, render::IRenderer& renderer);
    Result run(platform::IWindow& window, int maxFrames, const std::string& screenshotPath);

   private:
    struct DrawItem {
        std::uint64_t mesh = 0;
        std::uint64_t texture = 0;
        float z = 0;
        int typeOt = 0;
        int order = 0;
    };
    struct Focusable {
        int objectIndex = -1;
        float x = 0, y = 0, w = 0, h = 0;  // absolute rect in design units
        int action = 0;                    // 0 none, 1 exit, 2 drive, 3 show screen
        std::string screen;                // target screen for action 3
        std::uint64_t corners[4] = {0, 0, 0, 0};
    };
    struct BuiltScreen {
        const assets::FrontendScreen* screen = nullptr;
        std::vector<DrawItem> items;  // painter order
        std::vector<Focusable> focusables;
    };

    const BuiltScreen* showScreen(const std::string& name);
    void drawScreen(const BuiltScreen& built, int focusIndex, int windowW, int windowH);
    std::uint64_t textureForResource(const assets::FrontendScreen& screen,
                                     std::uint32_t hashOh) const;
    std::string textForObject(const assets::FrontendObject& obj) const;

    render::IRenderer* renderer_ = nullptr;
    std::optional<assets::FrontendData> data_;
    std::unordered_map<std::string, std::uint64_t> textureByNormalizedName_;
    std::unordered_map<std::uint32_t, std::string> stringsByHash_;
    std::map<std::string, BuiltScreen> builtByName_;
    std::uint64_t cornerTexture_ = 0;
    const assets::FrontendFont* titleFont_ = nullptr;
};

}  // namespace nfsmw::app
