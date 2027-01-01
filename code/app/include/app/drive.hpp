// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/drive_fx.hpp>
#include <app/drive_hud.hpp>
#include <app/viewer.hpp>
#include <array>
#include <assets/vpak.hpp>
#include <audio/audio_engine.hpp>
#include <cstdint>
#include <game/vehicle.hpp>
#include <platform/window.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfsmw::app {

// Drive cameras, cycled with C: smoothed chase, driver hood view and
// low front-bumper view.
enum class DriveCameraMode { Chase, Hood, Bumper };

// Drive mode: instanced track + car under arcade physics with
// a chase camera. Spawn point is searched on the height grid (flattest
// spot near the origin); ground following uses surfaces below the car.
class DriveController {
   public:
    bool init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
              const std::string& textureSubstring, bool showDamage);
    void setAudioEngine(audio::IAudioEngine* engine) { audioEngine_ = engine; }
    void step(const platform::IWindow& window, float dt);
    // Fraction of a fixed step elapsed since the last step (0..1):
    // 0 renders the latest pose, 1 the pose predicted from the last step.
    void setInterpolation(float alpha);
    void updateCamera(float frameDt);
    void draw(render::IRenderer& renderer, float aspect, const core::Vec3& carTint);
    // Chase-camera matrices used by draw(); lets race mode render
    // traffic in the identical view without duplicating camera math.
    void viewProjection(float aspect, core::Mat4& view, core::Mat4& proj) const;
    // Places the car at an explicit pose (race-mode start); resets motion
    // state exactly like respawn() but at the caller's position/yaw.
    void placeAt(const core::Vec3& position, float yaw);
    // Moves the car body without touching velocity (traffic push-out).
    void pushPlayerTo(const core::Vec3& position);
    // Highest drivable surface at (x, y) not above ceilingZ, if any.
    std::optional<float> groundHeightAt(float x, float y, float ceilingZ) const;
    // Highest visual terrain surface at (x, y), if any (traffic cars
    // follow the visible surface where the route polyline leaves the
    // collision road, which can sit below the terrain mesh).
    std::optional<float> terrainHeightAt(float x, float y) const;

    bool active() const { return active_; }
    std::uint64_t envMapId() const { return envMapId_; }
    float speedKmh() const { return vehicle_.speedKmh(); }
    const core::Vec3& position() const { return vehicle_.state().position; }
    int gear() const { return vehicle_.state().gear; }
    float rpm() const { return vehicle_.state().rpm; }
    core::Vec2 velocity() const { return vehicle_.state().velocity; }
    float verticalVelocity() const { return vehicle_.state().verticalVelocity; }
    float yaw() const { return vehicle_.state().yaw; }
    const std::array<float, 4>& wheelSpinAngles() const { return spinAngles_; }
    DriveCameraMode cameraMode() const { return camMode_; }
    core::Vec3 cameraEye() const { return camEye_; }
    core::Vec3 cameraLook() const { return camLook_; }

   private:
    void respawn();
    void captureEnvironment(render::IRenderer& renderer, fs::IFileSystem& fs);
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
    std::uint64_t envMapId_ = 0;
    fs::IFileSystem* fsForEnv_ = nullptr;
    std::uint64_t reflMapId_ = 0;
    float envTimer_ = 0.0f;
    bool envRefresh_ = true;
    bool shadowsEnabled_ = true;
    int shadowSize_ = 1024;
    std::array<float, 4> spinAngles_{};
    float interpolationAlpha_ = 0.0f;
    float airTime_ = 0.0f;
    float lastGroundZ_ = 0.0f;
    float prevVertVel_ = 0.0f;
    bool prevCamKey_ = false;
    DriveCameraMode camMode_ = DriveCameraMode::Chase;
    core::Vec3 camEye_{};
    core::Vec3 camLook_{};
    bool cameraInit_ = false;
    core::Vec3 camTransFromEye_{};
    core::Vec3 camTransFromLook_{};
    float camTransT_ = 1.0f;
    float camFov_ = 1.0f;  // vertical FOV, radians
    float shakeAmp_ = 0.0f;
    float shakeTime_ = 0.0f;
    core::Vec3 shakeOffset_{};
    float wheelBase_ = 2.6f;
    float frontAxle_ = 1.3f;
    float trackWidth_ = 1.5f;
    DriveFx fx_;
    DriveHud hud_;
    std::uint64_t blobTex_ = 0;
    std::uint64_t blobQuad_ = 0;
    std::optional<assets::GarageSpawn> garageSpawn_;
    std::vector<assets::MinimapPoiPos> minimapPois_;
    audio::IAudioEngine* audioEngine_ = nullptr;
    float idleRpm_ = 900.0f;
    float redLineRpm_ = 7000.0f;
    float rpmNormFxLast_ = 0.0f;
    float enginePitchSmooth_ = 0.5f;
    float engineVolumeSmooth_ = 0.0f;
    float skidVolumeSmooth_ = 0.0f;
    // Pre-encoded engine bank layers (off-throttle 0..3, on-throttle
    // 4..6, redline 7); the Engine voice is reloaded on layer changes.
    std::vector<std::vector<std::byte>> engineLayerWavs_;
    int engineLayer_ = 0;
    float engineLayerCooldown_ = 0.0f;
    float rearWheelRadius_ = 0.33f;
    bool skidLooseStable_ = false;
    float skidLooseTimer_ = 0.0f;
};

}  // namespace nfsmw::app
