// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive.hpp>
#include <assets/geometry.hpp>
#include <assets/track_height.hpp>
#include <assets/vpak.hpp>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>

namespace nfsmw::app {
namespace {

game::VehicleInput readInput(const platform::IWindow& window) {
    game::VehicleInput in;
    in.throttle =
        (window.isKeyDown(platform::Key::W) || window.isKeyDown(platform::Key::Up)) ? 1.0f : 0.0f;
    in.brake =
        (window.isKeyDown(platform::Key::S) || window.isKeyDown(platform::Key::Down)) ? 1.0f : 0.0f;
    in.steer =
        ((window.isKeyDown(platform::Key::A) || window.isKeyDown(platform::Key::Left)) ? 1.0f
                                                                                       : 0.0f) -
        ((window.isKeyDown(platform::Key::D) || window.isKeyDown(platform::Key::Right)) ? 1.0f
                                                                                        : 0.0f);
    in.handbrake = window.isKeyDown(platform::Key::Space);
    return in;
}

}  // namespace

bool DriveController::init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
                           const std::string& textureSubstring, bool showDamage) {
    if (!trackViewer_.initTrack(fs, renderer)) return false;
    if (!carViewer_.init(fs, renderer, car, textureSubstring, showDamage)) return false;
    // Real tuning from attributes.bin when available (VPAK).
    if (auto attr = fs.read("GLOBAL/attributes.bin")) {
        std::string lower = car;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (auto tuning = assets::loadCarTuning(*attr, lower); tuning && tuning->found) {
            float peak = 300.0f;
            for (float t : tuning->torqueCurve) peak = std::max(peak, t);
            float gear1 = 3.0f;
            for (float g : tuning->gearRatios) gear1 = std::max(gear1, g);
            float minGear = gear1;
            for (float g : tuning->gearRatios)
                if (g > 0.1f) minGear = std::min(minGear, g);
            game::VehicleParams params;
            params.engineAccel = std::clamp(
                peak * gear1 * tuning->finalGear / (0.33f * tuning->massKg), 5.0f, 16.0f);
            params.topSpeed = std::clamp(
                tuning->redLineRpm / 60.0f * 2.07f / (minGear * tuning->finalGear), 50.0f, 95.0f);
            params.brakeDecel = std::clamp(30000.0f / tuning->massKg, 14.0f, 26.0f);
            vehicle_.setParams(params);
            core::logInfo(
                std::format("drive: tuning {} mass={:.0f}kg peakTorque={:.0f} wheelBase={:.2f}m "
                            "accel={:.1f} topSpeed={:.0f}km/h",
                            car, tuning->massKg, peak, tuning->wheelBase, params.engineAccel,
                            params.topSpeed * 3.6f));
        }
    }
    active_ = true;
    respawn();
    return true;
}

void DriveController::respawn() {
    const assets::HeightGrid* grid = trackViewer_.heightGrid();
    core::Vec3 spawn{0.0f, -150.0f, 0.0f};
    float yaw = 0.0f;
    float bestScore = 1e30f;
    if (grid) {
        for (float x = -2000.0f; x <= 2000.0f; x += 50.0f) {
            for (float y = -2000.0f; y <= 2000.0f; y += 50.0f) {
                auto h = assets::sampleHeightBelow(*grid, x, y, 200.0f);
                if (!h || *h < -5.0f || *h > 120.0f) continue;
                float slope = 0.0f;
                bool ok = true;
                for (float dx : {-5.0f, 5.0f}) {
                    for (float dy : {-5.0f, 5.0f}) {
                        auto hn = assets::sampleHeightBelow(*grid, x + dx, y + dy, 200.0f);
                        if (!hn) {
                            ok = false;
                            break;
                        }
                        slope = std::max(slope, std::abs(*hn - *h));
                    }
                    if (!ok) break;
                }
                if (ok && slope < bestScore) {
                    bestScore = slope;
                    spawn = {x, y, *h};
                }
            }
        }
    }
    vehicle_.reset(spawn, yaw);
    cameraInit_ = false;
    core::logInfo(std::format("drive: spawned at ({:.0f}, {:.0f}, {:.1f}) slope {:.2f}", spawn.x,
                              spawn.y, spawn.z, bestScore < 1e29f ? bestScore : -1.0f));
}

void DriveController::step(const platform::IWindow& window, float dt) {
    if (!active_) return;
    bool reset = window.isKeyDown(platform::Key::R);
    if (reset && !prevResetKey_) respawn();
    prevResetKey_ = reset;
    const assets::HeightGrid* grid = trackViewer_.heightGrid();
    vehicle_.update(dt, readInput(window), [grid](float x, float y, float ceiling) {
        if (!grid) return std::optional<float>{};
        return assets::sampleHeightBelow(*grid, x, y, ceiling);
    });
}

void DriveController::updateCamera(float frameDt) {
    if (!active_) return;
    const game::VehicleState& s = vehicle_.state();
    float cy = std::cos(s.yaw), sy = std::sin(s.yaw);
    core::Vec3 desired{s.position.x - cy * 9.0f, s.position.y - sy * 9.0f, s.position.z + 3.2f};
    if (!cameraInit_) {
        cameraPos_ = desired;
        cameraInit_ = true;
        return;
    }
    float k = 1.0f - std::exp(-frameDt * 4.0f);
    cameraPos_ = cameraPos_ + (desired - cameraPos_) * k;
}

void DriveController::draw(render::IRenderer& renderer, float aspect, const core::Vec3& carTint) {
    if (!active_) return;
    const game::VehicleState& s = vehicle_.state();
    float cy = std::cos(s.yaw), sy = std::sin(s.yaw);
    core::Vec3 look{s.position.x + cy * 4.0f, s.position.y + sy * 4.0f, s.position.z + 1.2f};
    core::Mat4 view = core::Mat4::lookAt(cameraPos_, look, core::Vec3{0, 0, 1});
    core::Mat4 proj = core::Mat4::perspective(1.0f, aspect > 0.0f ? aspect : 1.0f, 0.1f, 4000.0f);
    renderer.setTint(core::Vec3{1.0f, 1.0f, 1.0f});
    trackViewer_.drawWith(renderer, view, proj, core::Mat4::identity());
    renderer.setTint(carTint);
    core::Vec3 carPos = s.position;
    carPos.z -= carViewer_.modelBoundsMinZ();
    core::Mat4 pose = core::Mat4::translation(carPos) * core::Mat4::rotationZ(s.yaw);
    carViewer_.drawWith(renderer, view, proj, pose);
}

}  // namespace nfsmw::app
