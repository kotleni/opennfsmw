// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/viewer.hpp>
#include <array>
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
    // Fraction of a fixed step elapsed since the last step (0..1):
    // 0 renders the latest pose, 1 the pose predicted from the last step.
    void setInterpolation(float alpha);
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
    const std::array<float, 4>& wheelSpinAngles() const { return spinAngles_; }

   private:
    void respawn();
    struct Pose {
        core::Vec3 position{};
        float yaw = 0.0f;
        float pitchRad = 0.0f;
        float rollRad = 0.0f;
    };
    Pose renderPose() const;

    CarViewer trackViewer_;
    CarViewer carViewer_;
    game::ArcadeVehicle vehicle_;
    std::unordered_map<std::uint32_t, assets::SimSurface> surfaces_;
    bool active_ = false;
    bool prevResetKey_ = false;
    core::Vec3 prevPosition_{};
    float prevYaw_ = 0.0f;
    float prevPitchRad_ = 0.0f;
    float prevRollRad_ = 0.0f;
    std::array<float, 4> spinAngles_{};
    float interpolationAlpha_ = 0.0f;
    float airTime_ = 0.0f;
    float lastGroundZ_ = 0.0f;
    core::Vec3 cameraPos_{};
    bool cameraInit_ = false;
};

}  // namespace nfsmw::app
