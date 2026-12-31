// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <fs/file_system.hpp>
#include <render/renderer.hpp>
#include <utility>
#include <vector>

namespace nfsmw::app {

// 3D menu backdrop: track scenery around the Old Factory district plus the
// hero BMWM3GTR, rendered with the FE angle3-style camera (fov 55) behind
// the 2D frontend plane. Pose is tunable via FE_CAM_* / FE_BD_* env vars.
class FrontendBackdrop {
   public:
    void attach(fs::IFileSystem& fs, render::IRenderer& renderer);
    bool ready();
    void render(render::IRenderer& renderer, int windowW, int windowH);

   private:
    bool ensureLoaded();
    fs::IFileSystem* fs_ = nullptr;
    render::IRenderer* renderer_ = nullptr;
    bool tried_ = false, loaded_ = false;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> parts_;  // (mesh, texture)
    std::uint64_t shadowMesh_ = 0;
    core::Vec3 carPos_{};
    float carYaw_ = 0.0f;
};

}  // namespace nfsmw::app
