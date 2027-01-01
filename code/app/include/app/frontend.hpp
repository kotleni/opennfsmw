// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/frontend_backdrop.hpp>
#include <app/frontend_vm.hpp>
#include <app/profile.hpp>
#include <array>
#include <assets/frontend.hpp>
#include <cstdint>
#include <filesystem>
#include <fs/file_system.hpp>
#include <map>
#include <memory>
#include <optional>
#include <platform/window.hpp>
#include <render/renderer.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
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
    const std::string& selectedCar() const { return selectedCar_; }
    void setStartScreen(std::string name) { startScreen_ = std::move(name); }
    void setForceNameEntry(bool on) { forceNameEntry_ = on; }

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
        int optionN = 0;                   // OPTION_n slot number when applicable
        std::string screen;                // target screen for action 3
        std::uint64_t corners[4] = {0, 0, 0, 0};
    };
    struct BuiltScreen {
        const assets::FrontendScreen* screen = nullptr;
        std::vector<DrawItem> items;  // painter order
        std::vector<Focusable> focusables;
        // MC_Bootup name-entry field (Ot2 SH 0xd035e237), drawn dynamically.
        bool hasNameField = false;
        core::Vec3 nameFieldPos;
        float nameFieldScaleX = 1, nameFieldScaleY = 1;
        int nameFieldFont = -1;
        // MainMenu centre selected-option slot + title label anchor.
        bool hasCentreIcon = false;
        float centreX0 = 0, centreY0 = 0, centreX1 = 0, centreY1 = 0;
        bool hasBackdrop = false;  // fullscreen alpha-0 viewport quad present
        float backdropZ = 0;       // painter z of the viewport quad
        bool hasOptionTitle = false;
        core::Vec3 optionTitlePos;
        float optionTitleScale = 1;
        // Scrp VM settled at build (static settled rendering;
        // per-frame playback needs dynamic meshes, deferred).
        std::unique_ptr<FrontendVM> vm;
        std::vector<FEPropStore> vmInitProps;
    };
    struct FontView {
        const assets::FrontendFont* font = nullptr;
        std::unordered_map<unsigned, const assets::FrontendGlyph*> glyphs;
        std::uint64_t texture = 0;
        float atlasW = 512, atlasH = 512, cellH = 32;
        bool isTitle = false;
    };

    const BuiltScreen* showScreen(const std::string& name);
    void drawScreen(const BuiltScreen& built, int focusIndex, int windowW, int windowH);
    void openInventory();
    void drawInventory(const core::Mat4& proj, float& order);
    void drawNameEntry(const core::Mat4& proj, float& order);
    void mergeGlobalTextureBundles(fs::IFileSystem& fs);
    void drawCentreIcon(const BuiltScreen& built, const Focusable* foc, const core::Mat4& proj,
                        float& order);
    void drawTraxBar(const BuiltScreen& built, const core::Mat4& proj, float& order);
    const std::array<std::uint64_t, 4>& centreCorners(const BuiltScreen& built);
    static int initialFocusIndex(const BuiltScreen& built);
    std::uint64_t buildTextMesh(const std::string& text, float centreX, float centreY, float scale,
                                const core::Vec3& color);
    std::uint64_t buildTextMeshAt(const FontView& view, const std::string& text, float x, float y,
                                  float scaleX, float scaleY, const core::Vec3& color,
                                  bool centre = false);
    std::uint64_t textureForResource(const assets::FrontendScreen& screen,
                                     std::uint32_t hashOh) const;
    std::string textForObject(const assets::FrontendObject& obj) const;
    const BuiltScreen* showNameEntryScreen();

    render::IRenderer* renderer_ = nullptr;
    std::optional<assets::FrontendData> data_;
    std::unordered_map<std::string, std::uint64_t> textureByNormalizedName_;
    std::unordered_map<std::uint32_t, std::string> stringsByHash_;
    std::map<std::string, BuiltScreen> builtByName_;
    std::uint64_t cornerTexture_ = 0;
    const assets::FrontendFont* titleFont_ = nullptr;
    std::vector<assets::FrontendVehicle> vehicles_;
    std::vector<std::string> vehicleDirs_;
    bool inventoryOpen_ = false;
    bool inventoryBuilt_ = false;
    int inventoryIndex_ = 0;
    std::string selectedCar_;
    std::uint64_t inventoryPanel_ = 0;
    std::vector<std::uint64_t> inventoryRowMeshes_;
    std::vector<std::array<std::uint64_t, 4>> inventoryRowCorners_;
    std::uint64_t fontTexture_ = 0;
    float atlasW_ = 512, atlasH_ = 512;
    std::unordered_map<unsigned, const assets::FrontendGlyph*> glyphByCode_;
    std::unordered_map<std::uint32_t, std::uint64_t> textureByHash_;
    std::vector<FontView> fontViews_;
    int bodyFontView_ = -1, titleFontView_ = -1;
    std::unordered_set<std::uint32_t> forceHiddenOps_;
    std::uint32_t forceShowOp_ = 0;
    std::string startScreen_;
    bool forceNameEntry_ = false;
    const BuiltScreen* nameEntryBuilt_ = nullptr;
    FrontendBackdrop backdrop_;
    std::map<std::pair<std::string, int>, std::uint64_t> centreIconMeshes_;
    std::map<std::string, std::uint64_t> carouselMeshes_;
    std::map<std::pair<std::string, int>, std::uint64_t> optionTitleMeshes_;
    std::map<std::string, std::array<std::uint64_t, 4>> centreCornerMeshes_;
    std::vector<assets::MusicTrack> musicTracks_;
    int traxFrame_ = 0;
    int traxCachedTrack_ = -1;
    std::uint64_t traxPanelMesh_ = 0;
    std::array<std::uint64_t, 3> traxTextMeshes_{};
    std::optional<Profile> profile_;
    std::filesystem::path profilePath_;
    bool nameEntryOpen_ = false;
    std::string nameBuffer_;
    std::string nameTextCached_;
    std::uint64_t namePanelMesh_ = 0, namePromptMesh_ = 0, nameTextMesh_ = 0;
    std::vector<int> inventoryVisible_;
};

}  // namespace nfsmw::app
