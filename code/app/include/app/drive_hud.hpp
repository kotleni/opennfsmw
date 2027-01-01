// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <assets/frontend.hpp>
#include <cstdint>
#include <fs/file_system.hpp>
#include <render/renderer.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfsmw::app {

struct DriveHudState {
    float speedKmh = 0.0f;
    float rpmNorm = 0.0f;  // 0 idle .. 1 redline
    int gear = -1;         // -2 reverse, -1 neutral, >=1 forward gear number
};

// In-race gauge cluster drawn from the game's HUD textures
// (GLOBAL/HUDTEXRACE.BIN dial faces, GLOBAL/HUDS_Custom_00.bin
// needle/tick lines, GLOBAL/InGameA.bun shift icon) with the GLOBALA
// font for digital speed/gear readouts. Layout follows the
// HUD_SingleRace screen: 854x480 design space, centred coordinates,
// +y down; right dial = tachometer, left dial = speedometer.
class DriveHud {
   public:
    bool init(fs::IFileSystem& fs, render::IRenderer& renderer, float redlineRpm);
    void draw(render::IRenderer& renderer, float aspect, const DriveHudState& state);

    bool ready() const { return fontReady_ || gaugeReady_; }

   private:
    std::uint64_t loadTexture(fs::IFileSystem& fs, render::IRenderer& renderer, const char* bundle,
                              const std::string& nameUpper, bool prefixMatch);
    bool initFont(fs::IFileSystem& fs, render::IRenderer& renderer);
    float textWidth(const std::string& text, float scale) const;
    std::uint64_t textMesh(render::IRenderer& renderer, const std::string& text, float scale);
    void drawText(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                  const std::string& text, float cx, float cy, float heightUnits,
                  const core::Vec3& color);

    std::uint64_t backingTex_ = 0;
    std::uint64_t linesTex_ = 0;
    std::uint64_t needleTex_ = 0;
    std::uint64_t shiftTex_ = 0;
    std::uint64_t unitQuad_ = 0;
    std::uint64_t needleQuad_ = 0;
    bool gaugeReady_ = false;

    bool fontReady_ = false;
    assets::FrontendFont font_;
    std::unordered_map<int, const assets::FrontendGlyph*> glyphs_;
    std::uint64_t fontTexture_ = 0;
    float atlasW_ = 1.0f, atlasH_ = 1.0f, cellH_ = 32.0f;
    std::unordered_map<std::string, std::uint64_t> textCache_;
};

}  // namespace nfsmw::app
