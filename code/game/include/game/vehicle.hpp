// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <core/math.hpp>
#include <game/vehicle_constants.h>
#include <functional>
#include <optional>
#include <vector>

namespace nfsmw::game {

struct VehicleInput {
    float throttle = 0.0f;  // 0..1
    float brake = 0.0f;     // 0..1 (auto-reverse at standstill)
    float steer = 0.0f;     // -1 (right) .. 1 (left) in this codebase
    bool handbrake = false;
};

// Ground contact reported by the world query for one wheel.
struct WheelGround {
    float height = 0;
    core::Vec3 normal{0, 0, 1};
    float lateralGrip = 1.0f;
    float driveGrip = 1.0f;
    float rollingResistance = 1.0f;
    float groundFriction = 1.0f;
    float muTotal = 1.0f;
};

// Vehicle parameters, filled from the tuning database in drive mode.
// Torque values are ft*lb as stored; axle pairs are (front, rear).
struct VehicleParams {
    float massKg = 1400.0f;
    std::vector<float> torqueCurve{250, 320, 380, 400, 370, 330, 300, 280, 270};
    float idleRpm = 900.0f;
    float redLineRpm = 7000.0f;
    float maxRpm = 8000.0f;
    float flywheelMass = 10.0f;
    std::vector<float> engineBraking{0.7f, 0.8f, 0.9f};
    std::vector<float> gearRatios{2.8f, 0,    3.6f, 2.0f,
                                  1.4f, 1.1f, 0.9f, 0.75f};  // 0 rev, 1 neutral, 2 first...
    std::vector<float> gearEfficiency{1, 1, 1, 1, 1, 1, 1, 1};
    float finalGear = 3.5f;
    std::array<float, 3> differential{0.7f, 0.7f, 0};
    float torqueSplit = 0.0f;
    float torqueConverter = 0.0f;
    float clutchSlip = 0.7f;
    float shiftSpeed = 0.25f;
    float wheelBase = 2.6f;
    float frontAxle = 1.3f;
    float frontWeightBias = 54.0f;  // percent on the front axle
    std::array<float, 2> trackWidth{1.5f, 1.5f};
    float dragCoefficient = 0.34f;
    float aeroCoefficient = 0.25f;
    float aeroCg = 47.0f;
    std::array<float, 2> travel{6.5f, 6.5f};         // inches
    std::array<float, 2> rideHeight{8.5f, 8.5f};     // inches
    std::array<float, 2> springStiffness{430, 420};  // lb/in
    std::array<float, 2> springProgression{9, 9};    // per metre
    std::array<float, 2> shockStiffness{65, 60};     // lb*s/in, compression
    std::array<float, 2> shockExtStiffness{80, 80};  // lb*s/in, extension
    std::array<float, 2> shockValving{24, 24};       // in/s
    std::array<float, 2> shockDigression{0.3f, 0.3f};
    float shockBlowout = 8.0f;  // retained tuning data; blow-out threshold is total wheel force
    std::array<float, 2> swaybarStiffness{300, 320};  // lb/in
    float rollCenter = 9.0f;                          // inches
    std::array<float, 2> rimSize{18, 18};             // inches
    std::array<float, 2> sectionWidth{315, 315};      // mm
    std::array<float, 2> aspectRatio{30, 30};         // percent
    std::array<float, 2> gripScale{1, 1};
    std::array<float, 2> staticGrip{2.0f, 2.0f};
    std::array<float, 2> dynamicGrip{1.8f, 1.8f};
    float steeringFactor = 1.0f;
    float steerSpeed = 180.0f;  // ecar SteerSpeed: steering rate scale (deg/s domain)
    std::vector<float> yawControl{0.1f, 0.5f, 0.8f, 1.0f};
    float yawSpeed = 0.4f;
    std::array<float, 2> brakes{300, 500};  // ft*lb per axle
    float ebrake = 800.0f;                  // ft*lb
    std::array<float, 2> brakeLock{1.0f, 3.6f};
    float gravity = -9.81f;
    float wallFriction = 0.4f;
    float wallRestitution = 0.05f;
    std::array<std::array<float, 4>, 4> tireOffsets{};  // x fwd, y left, z up, w radius-ish
};

struct VehicleState {
    core::Vec3 position{};  // body origin at ground contact level, z up
    core::Vec2 velocity{};  // world x/y planar velocity
    float yaw = 0.0f;       // heading around z (0 = +x), + turns left
    float yawVelocity = 0.0f;
    float verticalVelocity = 0.0f;
    bool grounded = false;
    int gear = 2;
    float rpm = 900.0f;
    float steerAngleRad = 0.0f;  // average front wheel angle, + left
    float steerLeftRad = 0.0f;
    float steerRightRad = 0.0f;
    float pitchRad = 0.0f;              // body pitch, + nose up
    float rollRad = 0.0f;               // body roll, + roll right (right side compressed)
    std::array<float, 4> wheelSpeed{};  // rad/s, FL FR RL RR
    int wheelsOnGround = 0;
    bool fellOut = false;
};

// Planar vehicle model driven by tuning-database parameters: engine
// torque curve with clutch and automatic gearbox, per-wheel tire
// forces with a friction ellipse, speed-sensitive steering with
// Ackermann geometry and smoothed input, aerodynamic drag/downforce,
// per-wheel spring/damper/anti-roll-bar loads with longitudinal and
// lateral transfer, derived body pitch/roll, yaw from the tire yaw
// torque scaled by the tuning yaw-speed value, and ground contact
// probed at the four wheels.
class ArcadeVehicle {
   public:
    using GroundFn = std::function<std::optional<WheelGround>(float x, float y, float ceilingZ)>;

