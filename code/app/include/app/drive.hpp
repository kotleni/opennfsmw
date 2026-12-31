// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/viewer.hpp>
#include <game/vehicle.hpp>
#include <platform/window.hpp>
#include <string>

namespace nfsmw::app {

// Drive mode: instanced track + car under arcade physics with
// a chase camera. Spawn point is searched on the height grid (flattest
// spot near the origin); ground following uses surfaces below the car.
class DriveController {
   public:
    bool init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
              const std::string& textureSubstring, bool showDamage);
    void step(const platform::IWindow& window, float dt);
    void updateCamera(float frameDt);
    void draw(render::IRenderer& renderer, float aspect, const core::Vec3& carTint);

    bool active() const { return active_; }
    float speedKmh() const { return vehicle_.speedKmh(); }
    const core::Vec3& position() const { return vehicle_.state().position; }

   private:
    void respawn();

    CarViewer trackViewer_;
    CarViewer carViewer_;
    game::ArcadeVehicle vehicle_;
    bool active_ = false;
    bool prevResetKey_ = false;
    core::Vec3 cameraPos_{};
    bool cameraInit_ = false;
};

}  // namespace nfsmw::app
