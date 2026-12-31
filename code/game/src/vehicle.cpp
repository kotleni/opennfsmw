// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <cmath>
#include <game/vehicle.hpp>

namespace nfsmw::game {
namespace {

constexpr float kTopSpeed = 78.0f;     // m/s (~280 km/h)
constexpr float kEngineAccel = 13.0f;  // m/s^2 at standstill
constexpr float kBrakeDecel = 22.0f;
constexpr float kReverseAccel = 9.0f;
constexpr float kReverseTopSpeed = 14.0f;
constexpr float kDrag = 0.12f;          // linear drag coefficient
constexpr float kGripRate = 9.0f;       // 1/s lateral velocity kill
constexpr float kDriftGripRate = 1.4f;  // handbrake
constexpr float kGravity = 30.0f;

}  // namespace

void ArcadeVehicle::reset(const core::Vec3& position, float yaw) {
    state_ = {};
    state_.position = position;
    state_.yaw = yaw;
}

float ArcadeVehicle::speedKmh() const {
    return std::sqrt(state_.velocity.x * state_.velocity.x +
                     state_.velocity.y * state_.velocity.y) *
           3.6f;
}

void ArcadeVehicle::update(float dt, const VehicleInput& input, const GroundHeightFn& groundAt) {
    if (dt <= 0.0f) return;
    const float cy = std::cos(state_.yaw), sy = std::sin(state_.yaw);
    const core::Vec2 fwd{cy, sy};
    const core::Vec2 right{sy, -cy};
    float speedF = state_.velocity.x * fwd.x + state_.velocity.y * fwd.y;
    float speedR = state_.velocity.x * right.x + state_.velocity.y * right.y;

    // Longitudinal forces along forward axis.
    float accel = input.throttle * kEngineAccel * std::max(0.0f, 1.0f - speedF / kTopSpeed);
    if (input.brake > 0.0f) {
        if (speedF > 0.5f)
            accel -= input.brake * kBrakeDecel;
        else if (speedF > -kReverseTopSpeed)
            accel -= input.brake * kReverseAccel;
    }
    accel -= speedF * kDrag;
    state_.velocity.x += fwd.x * accel * dt;
    state_.velocity.y += fwd.y * accel * dt;

    // Lateral grip: kill sideways velocity (relaxed with handbrake -> drift).
    float grip = input.handbrake ? kDriftGripRate : kGripRate;
    float kill = std::min(1.0f, grip * dt);
    state_.velocity.x -= right.x * speedR * kill;
    state_.velocity.y -= right.y * speedR * kill;

    // Steering: yaw rate grows with speed to a point, then tapers; flips in reverse.
    float speedTaper = 1.35f - 0.9f * std::min(1.0f, std::abs(speedF) / kTopSpeed);
    float yawRate = input.steer * std::clamp(speedF / 5.0f, -1.0f, 1.0f) * speedTaper;
    if (input.handbrake && std::abs(speedF) > 3.0f) yawRate *= 1.6f;
    state_.yaw += yawRate * dt;

    state_.position.x += state_.velocity.x * dt;
    state_.position.y += state_.velocity.y * dt;

    // Vertical: fall until contacting the sampled ground below the car.
    auto ground = groundAt(state_.position.x, state_.position.y, state_.position.z + 6.0f);
    if (ground && state_.position.z <= *ground + 0.05f && state_.verticalVelocity <= 0.0f) {
        state_.position.z = *ground;
        state_.verticalVelocity = 0.0f;
        state_.grounded = true;
    } else {
        state_.verticalVelocity -= kGravity * dt;
        state_.position.z += state_.verticalVelocity * dt;
        state_.grounded = false;
        if (ground && state_.position.z < *ground) {
            state_.position.z = *ground;
            state_.verticalVelocity = 0.0f;
            state_.grounded = true;
        } else if (!ground && state_.position.z < -2.0f) {
            state_.position.z = -2.0f;
            state_.verticalVelocity = 0.0f;
        }
    }
}

}  // namespace nfsmw::game
