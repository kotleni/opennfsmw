// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <assets/collision.hpp>
#include <assets/vpak.hpp>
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
    float rpm = 0.0f;
    float rpmNorm = 0.0f;  // 0 idle .. 1 redline (shift light)
    int gear = -1;         // -2 reverse, -1 neutral, >=1 forward gear number
    float yawRad = 0.0f;   // vehicle heading (minimap player arrow)
    core::Vec3 playerPos{};  // world position (minimap pan/POIs)
};

// In-race HUD drawn from the game's HUD textures, following the
// HUD_SingleRace screen layout (854x480 design space, centred
// coordinates, +y down): circular tachometer dial bottom-right
// (fill disc, rim arcs, redline sector, tick lines, needle, digital
// speed and gear inside the dial, shift/N2O icons) and circular
// minimap bottom-left. The dynamic road map inside the minimap is
// not drawn yet (backing disc, rim and player arrow only).
class DriveHud {
   public:
    bool init(fs::IFileSystem& fs, render::IRenderer& renderer, float redlineRpm);
    // Regenerates the road canvas when the player leaves its span and
    // refreshes the pan UVs; safe to call every frame, no-op without a
    // collision world.
    void setMinimapPois(std::vector<assets::MinimapPoiPos> pois) { pois_ = std::move(pois); }
    void updateMinimap(render::IRenderer& renderer, const assets::CollisionWorld* world,
                       const std::unordered_map<std::uint32_t, assets::SimSurface>& surfaces,
                       const core::Vec3& playerPos);
    void draw(render::IRenderer& renderer, float aspect, const DriveHudState& state);

    bool ready() const { return fontReady_ || gaugeReady_; }

   private:
    std::uint64_t loadTexture(fs::IFileSystem& fs, render::IRenderer& renderer, const char* bundle,
                              const std::string& nameUpper, bool prefixMatch);
    bool initFont(fs::IFileSystem& fs, render::IRenderer& renderer);
    bool initDigitFont(fs::IFileSystem& fs, render::IRenderer& renderer);
    void drawDigitText(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                       const std::string& text, float cx, float cy, float heightUnits,
                       const core::Vec3& color, bool rightAlign);
    float textWidth(const std::string& text, float scale) const;
    std::uint64_t textMesh(render::IRenderer& renderer, const std::string& text, float scale);
    void drawText(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                  const std::string& text, float cx, float cy, float heightUnits,
                  const core::Vec3& color);

    std::uint64_t backing2Tex_ = 0;
    std::uint64_t linesTex_ = 0;
    std::uint64_t needleTex_ = 0;
    std::uint64_t shiftTex_ = 0;
    std::uint64_t n20Tex_ = 0;
    std::uint64_t minimapTex_ = 0;
    std::uint64_t playerIconTex_ = 0;
    std::uint64_t safehouseIconTex_ = 0;
    std::uint64_t carlotIconTex_ = 0;
    std::uint64_t chopshopIconTex_ = 0;
    std::vector<assets::MinimapPoiPos> pois_;
    std::uint64_t minimapCanvasTex_ = 0;
    std::uint64_t minimapSheetTex_ = 0;  // assembled MINI_MAP.BIN sheet (preferred)
    std::uint64_t roadDisc_ = 0;
    core::Vec3 canvasCentre_{};
    bool canvasReady_ = false;
    std::uint64_t unitQuad_ = 0;
    std::uint64_t rimDimQuad_ = 0;
    std::uint64_t needleQuad_ = 0;
    std::uint64_t discQuad_ = 0;
    std::uint64_t fillDisc_ = 0;
    std::uint64_t darkBox_ = 0;
    std::uint64_t redlineArc_ = 0;
    float linesMaxRpm_ = 8000.0f;
    bool gaugeReady_ = false;

    bool fontReady_ = false;
    assets::FrontendFont font_;
    // Segmented digit font (FONT_MW_CUSTOM_NUMBERS from FrontB) for
    // the speedometer/gear readouts.
    assets::FrontendFont digitFont_;
    std::unordered_map<int, const assets::FrontendGlyph*> digitGlyphs_;
    std::uint64_t digitTexture_ = 0;
    float digitAtlasW_ = 1.0f, digitAtlasH_ = 1.0f, digitCellH_ = 37.0f;
    std::unordered_map<std::string, std::uint64_t> digitCache_;
    std::unordered_map<int, const assets::FrontendGlyph*> glyphs_;
    std::uint64_t fontTexture_ = 0;
    float atlasW_ = 1.0f, atlasH_ = 1.0f, cellH_ = 32.0f;
    std::unordered_map<std::string, std::uint64_t> textCache_;
};

}  // namespace nfsmw::app