    void reset(const core::Vec3& position, float yaw);
    void setParams(const VehicleParams& params);
    void update(float dt, const VehicleInput& input, const GroundFn& groundAt);
    const VehicleState& state() const { return state_; }
    const std::array<float, 4>& wheelLoads() const { return wheelLoad_; }  // FL FR RL RR, N
    float speedKmh() const;
    float steerInput() const { return steerRaw_; }     // raw input, -1..1 (+ left)
    float driftFactor() const { return driftValue_; }  // 0..1 handbrake-drift state
    void setPosition(const core::Vec3& position) {
        pos3_ += position - state_.position;
        state_.position = position;
    }
    // Removes velocity into a wall (outward unit normal, x/y), with a
    // small restitution bounce and tangential scrub.
    void applyWallImpact(const core::Vec2& outwardNormal);

   private:
    struct Probe {
        bool loaded = false;
        float height = 0;
        core::Vec3 normal{0, 0, 1};
        float latGrip = 1, drvGrip = 1, rolling = 1, groundFriction = 1, muTotal = 1;
        float load = 0;
    };
    struct TireContext {
        std::array<core::Vec3, 4> pointVel{};  // world velocity at each mount
        std::array<core::Vec3, 4> wheelFwd{};  // steered wheel forward axes (world)
        std::array<core::Vec3, 4> wheelLat{};  // steered wheel lateral axes (world)
        std::array<Probe, 4> probes;
        float steerL = 0, steerR = 0;
        std::array<float, 4> driveTorque{};
        float gripBoost = 1, tractionBoost = 1, maxSlipSpeed = 1;
        float bodySpeed = 0, fwdSpeed = 0, latSpeedBody = 0;
        float brake = 0, ebrake = 0;
        float yawLimit = 1.0f;
        float yawRate = 0.0f;
        float yawTimer = 0.0f;
        std::array<float, 4> wheelGrip{1, 1, 1,
                                       1};  // per-wheel grip scales (torque-split feedback)
        bool handbrake = false;
        float steerIn = 0;
    };
    struct TireResult {
        std::array<core::Vec3, 4> forces{};  // world tire forces per wheel
    };
    TireResult computeTireForces(float dt, const TireContext& ctx);
    // Fills probes[i].load and returns per-wheel suspension force vectors
    // (world, along body up) for loaded wheels.
    std::array<core::Vec3, 4> computeSuspensionLoads(float dt, std::array<Probe, 4>& probes,
                                                     const std::array<core::Vec3, 4>& mountWorld,
                                                     const core::Vec3& up, float& maxDropOut);
    void stepRigidBody(float dt, const core::Vec3& forceWorld, const core::Vec3& torqueWorld);
    void computeDerived();
    float torqueFtLb(float rpm) const;
    float curveLookup(const std::vector<float>& points, float x, float lo, float hi) const;
    void shiftTo(int newGear);

