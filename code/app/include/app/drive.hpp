// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/viewer.hpp>
#include <assets/vpak.hpp>
#include <cstdint>
#include <game/vehicle.hpp>
#include <platform/window.hpp>
#include <string>
#include <unordered_map>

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
    int gear() const { return vehicle_.state().gear; }
    float rpm() const { return vehicle_.state().rpm; }
    core::Vec2 velocity() const { return vehicle_.state().velocity; }
    float verticalVelocity() const { return vehicle_.state().verticalVelocity; }
    float yaw() const { return vehicle_.state().yaw; }

   private:
    void respawn();

    CarViewer trackViewer_;
    CarViewer carViewer_;
    game::ArcadeVehicle vehicle_;
    std::unordered_map<std::uint32_t, assets::SimSurface> surfaces_;
    bool active_ = false;
    bool prevResetKey_ = false;
    float airTime_ = 0.0f;
    float lastGroundZ_ = 0.0f;
    core::Vec3 cameraPos_{};
    bool cameraInit_ = false;
};

}  // namespace nfsmw::app
