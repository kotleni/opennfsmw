// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/race.hpp>
#include <array>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <numbers>

namespace nfsmw::app {
namespace {

constexpr float kWheelRadius = 0.33f;
constexpr float kBumpDistance = 3.4f;

}  // namespace

void RaceController::snapTrafficZ(core::Vec3& pos) const {
    // Prefer the visual terrain surface near the route-line height:
    // where the sparse checkpoint polyline cuts a corner, the
    // collision road can run below the terrain mesh (car buried in
    // the hill) or the line can float above a valley. A terrain
    // surface far above the line is a bridge deck over the route, in
    // which case the collision ground wins.
    float lineZ = pos.z;
    if (auto t = drive_.terrainHeightAt(pos.x, pos.y); t && *t < lineZ + 25.0f) {
        pos.z = *t;
        return;
    }
    if (auto c = drive_.groundHeightAt(pos.x, pos.y, lineZ + 30.0f);
        c && std::abs(*c - lineZ) < 30.0f)
        pos.z = *c;
}

bool RaceController::initTraffic(fs::IFileSystem& fs, render::IRenderer& renderer,
                                 const std::string& playerCar, int count) {
    if (count <= 0 || !route_) return false;
    // Kinematic traffic tier (cf. Traffic suspension variants in the
    // tuning database): a plain car mesh, no vehicle physics. TAXI is
    // the first choice, then the dedicated traffic taxi, then the
    // player's own car so traffic still renders on partial installs.
    const std::string candidates[] = {"TAXI", "TRAFTAXI", playerCar};
    std::string used;
    for (const std::string& name : candidates) {
        if (name.empty() || name == used) continue;
        if (trafficViewer_.init(fs, renderer, name, "", false)) {
            used = name;
            break;
        }
    }
    if (used.empty()) {
        core::logWarn("race: no traffic car model available, traffic disabled");
        return false;
    }
    traffic_.clear();
    for (int i = 0; i < count; ++i) {
        TrafficCar car;
        car.routeS = playerLoopS_ + 45.0f + static_cast<float>(i) * 170.0f +
                     static_cast<float>(i % 4) * 35.0f;
        car.speed = 11.0f + static_cast<float>((i * 7) % 6);
        car.lateral = (i % 2 == 0) ? 2.3f : -2.3f;
        float yaw = 0.0f;
        car.position = routePoint(*route_, car.routeS, car.lateral, yaw);
        snapTrafficZ(car.position);
        car.yaw = yaw;
        traffic_.push_back(car);
    }
    core::logInfo(std::format("race: {} traffic cars ({}) on route", traffic_.size(), used));
    if (!traffic_.empty()) {
        const TrafficCar& first = traffic_.front();
        core::logInfo(std::format("race: traffic[0] at ({:.0f}, {:.0f}, {:.1f}) speed {:.0f} m/s",
                                  first.position.x, first.position.y, first.position.z,
                                  first.speed));
    }
    return true;
}

void RaceController::stepTraffic(float dt) {
    if (traffic_.empty() || !route_) return;
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    for (TrafficCar& car : traffic_) {
        car.routeS = std::fmod(car.routeS + car.speed * dt, route_->loopLength);
        if (car.routeS < 0.0f) car.routeS += route_->loopLength;
        float yaw = car.yaw;
        core::Vec3 p = routePoint(*route_, car.routeS, car.lateral, yaw);
        snapTrafficZ(p);
        car.position = p;
        car.yaw = yaw;
        float spin = std::fmod(car.spin + car.speed / kWheelRadius * dt, kTwoPi);
        car.spin = spin < 0.0f ? spin + kTwoPi : spin;
    }
}

void RaceController::drawTraffic(render::IRenderer& renderer, const core::Mat4& view,
                                 const core::Mat4& proj) {
    renderer.setTint(core::Vec3{1.0f, 1.0f, 1.0f});
    for (const TrafficCar& car : traffic_) {
        core::Vec3 pos = car.position;
        pos.z -= trafficViewer_.modelBoundsMinZ();
        core::Mat4 pose = core::Mat4::translation(pos) * core::Mat4::rotationZ(car.yaw);
        trafficViewer_.drawWith(renderer, view, proj, pose);
        std::array<float, 4> spin{car.spin, car.spin, car.spin, car.spin};
        trafficViewer_.drawWheels(renderer, view, proj, pose, 0.0f, 0.0f, spin);
    }
}

void RaceController::collideTraffic() {
    // Approximation: planar sphere push-out of the player body. The
    // traffic car is not slowed or deflected (kinematic), and no
    // velocity exchange is modelled.
    const core::Vec3& p = drive_.position();
    for (TrafficCar& car : traffic_) {
        float dx = p.x - car.position.x, dy = p.y - car.position.y;
        float dz = p.z - car.position.z;
        float dist = std::sqrt(dx * dx + dy * dy);
        if (dist >= kBumpDistance || std::abs(dz) > 2.5f) continue;
        float ux = dist > 0.01f ? dx / dist : -std::sin(car.yaw);
        float uy = dist > 0.01f ? dy / dist : std::cos(car.yaw);
        drive_.pushPlayerTo(
            {car.position.x + ux * kBumpDistance, car.position.y + uy * kBumpDistance, p.z});
        if (!car.bumpLogged) {
            car.bumpLogged = true;
            core::logInfo(std::format("race: traffic bump at ({:.0f}, {:.0f})", p.x, p.y));
        }
        break;
    }
}

}  // namespace nfsmw::app