    VehicleState state_{};
    VehicleParams params_{};
    // 6-DOF rigid-body state (authoritative; VehicleState fields are
    // derived from it each step for rendering/compat).
    std::array<float, 4> quat_{0, 0, 0, 1};  // x,y,z,w; body->world
    core::Vec3 angVel_{};                    // body-frame angular velocity
    core::Vec3 vel3_{};                      // world linear velocity
    core::Vec3 pos3_{};                      // world CG position
    core::Vec3 inertia_{1, 1, 1};            // body-frame principal moments
    float cgHeight_ = 0.4f;                  // CG height above ground at rest
    int prevGroundedCount_ = 0;
    std::array<float, 2> wheelRadius_{0.33f, 0.33f};
    std::array<float, 4> armF_{};  // forward offset of wheels FL, FR, RL, RR
    std::array<float, 4> armR_{};  // right offset of wheels
    float cgF_ = 0.0f;
    float yawInertia_ = 2000.0f;
    std::vector<float> shiftUp_;
    std::vector<float> shiftDown_;
    float peakTorqueRpm_ = 4000.0f;
    float omega_ = 0.0f;
    float omegaTrans_ = 0.0f;
    float rpmDisplay_ = 900.0f;
    int clutchState_ = 0;  // 0 engaged, 1 engaging, 2 disengaged
    float clutchTimer_ = 0.0f;
    float clutchEngageTime_ = 0.25f;
    float shiftTimer_ = 0.0f;
    float accelLongPrev_ = 0.0f;
    float accelLatPrev_ = 0.0f;
    float transAccelSmooth_ = 0.0f;
    float steerRaw_ = 0.0f;
    float steerStateDeg_ = 0.0f;
    float prevShapedSteer_ = 0.0f;
    float steerTimeAccum_ = 0.0f;
    float launchTimer_ = 0.0f;
    float airTimer_ = 0.0f;
    float hangHeight_ = 0.0f;
    struct MovingAverage {
        static constexpr int kCap = 60;
        float window = 0.55f;
        std::array<float, kCap> values{};
        std::array<float, kCap> times{};
        std::array<bool, kCap> valid{};
        int writeIdx = 0, head = 0, count = 0;
        float sum = 0.0f;
        void reset(float w) {
            window = w;
            values = {};
            times = {};
            valid = {};
            writeIdx = head = count = 0;
            sum = 0.0f;
        }
        void push(float v, float t) {
            int slot = writeIdx;
            if (valid[slot])
                sum -= values[slot];
            else
                ++count;
            values[slot] = v;
            times[slot] = t;
            valid[slot] = true;
            sum += v;
            while (count > 0 && window < t - times[head]) {
                if (valid[head]) {
                    sum -= values[head];
                    values[head] = 0.0f;
                    times[head] = 0.0f;
                    valid[head] = false;
                    --count;
                }
                head = (head + 1) % kCap;
                if (head == writeIdx) break;
            }
            writeIdx = (writeIdx + 1) % kCap;
        }
        float average() const { return count > 0 ? sum / static_cast<float>(count) : 0.0f; }
    };
    MovingAverage maSteer_, maDeriv_;
    float driftValue_ = 0.0f;
    float yawAssistTimer_ = 0.0f;
    int yawAssistState_ = 0;
    std::array<float, 2> splitSmooth_{0.5f, 0.5f};
    // Suspension derived values (per axle) and per-wheel state (FL FR RL RR).
    std::array<float, 2> springK_{};
    std::array<float, 2> springProg_{};
    std::array<float, 2> suspC0_{};  // static compression per wheel, metres
    std::array<float, 2> damperBump_{};
    std::array<float, 2> damperExt_{};
    std::array<float, 2> shockValve_{};  // m/s
    std::array<float, 2> swayK_{};
    float blowoutForce_ = 0.0f;
    float planeGradX_ = 0.0f;  // lagged ground gradient, world frame (dz per metre)
    float planeGradY_ = 0.0f;
    float planeSlopeF_ = 0.0f;  // plane slope along body forward, derived per step
    float planeSlopeR_ = 0.0f;  // plane slope along body right, derived per step
    std::array<float, 4> comp_{};
    std::array<float, 4> compPrev_{};
    std::array<bool, 4> compPrevValid_{};
    std::array<float, 4> wheelLoad_{};
    std::array<float, 4> wheelAv_{};
    std::array<float, 4> traction_{1, 1, 1, 1};
    std::array<float, 4> slip_{};
    std::array<float, 4> roadSpeed_{};
    std::array<float, 4> fwdAccSmooth_{};
    std::array<float, 4> angAcc_{};
    std::array<float, 4> lastTorque_{};
    std::array<bool, 4> locked_{};
    std::array<int, 4> avSign_{};
};

}  // namespace nfsmw::game
