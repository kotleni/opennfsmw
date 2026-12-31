// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <functional>
#include <optional>

namespace nfsmw::game {

struct VehicleInput {
    float throttle = 0.0f;  // 0..1
    float brake = 0.0f;     // 0..1 (reverse when stopped)
    float steer = 0.0f;     // -1 (right) .. 1 (left)
    bool handbrake = false;
};

struct VehicleParams {
    float engineAccel = 13.0f;  // m/s^2 at standstill (tapers to top speed)
    float topSpeed = 78.0f;     // m/s
    float brakeDecel = 22.0f;   // m/s^2
};

struct VehicleState {
    core::Vec3 position{};  // world, z up; z is the ground contact point
    core::Vec2 velocity{};  // world x/y planar velocity
    float yaw = 0.0f;       // heading around z (0 = +x)
    float verticalVelocity = 0.0f;
    bool grounded = false;
};

// Original arcade vehicle model: longitudinal engine/brake/drag,
// speed-sensitive steering, lateral grip kill (drift with handbrake),
// vertical snap to a sampled ground height. Tuning constants are
// placeholders until VPAK car data is decoded.
class ArcadeVehicle {
   public:
    using GroundHeightFn = std::function<std::optional<float>(float x, float y, float ceilingZ)>;

    void reset(const core::Vec3& position, float yaw);
    void setParams(const VehicleParams& params) { params_ = params; }
    void update(float dt, const VehicleInput& input, const GroundHeightFn& groundAt);
    const VehicleState& state() const { return state_; }
    float speedKmh() const;

   private:
    VehicleState state_;
    VehicleParams params_;
};

}  // namespace nfsmw::game
