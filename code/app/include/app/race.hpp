// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/drive.hpp>
#include <app/viewer.hpp>
#include <assets/frontend.hpp>
#include <cstdint>
#include <fs/file_system.hpp>
#include <optional>
#include <platform/window.hpp>
#include <render/renderer.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfsmw::app {

struct RaceCheckpoint {
    std::string name;
    int number = 0;
    core::Vec3 position{};
};

// Closed loop through the L2RA checkpoints in numeric-suffix order.
// cumulative[i] is the arc length from checkpoint 0 to checkpoint i.
struct RaceRoute {
    std::vector<RaceCheckpoint> checkpoints;
    std::vector<float> cumulative;
    float loopLength = 0.0f;
};

// Loads the checkpoint route from TRACKS/L2RA.BUN (chunk 0x34250,
// 164-byte named-object records with a Vec3 position at +88).
std::optional<RaceRoute> loadRaceRoute(fs::IFileSystem& fs);

// Point at arc length s (wraps around the loop), laterally offset from
// the centre line; yawOut receives the segment heading.
core::Vec3 routePoint(const RaceRoute& route, float s, float lateral, float& yawOut);

enum class RaceState { Countdown, Racing, Finished };

struct TrafficCar {
    float routeS = 0.0f;
    float speed = 12.0f;
    float lateral = 0.0f;
    float spin = 0.0f;
    core::Vec3 position{};
    float yaw = 0.0f;
    bool bumpLogged = false;
};

// Race mode: a DriveController (physics, track, chase camera) wrapped by
// countdown/lap/checkpoint state plus kinematic traffic on the route.
// Composition over a parallel controller keeps one physics/track path.
class RaceController {
   public:
    bool init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
              const std::string& textureSubstring, bool showDamage, int laps, int trafficCount);

    void step(const platform::IWindow& window, float dt);
    void setInterpolation(float alpha) { drive_.setInterpolation(alpha); }
    void updateCamera(float frameDt) { drive_.updateCamera(frameDt); }
    void draw(render::IRenderer& renderer, float aspect, const core::Vec3& carTint);

    bool active() const { return active_; }
    RaceState state() const { return state_; }
    float speedKmh() const { return drive_.speedKmh(); }
    const core::Vec3& position() const { return drive_.position(); }
    int gear() const { return drive_.gear(); }
    float rpm() const { return drive_.rpm(); }
    core::Vec2 velocity() const { return drive_.velocity(); }
    float verticalVelocity() const { return drive_.verticalVelocity(); }
    float yaw() const { return drive_.yaw(); }

    int currentLap() const { return currentLap_; }
    int totalLaps() const { return totalLaps_; }
    int nextCheckpointIndex() const { return nextCp_; }
    int checkpointCount() const {
        return route_ ? static_cast<int>(route_->checkpoints.size()) : 0;
    }
    float raceTime() const { return raceTime_; }
    float lastLapTime() const { return lastLapTime_; }
    float bestLapTime() const { return bestLapTime_; }
    float totalTime() const { return totalTime_; }
    const std::vector<float>& lapTimes() const { return lapTimes_; }
    bool wrongWay() const { return wrongWay_; }
    int positionEstimate() const { return positionEstimate_; }
    int trafficCount() const { return static_cast<int>(traffic_.size()); }
 // Pursuit stub: no cop AI in this slice; heat stays 0 until a
 // pursuit controller drives it .
    int heatLevel() const { return heatLevel_; }

   private:
    void updateProgress(float dt);
    void passCheckpoint();
    void placePlayerAtStart();

    bool initTraffic(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& playerCar,
                     int count);
    void snapTrafficZ(core::Vec3& pos) const;
    void stepTraffic(float dt);
    void drawTraffic(render::IRenderer& renderer, const core::Mat4& view, const core::Mat4& proj);
    void collideTraffic();

    bool initHudFont(fs::IFileSystem& fs, render::IRenderer& renderer);
    float textWidth(const std::string& text, float scale) const;
    std::uint64_t textMesh(render::IRenderer& renderer, const std::string& text, float scale);
    void drawHudLine(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                     const std::string& text, float x, float y, float scale,
                     const core::Vec3& color, int align);
    void drawHud(render::IRenderer& renderer, float aspect);

    DriveController drive_;
    CarViewer trafficViewer_;
    std::vector<TrafficCar> traffic_;
    std::optional<RaceRoute> route_;
    bool active_ = false;
    RaceState state_ = RaceState::Countdown;
    int totalLaps_ = 2;
    float countdownT_ = 0.0f;
    int countdownShown_ = 4;
    float raceTime_ = 0.0f;
    float lapStart_ = 0.0f;
    float lastLapTime_ = 0.0f;
    float bestLapTime_ = 0.0f;
    float totalTime_ = 0.0f;
    int currentLap_ = 1;
    int nextCp_ = 0;
    int passedCount_ = 0;
    std::vector<float> lapTimes_;
    float checkpointFlashT_ = 0.0f;
    float wrongTimer_ = 0.0f;
    bool wrongWay_ = false;
    float playerLoopS_ = 0.0f;
    int positionEstimate_ = 1;
    int heatLevel_ = 0;

    bool fontReady_ = false;
    assets::FrontendFont font_;
    std::unordered_map<int, const assets::FrontendGlyph*> glyphs_;
    std::uint64_t fontTexture_ = 0;
    float atlasW_ = 1.0f, atlasH_ = 1.0f, cellH_ = 32.0f;
    std::unordered_map<std::string, std::uint64_t> textCache_;
};

} // namespace nfsmw::app
