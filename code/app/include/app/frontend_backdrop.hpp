// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <fs/file_system.hpp>
#include <map>
#include <render/renderer.hpp>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nfsmw::app {

// 3D menu backdrop: one FRONTEND/PLATFORMS stage plus the hero car,
// rendered behind the 2D frontend plane. The screen name selects the
// platform and the FE_ATTRIB camera angle; FE_BD_PLATFORM forces a
// platform and FE_CAM_* env vars override camera fields.
// Stages and cars are loaded lazily and cached by path/name.
class FrontendBackdrop {
   public:
    // Camera pose from one FE_ATTRIB "angles" collection: fov (deg),
    // lookat point in car space, orbit azimuth (deg), elevation (raw
    // @84 value, tenths of a degree), roll (deg) and orbit radius.
    struct Cam {
        float fov = 55.0f;
        float lookX = 1.2f, lookY = -0.3f, lookZ = 0.3f;
        float azimuth = 97.7f;
        float roll = 7.3f;
        float radius = 5.5f;
        float elevation = -3.0f;
    };

    void attach(fs::IFileSystem& fs, render::IRenderer& renderer);
    void renderForScreen(render::IRenderer& renderer, const std::string& screenName,
                         const std::string& carName, int windowW, int windowH);

   private:
    struct BackdropPart {
        std::uint64_t mesh = 0;
        std::uint64_t texture = 0;
        std::uint64_t normalTexture = 0;
        std::uint64_t specularTexture = 0;
    };
    struct Stage {
        std::vector<BackdropPart> parts;
    };
    struct CarAssets {
        std::vector<BackdropPart> parts;
        std::uint64_t shadowMesh = 0;
        bool ok = false;
    };

    static Cam camForScreen(const std::string& screenName, std::string& platformPath);
    const Stage* ensureStage(const std::string& platformPath);
    const CarAssets* ensureCar(const std::string& carName);

    fs::IFileSystem* fs_ = nullptr;
    render::IRenderer* renderer_ = nullptr;
    core::Vec3 carPos_{};
    float carYaw_ = 0.0f;
    bool carPoseInit_ = false;
    std::map<std::string, Stage> stages_;
    std::set<std::string> stageFailed_;
    std::map<std::string, CarAssets> cars_;
};

}  // namespace nfsmw::app
