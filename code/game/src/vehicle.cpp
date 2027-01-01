// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <array>
#include <cmath>
#include <game/vehicle.hpp>

namespace nfsmw::game {
namespace {

constexpr float kInch = 0.0254f;
constexpr float kFtLb = 1.3558f;
constexpr float kRadPerRpm = 0.10471976f;  // 2pi/60

float ramp01(float x, float lo, float hi) {
    if (hi <= lo) return x >= hi ? 1.0f : 0.0f;
    return std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
}

float lerpF(float a, float b, float t) { return a + (b - a) * t; }

// Evenly spaced table over [lo, hi], clamped at the ends.
float tableLookup(const float* values, int count, float x, float lo, float hi) {
    if (count <= 0) return 0.0f;
    if (count == 1 || hi <= lo) return values[0];
    float pos = (x - lo) / (hi - lo) * static_cast<float>(count - 1);
    pos = std::clamp(pos, 0.0f, static_cast<float>(count - 1));
    int i = static_cast<int>(std::floor(pos));
    float t = pos - static_cast<float>(i);
    return lerpF(values[i], values[std::min(i + 1, count - 1)], t);
}

// Body basis vectors (fwd, left, up) in world from quaternion (x,y,z,w).
std::array<core::Vec3, 3> quatBasis(const std::array<float, 4>& q) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    core::Vec3 bx{1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + z * w), 2.0f * (x * z - y * w)};
    core::Vec3 by{2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w)};
    core::Vec3 bz{2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y)};
    return {bx, by, bz};
}

std::array<float, 2> calcSplit(float bias, float factor, float w0, float w1, bool has0, bool has1) {
    if (!has0 || !has1 || factor <= 0.0f) return {bias, 1.0f - bias};
    float a0 = w0 * (1.0f - bias), a1 = w1 * bias;
    float s = std::abs(a0 + a1);
    if (s < 1e-6f) return {bias, 1.0f - bias};
    return {std::clamp((1.0f - factor) * bias + factor * std::abs(a1) / s, 0.0f, 1.0f),
            std::clamp((1.0f - factor) * (1.0f - bias) + factor * std::abs(a0) / s, 0.0f, 1.0f)};
}

}  // namespace

void ArcadeVehicle::update(float dt, const VehicleInput& input, const GroundFn& groundAt) {
    if (dt <= 0.0f) return;
    if (shiftUp_.empty()) computeDerived();
    // Rigid-body basis and synced planar state for the legacy 2D paths
    // (steering tables, drivetrain) below.
    auto basis = quatBasis(quat_);
    core::Vec3 fwd3 = basis[0], left3 = basis[1], up3 = basis[2];
    state_.velocity = {vel3_.x, vel3_.y};
    state_.yaw = std::atan2(fwd3.y, fwd3.x);
    const float cy = std::cos(state_.yaw), sy = std::sin(state_.yaw);
    const core::Vec2 fwd{cy, sy};
    core::Vec3 omegaWorld = fwd3 * angVel_.x + left3 * angVel_.y + up3 * angVel_.z;
    // Wheel mounts in world space (CG-relative body frame: x fwd, y left).
    std::array<core::Vec3, 4> mountLocal{};
    std::array<core::Vec3, 4> mountWorld{};
    for (int i = 0; i < 4; ++i) {
        int axle = i < 2 ? 0 : 1;
        mountLocal[i] = {armF_[i] - cgF_, -armR_[i], -(cgHeight_ - wheelRadius_[axle])};
        mountWorld[i] =
            pos3_ + fwd3 * mountLocal[i].x + left3 * mountLocal[i].y + up3 * mountLocal[i].z;
    }
    // Ground probes at the mounts; contact gate on alignment + compression
    // window along body up (binary suspension step).
    std::array<Probe, 4> probes;
    int groundedCount = 0;
    core::Vec3 groundNormalSum{};
    core::Vec3 groundPtSum{};
    int groundHitCount = 0;
    for (int i = 0; i < 4; ++i) {
        int axle = i < 2 ? 0 : 1;
        auto g = groundAt(mountWorld[i].x, mountWorld[i].y, mountWorld[i].z + 0.75f);
        if (!g) continue;
        groundNormalSum += g->normal;
        groundPtSum += core::Vec3{mountWorld[i].x, mountWorld[i].y, g->height};
        ++groundHitCount;
        float alignDot = core::dot(up3, g->normal);
        if (alignDot <= 0.2f) continue;
        core::Vec3 groundPt{mountWorld[i].x, mountWorld[i].y, g->height};
        float dist = core::dot(mountWorld[i] - groundPt, up3);
        float travelM = params_.travel[axle] * kInch;
        float cRaw = suspC0_[axle] + wheelRadius_[axle] - dist;
        if (cRaw <= -0.45f || cRaw > suspC0_[axle] + travelM + 0.75f) continue;
        probes[i] = {true,
                     g->height,
                     g->normal,
                     g->lateralGrip,
                     g->driveGrip,
                     g->rollingResistance,
                     g->groundFriction,
                     g->muTotal,
                     0};
        ++groundedCount;
    }
    // Landing: halve pitch/roll rates on first contact after airborne.
    if (prevGroundedCount_ == 0 && groundedCount > 0) {
        angVel_.x *= 0.5f;
        angVel_.y *= 0.5f;
    }
    state_.wheelsOnGround = groundedCount;
    float fwdSpeed = core::dot(vel3_, fwd3);
    float latSpeedBody = core::dot(vel3_, left3);
    float bodySpeed = std::sqrt(vel3_.x * vel3_.x + vel3_.y * vel3_.y);

    // Speed-dependent grip boost for the tire forces, with downforce.
    static constexpr float kMphPerMs = 2.23694f;
    static constexpr float kGripTable[10] = {0.833f, 0.958f, 1.008f,  1.0167f, 1.033f,
                                             1.033f, 1.033f, 1.0167f, 1.0f,    1.0f};
    float rSpeed = ramp01(bodySpeed, 0.0f, 38.0f);
    float gripBoost = tableLookup(kGripTable, 10, rSpeed, 0.0f, 1.0f) * 1.2f;
    float downforce = 0.0f;
    if (bodySpeed > 1e-4f) {
        core::Vec2 moveDir{state_.velocity.x / bodySpeed, state_.velocity.y / bodySpeed};
        float forwardness =
            std::max(0.4f, std::sqrt(std::max(moveDir.x * fwd.x + moveDir.y * fwd.y, 0.0f)));
        float speedMphNow = bodySpeed * kMphPerMs;
        downforce = forwardness * params_.aeroCoefficient * speedMphNow * speedMphNow;
        if (groundedCount == 0) downforce *= 0.8f;
    }
    // Steering (binary 0x69e820/0x68e9e0/0x68ec70): shaped input feeds
    // two moving averages; rate limit from MA derivative; range from
    // signed m/s tables (domain 0..160 m/s via idx=v*0.05625).
    static constexpr float kRange[10] = {40, 20, 10, 5.5f, 4.5f, 3.25f, 2.9f, 2.9f, 2.9f, 2.9f};
    static constexpr float kSpeedCoef[10] = {1, 1, 1, 0.56f, 0.5f, 0.35f, 0.3f, 0.3f, 0.3f};
    static constexpr float kRangeCoef[6] = {1, 1, 1.1f, 1.2f, 1.25f, 1.35f};
    static constexpr float kRateA[6] = {1, 1.05f, 1.1f, 1.2f, 1.3f, 1.4f};
    static constexpr float kDerivTable[6] = {1, 1.05f, 1.1f, 1.5f, 2.2f, 3.1f};
    static constexpr float kShape[21] = {
        -1,     -0.712f, -0.453f, -0.303f, -0.216f, -0.148f, -0.116f, -0.08f, -0.061f, -0.034f, 0,
        0.034f, 0.061f,  0.08f,   0.116f,  0.148f,  0.216f,  0.303f,  0.453f, 0.712f,  1};
    float throttleIn = std::clamp(input.throttle, 0.0f, 1.0f);
    float brakeIn = std::clamp(input.brake, 0.0f, 1.0f);
    float ebrakeIn = input.handbrake ? 1.0f : 0.0f;
    float pedalCouple =
        std::clamp(1.0f - (throttleIn + 1.0f - (brakeIn + ebrakeIn) * 0.5f) * 0.5f, 0.0f, 1.0f);
    steerTimeAccum_ += dt;
    float rawIn = std::clamp(input.steer, -1.0f, 1.0f);
    steerRaw_ = rawIn;
    float steerIn = rawIn;
    float shapedIn = tableLookup(kShape, 21, rawIn, -1.0f, 1.0f);
    float derivArg = dt > 0.0f ? std::abs(rawIn - prevShapedSteer_) / dt : 0.0f;
    maDeriv_.push(tableLookup(kDerivTable, 6, derivArg, 0.0f, 10.0f), steerTimeAccum_);
    float maSteerAvg = maSteer_.average();
    float rateDegPerSec = tableLookup(kRateA, 6, std::abs(maSteerAvg), 0.0f, 1.0f) *
                          tableLookup(kSpeedCoef, 10, fwdSpeed, 0.0f, 160.0f) * 180.0f *
                          maDeriv_.average();
    float rangeDeg =
        tableLookup(kRange, 10, fwdSpeed, 0.0f, 160.0f) *
        (1.0f + 1.45f * pedalCouple * tableLookup(kSpeedCoef, 10, fwdSpeed, 0.0f, 160.0f)) *
        tableLookup(kRangeCoef, 6, std::abs(maSteerAvg), 0.0f, 1.0f);
    // Launch blend: range reduced early, fading with timer and speed.
    if (launchTimer_ > 0.0f) {
        float t01 = std::clamp(1.0f - launchTimer_, 0.0f, 1.0f);
        float wgt = 1.0f - t01 * t01 * (3.0f - 2.0f * t01);
        float f = 1.0f - std::clamp(fwdSpeed * 0.0188f, 0.0f, 1.0f);
        rangeDeg *= (1.0f - wgt) + wgt * f;
        launchTimer_ = std::max(launchTimer_ - dt, 0.0f);
    }
    // Front-slip limiter: once a front tire is saturated (slip beyond
    // ~8deg), cap the allowed steer range by the other front wheel's
    // slip magnitude (+margin), so demanded yaw stays within what the
    // axle can deliver (binary 0x68e9e0).
    if (std::abs(steerIn) > 0.01f) {
        auto frontSlipDeg = [&](int i) {
            core::Vec3 r = mountWorld[i] - pos3_;
            core::Vec3 pv = vel3_ + core::cross(omegaWorld, r);
            float fv = core::dot(pv, fwd3);
            float lv = core::dot(pv, left3);
            return std::abs(std::atan2(lv, std::abs(fv))) * 57.29578f;
        };
        float slipL = frontSlipDeg(0), slipR = frontSlipDeg(1);
        float slipMax = std::max(slipL, slipR);
        if (slipMax > 8.0f) {
            float other = slipL > slipR ? slipR : slipL;
            rangeDeg = std::min(rangeDeg, other + 2.0f);
        }
    }
    float targetDeg = std::clamp(rangeDeg * params_.steeringFactor * rawIn, -45.0f, 45.0f);
    while (steerStateDeg_ >= 180.0f) steerStateDeg_ -= 360.0f;
    while (steerStateDeg_ < -180.0f) steerStateDeg_ += 360.0f;
    float stepDeg = rateDegPerSec * params_.steeringFactor * dt;
    steerStateDeg_ += std::clamp(targetDeg - steerStateDeg_, -stepDeg, stepDeg);
    // Counter-steer assist: blend state toward rawIn*60deg by drift state.
    if (driftValue_ > 0.0f) steerStateDeg_ += (rawIn * 60.0f - steerStateDeg_) * driftValue_;
    prevShapedSteer_ = shapedIn;
    maSteer_.push(shapedIn, steerTimeAccum_);
    float steerRadTarget = steerStateDeg_ * 0.01745329f;
    float inside = std::abs(steerRadTarget);
    float outside =
        params_.wheelBase * inside / (params_.trackWidth[0] * inside + params_.wheelBase);
    float steerL = steerRadTarget >= 0 ? inside : -outside;
    float steerR = steerRadTarget >= 0 ? outside : -inside;
    state_.steerAngleRad = (steerL + steerR) * 0.5f;
    state_.steerLeftRad = steerL;
    state_.steerRightRad = steerR;

    // Automatic reverse engagement at standstill.
    if (shiftTimer_ <= 0.0f) {
        if (state_.gear == 0 && throttleIn > 0.1f && brakeIn < 0.1f)
            shiftTo(2);
        else if (state_.gear != 0 && brakeIn > 0.1f && throttleIn < 0.1f && fwdSpeed < 1.0f)
            shiftTo(0);
    }
    bool inReverse = state_.gear == 0;
    float throttle = inReverse ? brakeIn : throttleIn;
    float brake = inReverse ? 0.0f : brakeIn;
    float ebrake = input.handbrake ? 1.0f : 0.0f;

    // Speed-dependent grip scales.
    static constexpr float kTractionTable[10] = {0.909f, 1.045f, 1.09f, 1.09f,  1.09f,
                                                 1.09f,  1.09f,  1.09f, 1.045f, 1.0f};
    float tractionBoost =
        inReverse ? 2.0f : tableLookup(kTractionTable, 10, rSpeed, 0.0f, 1.0f) * 1.1f;
    float maxSlipSpeed = 0.5f + ramp01(bodySpeed, 10.0f, 71.0f);
    float yawLimit =
        params_.yawControl.empty()
            ? 1.0f
            : tableLookup(params_.yawControl.data(), static_cast<int>(params_.yawControl.size()),
                          rSpeed, 0.0f, 1.0f);

    float maxDrop = 0.0f;
    std::array<core::Vec3, 4> suspForces =
        computeSuspensionLoads(dt, probes, mountWorld, up3, maxDrop);

    // Engine and drivetrain tick (reads previous-step wheel speeds).
    int gear = state_.gear;
    int topGear = static_cast<int>(params_.gearRatios.size()) - 1;
    float minW = params_.idleRpm * kRadPerRpm;
    float maxW = params_.redLineRpm * kRadPerRpm;
    float dirSign = gear == 0 ? -1.0f : 1.0f;
    float ratioBase =
        (gear >= 0 && gear <= topGear) ? params_.gearRatios[gear] * params_.finalGear : 0.0f;
    float ratio = ratioBase * dirSign;
    float rpmNow = omega_ / kRadPerRpm;
    bool shifting = shiftTimer_ > 0.0f;
    if (shiftTimer_ > 0.0f) shiftTimer_ -= dt;
    if (clutchState_ == 1) {
        clutchTimer_ -= dt;
        if (clutchTimer_ <= 0.0f) clutchState_ = 0;
    }
    float clutchFactor =
        clutchState_ == 0 ? 1.0f
        : clutchState_ == 2
            ? 0.25f
            : 1.0f -
                  0.75f * std::clamp(clutchTimer_ / std::max(clutchEngageTime_, 1e-4f), 0.0f, 1.0f);
    auto engage = [&](float t) {
        if (clutchState_ != 2) return;
        if (t <= 0.0f) {
            clutchState_ = 0;
        } else {
            clutchState_ = 1;
            clutchTimer_ = t;
            clutchEngageTime_ = t;
        }
    };
    auto disengage = [&]() {
        if (clutchState_ == 0) clutchState_ = 2;
    };
    if (gear == 1)
        disengage();
    else if (gear == 2 || gear == 0) {
        float thresh = params_.idleRpm + (gear == 0 ? 2400.0f : 800.0f);
        if (rpmNow > thresh || throttle >= 0.1f)
            engage(0.05f);
        else
            disengage();
    } else {
        engage(0.25f);
    }
    if (params_.torqueConverter > 0.0f) {
        float conv = params_.torqueConverter * throttle *
                     (1.0f - ramp01(rpmNow, params_.idleRpm, peakTorqueRpm_));
        if (shifting) conv *= clutchFactor;
        ratio *= 1.0f + conv;
    }
    float drivenMean = 0.0f;
    {
        float wF = (wheelAv_[0] + wheelAv_[1]) * 0.5f;
        float wR = (wheelAv_[2] + wheelAv_[3]) * 0.5f;
        drivenMean = wF * params_.torqueSplit + wR * (1.0f - params_.torqueSplit);
    }
    float engineTorque = torqueFtLb(rpmNow) * kFtLb;
    float brakingT = 0.0f;
    if (!params_.engineBraking.empty()) {
        float load = params_.engineBraking.size() > 1
                         ? curveLookup(params_.engineBraking,
                                       std::clamp(rpmNow, params_.idleRpm, params_.redLineRpm),
                                       params_.idleRpm, params_.maxRpm)
                         : params_.engineBraking[0];
        brakingT = -engineTorque * std::clamp(load, 0.0f, 1.0f);
    }
    if (gear != 1 && clutchState_ == 0 && brakingT * drivenMean * dirSign > 0.0f)
        brakingT = -brakingT;
    float totalT = engineTorque * throttle + brakingT * (1.0f - throttle);
    float wheelsRatio = std::max(0.25f, static_cast<float>(groundedCount) * 0.25f);
    float omegaTransOld = omegaTrans_;
    // Transmission-side engine speed implied by the driven wheels.
    if (gear != 1) omegaTrans_ = ratio * drivenMean;
    float transAccelRaw = dt > 0 ? (omegaTrans_ - omegaTransOld) / dt : 0.0f;
    transAccelSmooth_ += (transAccelRaw - transAccelSmooth_) * (1.0f - std::exp(-dt / 0.05f));
    float transAccel = transAccelSmooth_;
    float inertia = (params_.flywheelMass * 0.025f + 0.25f) * (gear == 1 ? 0.35f : 1.0f);
    float driveT = totalT, roadT = 0.0f;
    if (clutchState_ == 0) {
        roadT = -totalT * wheelsRatio;
        float ae = (totalT + roadT) / inertia;
        float response = 1.0f / inertia;
        if (params_.torqueSplit > 0.0f)
            response += params_.torqueSplit * 0.1f * ratio * ratio * 0.5f;
        if (params_.torqueSplit < 1.0f)
            response += (1.0f - params_.torqueSplit) * 0.1f * ratio * ratio * 0.5f;
        float rLimit = 0.75f * std::abs(totalT);
        float r = std::clamp((ae - transAccel) / response, -rLimit, rLimit);
        driveT += std::min(r, 0.0f);
        roadT -= r * wheelsRatio;
    } else if (clutchState_ == 1) {
        float d = std::clamp(omega_ - omegaTrans_, -300.0f, 300.0f);
        float clutchT = d * 20.0f * clutchFactor;
        driveT += clutchT;
        roadT -= clutchT * wheelsRatio;
    } else {
        driveT = totalT * 0.25f;
        roadT = 0.0f;
    }
    float drivenSlip = drivenMean * (wheelRadius_[0] + wheelRadius_[1]) * 0.5f - fwdSpeed;
    float alpha = (totalT + roadT) / inertia;
    omega_ = std::clamp(omega_ + alpha * dt, minW, maxW);
    if (omegaTrans_ > maxW && ratio != 0.0f) {
        if (driveT * ratio > 0.0f) driveT = 0.0f;
        omegaTrans_ = maxW;
    }
    // Engaged clutch: the engine is rigidly geared to the driven
    // wheels, so pull omega strongly to the wheel-implied speed
    // instead of letting the torque-balance integration drift away.
    if (clutchState_ == 0 && gear != 1 && ratio != 0.0f && groundedCount > 0) {
        // Clutch as approach-rate limiter (binary 0x6a3480): omega moves
        // toward the wheel-implied target by at most |netT|/inertia*dt
        // per step rising, x4 falling, snapping within one step.
        float target = std::clamp(omegaTrans_, minW, maxW);
        float baseStep = std::abs(totalT) / std::max(inertia, 1e-6f) * dt;
        float delta = target - omega_;
        float lim = delta > 0.0f ? baseStep : baseStep * 4.0f;
        omega_ += std::clamp(delta, -lim, lim);
    }
    float efficiency = (gear >= 0 && gear < static_cast<int>(params_.gearEfficiency.size()))
                           ? params_.gearEfficiency[gear]
                           : 1.0f;
    float driveTorqueWheels = efficiency * driveT * ratio;
    rpmNow = omega_ / kRadPerRpm;
    state_.rpm = rpmNow;
    float maxDecel =
        -((shifting || clutchState_ == 2 || gear == 1) ? 15.0f : 2.5f) * 1000.0f / inertia;
    float disp = rpmNow;
    if (dt > 0 && (disp - rpmDisplay_) / dt < maxDecel)
        disp = std::max(rpmDisplay_ + maxDecel * dt, disp);
    rpmDisplay_ = 0.55f * disp + 0.45f * rpmDisplay_;
    // Automatic shifting.
    if (shiftTimer_ <= 0.0f && gear != 1 && gear != 0 && clutchState_ == 0 && !shifting) {
        float rpmTrans = omegaTrans_ / kRadPerRpm;
        if (gear >= 2 && gear < topGear) {
            float up = shiftUp_[gear];
            float down = shiftDown_[gear];
            if (gear > 2 && gear >= 1 && params_.gearRatios[gear - 1] > 0.0f) {
                float lowerUp =
                    shiftUp_[gear - 1] * params_.gearRatios[gear] / params_.gearRatios[gear - 1] -
                    200.0f;
                float coast = lerpF(params_.idleRpm, down, 0.65f);
                down = std::min(lerpF(coast, down, throttle), lowerUp);
            }
            if (rpmTrans >= up && groundedCount == 4 && std::abs(drivenSlip) < 4.0f)
                shiftTo(gear + 1);
            else if (gear > 2 && rpmTrans <= down)
                shiftTo(gear - 1);
        }
    }

    // Drive torque split across axles and wheels.
    std::array<float, 4> wheelDriveTorque{};
    std::array<float, 4> ctxWheelGrip{1, 1, 1, 1};
    {
        float frontShare = params_.torqueSplit, rearShare = 1.0f - params_.torqueSplit;
        if (params_.differential[2] > 0.0f) {
            auto split =
                calcSplit(params_.torqueSplit, params_.differential[2], wheelAv_[0] + wheelAv_[1],
                          wheelAv_[2] + wheelAv_[3], probes[0].loaded || probes[1].loaded,
                          probes[2].loaded || probes[3].loaded);
            frontShare = split[0];
            rearShare = split[1];
        }
        float axleShares[2] = {frontShare, rearShare};
        for (int a = 0; a < 2; ++a) {
            float axleTorque = driveTorqueWheels * axleShares[a];
            if (std::abs(axleTorque) < 1e-9f) continue;
            auto split =
                calcSplit(0.5f, params_.differential[a], wheelAv_[a * 2], wheelAv_[a * 2 + 1],
                          probes[a * 2].loaded, probes[a * 2 + 1].loaded);
            // Left/right slip feedback (binary 0x68f0d0): gain from
            // weighted slip/lateral terms, applied as torque factors
            // (1-g / 1-0.5g) and a grip factor (1+g) on the other wheel.
            {
                auto wheelLatVel = [&](int wi) {
                    float steerI = wi < 2 ? (wi == 0 ? steerL : steerR) : 0.0f;
                    core::Vec3 r = mountWorld[wi] - pos3_;
                    core::Vec3 pv = vel3_ + core::cross(omegaWorld, r);
                    core::Vec3 wLat = fwd3 * (-std::sin(steerI)) + left3 * std::cos(steerI);
                    return core::dot(pv, wLat);
                };
                float share = axleShares[a];
                float slipW = (slip_[a * 2] + slip_[a * 2 + 1]) * share * 0.5f;
                float latW =
                    (wheelLatVel(a * 2) + wheelLatVel(a * 2 + 1)) * share * 0.5f - fwdSpeed;
                float gain = 0.0f;
                if (latW * steerIn > 0.0f && slipW * axleTorque > 0.0f) {
                    float adj = slipW - latSpeedBody;
                    float f11 = std::clamp(adj, 0.0f, 1.0f);
                    if (f11 > 0.0f) {
                        float g = std::atan2(std::abs(latW), std::abs(adj)) * 57.29578f;
                        g = std::clamp(g, 1.0f, 16.0f) * std::abs(steerIn);
                        gain = std::clamp(g, 0.0f, 1.0f) * f11;
                    }
                }
                float torqueFactorL = 1.0f, torqueFactorR = 1.0f;
                if (gain > 0.0f) {
                    if (latW <= 0.0f) {
                        torqueFactorL = 1.0f - gain;
                        torqueFactorR = 1.0f - 0.5f * gain;
                        ctxWheelGrip[a * 2 + 1] = std::clamp(1.0f + gain, 1.0f, 2.0f);
                    } else {
                        torqueFactorR = 1.0f - gain;
                        torqueFactorL = 1.0f - 0.5f * gain;
                        ctxWheelGrip[a * 2] = std::clamp(1.0f + gain, 1.0f, 2.0f);
                    }
                }
                split[0] *= torqueFactorL;
                split[1] *= torqueFactorR;
            }
            for (int sIdx = 0; sIdx < 2; ++sIdx) {
                int i = a * 2 + sIdx;
                if (probes[i].loaded) wheelDriveTorque[i] = axleTorque * split[sIdx];
            }
        }
    }

    // Yaw-assist state machine (binary 0x6a9760): timer ramps +8/s in
    // states 1/2, -2/s in states 0/3; slip in turns for gates.
    float bodySlipRad = fwdSpeed > 1.0f ? std::atan2(latSpeedBody, fwdSpeed) : 0.0f;
    {
        float slipTurns = bodySlipRad * 0.15915494f;
        float rate = (yawAssistState_ == 0 || yawAssistState_ == 3) ? -2.0f : 8.0f;
        yawAssistTimer_ += rate * dt;
        if (yawAssistTimer_ >= 1.0f) {
            yawAssistState_ = 2;
            yawAssistTimer_ = 1.0f;
        } else if (yawAssistTimer_ < 0.0f) {
            yawAssistState_ = 0;
            yawAssistTimer_ = 0.0f;
        }
        if (yawAssistState_ < 2) {
            if (!(bodySpeed <= 13.41f || (ebrake <= 0.5f && std::abs(slipTurns) <= 0.0333333f)))
                yawAssistState_ = 1;
        } else {
            bool condA = state_.yawVelocity * bodySlipRad < 0.0f && std::abs(bodySlipRad) < 0.25f &&
                         bodySpeed > 13.41f && std::abs(slipTurns) > 0.0333333f;
            bool condB = steerIn * slipTurns * throttle > 0.0333333f && bodySpeed > 13.41f;
            if (condA || condB)
                yawAssistState_ = 2;
            else if (std::abs(slipTurns) * throttle <= 0.0333333f)
                yawAssistState_ = 3;
            else
                yawAssistState_ = 1;
        }
    }

    TireContext ctx;
    for (int i = 0; i < 4; ++i) {
        float steerI = i < 2 ? (i == 0 ? steerL : steerR) : 0.0f;
        core::Vec3 r = mountWorld[i] - pos3_;
        ctx.pointVel[i] = vel3_ + core::cross(omegaWorld, r);
        ctx.wheelFwd[i] = fwd3 * std::cos(steerI) + left3 * std::sin(steerI);
        ctx.wheelLat[i] = fwd3 * (-std::sin(steerI)) + left3 * std::cos(steerI);
    }
    ctx.probes = probes;
    ctx.steerL = steerL;
    ctx.steerR = steerR;
    ctx.driveTorque = wheelDriveTorque;
    ctx.gripBoost = gripBoost;
    ctx.tractionBoost = tractionBoost;
    ctx.maxSlipSpeed = maxSlipSpeed;
    ctx.bodySpeed = bodySpeed;
    ctx.fwdSpeed = fwdSpeed;
    ctx.latSpeedBody = latSpeedBody;
    ctx.brake = brake;
    ctx.ebrake = ebrake;
    ctx.yawLimit = yawLimit;
    ctx.yawRate = state_.yawVelocity;
    ctx.yawTimer = yawAssistTimer_;
    ctx.wheelGrip = ctxWheelGrip;
    ctx.handbrake = input.handbrake;
    ctx.steerIn = steerIn;
    TireResult tireResult = computeTireForces(dt, ctx);
    state_.wheelSpeed = wheelAv_;

    // Accumulate world forces/torques about the CG: gravity, aero drag
    // and downforce at CG, suspension + tire patch forces at mounts.
    core::Vec3 forceW{0, 0, params_.massKg * params_.gravity};
    core::Vec3 torqueW{};
    for (int i = 0; i < 4; ++i) {
        core::Vec3 rMount = mountWorld[i] - pos3_;
        forceW += suspForces[i];
        torqueW += core::cross(rMount, suspForces[i]);
    }
    for (int i = 0; i < 4; ++i) {
        core::Vec3 contact{mountWorld[i].x, mountWorld[i].y,
                           probes[i].loaded ? probes[i].height : mountWorld[i].z};
        core::Vec3 rContact = contact - pos3_;
        forceW += tireResult.forces[i];
        torqueW += core::cross(rContact, tireResult.forces[i]);
    }
    float dragCoef = bodySpeed * params_.dragCoefficient * (2.0f - throttle);
    core::Vec3 dragForce = vel3_ * (-dragCoef);
    forceW += dragForce;
    // Aero pitch moment: drag acts at a point offset along body up by
    // (1-throttle)*(-0.1) when grounded (binary 0x68d8e0).
    if (groundedCount >= 2) {
        core::Vec3 dragOffset = up3 * ((1.0f - throttle) * -0.1f);
        torqueW += core::cross(dragOffset, dragForce);
    }
    forceW += up3 * (-downforce);

    // Counter-yaw impulse (binary 0x6a9760 action): angular impulse
    // proportional to -4 * timer * |slipRad| * yawRate about body up,
    // applied while yaw and slip disagree with >1 wheel grounded.
    if (yawAssistTimer_ >= 0.0f && state_.yawVelocity * bodySlipRad < 0.0f && groundedCount > 1) {
        torqueW += up3 * (-4.0f * yawAssistTimer_ * std::abs(bodySlipRad) * state_.yawVelocity *
                          inertia_.z);
    }

    // Attitude stabiliser (binary 0x6a8f40): airborne downward force,
    // LAB angular damping (grounded<2), airborne levelling torques.
    {
        core::Vec3 nWorld = up3;
        float heightAbove = 0.0f;
        if (groundHitCount > 0) {
            float nl = std::sqrt(core::dot(groundNormalSum, groundNormalSum));
            if (nl > 1e-6f) {
                nWorld = groundNormalSum * (1.0f / nl);
                core::Vec3 avgGroundPt = groundPtSum * (1.0f / static_cast<float>(groundHitCount));
                heightAbove = core::dot(pos3_ - avgGroundPt, nWorld);
            }
        }
        float velBodyUp = core::dot(vel3_, up3);
        float velAlongN = core::dot(vel3_, nWorld);
        if (groundedCount == 0) {
            airTimer_ += dt;
            hangHeight_ = std::max(hangHeight_, heightAbove);
            float gain = 3.0f;
            if (airTimer_ > 1.0f && velAlongN > 0.96f && hangHeight_ > 2.0f && velBodyUp < 0.0f &&
                heightAbove < 6.0f) {
                float hf = std::clamp(heightAbove / 6.0f, 0.0f, 1.0f);
                gain = 3.0f + std::clamp(bodySpeed / 20.0f, 0.0f, 1.0f) * (1.0f - hf) * 10.0f;
            }
            forceW.z -= gain * params_.massKg;
        } else {
            airTimer_ = 0.0f;
            hangHeight_ = 0.0f;
        }
        if (groundedCount < 2 && velBodyUp > 0.8f) {
            float wmag = std::sqrt(core::dot(angVel_, angVel_));
            float curve = wmag < 0.4f ? wmag * 0.375f
                                      : (wmag < 2.0f ? 0.15f + (wmag - 0.4f) * 3.03125f : 5.0f);
            float w = curve * std::clamp(bodySpeed, 0.0f, 5.0f);
            torqueW += fwd3 * (-w * angVel_.x) + left3 * (-w * angVel_.y);
        }
        if (groundedCount == 0 && core::dot(nWorld, up3) > 0.9f && velBodyUp > 0.1f &&
            velAlongN > 0.8f && heightAbove > 0.0f) {
            float spd5 = std::clamp(bodySpeed, 0.0f, 5.0f);
            float hFactor = 1.0f - std::clamp(heightAbove / 15.0f, 0.0f, 1.0f);
            auto tryAxis = [&](const core::Vec3& axisIn, const core::Vec3& refAxis, float gain) {
                float len = std::sqrt(core::dot(axisIn, axisIn));
                if (len < 1e-6f) return;
                core::Vec3 ax = axisIn * (1.0f / len);
                float d = core::dot(ax, refAxis);
                if (d >= 0.99f) return;
                core::Vec3 tdir = core::cross(ax, refAxis);
                float tl = std::sqrt(core::dot(tdir, tdir));
                if (tl < 1e-6f) return;
                torqueW +=
                    tdir * (1.0f / tl) * ((d - 1.0f) * params_.massKg * spd5 * hFactor * gain);
            };
            tryAxis(core::cross(left3, nWorld), fwd3, 40.0f);
            tryAxis(core::cross(nWorld, fwd3), left3, 20.0f);
        }
    }

    // Yaw-torque rescale: the yaw component of the total torque is
    // scaled by YAW_SPEED (binary body step), limiting how fast tire
    // forces can rotate the car.
    {
        float yawTorque = core::dot(up3, torqueW);
        torqueW += up3 * (yawTorque * (params_.yawSpeed - 1.0f));
    }

    stepRigidBody(dt, forceW, torqueW);

    // Bottoming: lift the body out of over-compression (positional).
    if (maxDrop > 0.0f) {
        pos3_ += up3 * maxDrop;
        float vn = core::dot(vel3_, up3);
        if (vn < 0.0f) vel3_ += up3 * (-vn);
    }
    prevGroundedCount_ = groundedCount;

    // Sync derived planar state for rendering/UI consumers.
    auto basis2 = quatBasis(quat_);
    state_.position = pos3_ - basis2[2] * cgHeight_;
    state_.velocity = {vel3_.x, vel3_.y};
    state_.verticalVelocity = vel3_.z;
    state_.yaw = std::atan2(basis2[0].y, basis2[0].x);
    state_.pitchRad = std::asin(std::clamp(basis2[0].z, -1.0f, 1.0f));
    state_.rollRad = std::atan2(basis2[1].z, basis2[2].z);
    state_.yawVelocity = angVel_.z;
    state_.grounded = groundedCount > 0;
    if (state_.position.z < -100.0f) state_.fellOut = true;
}

void ArcadeVehicle::stepRigidBody(float dt, const core::Vec3& forceWorld,
                                  const core::Vec3& torqueWorld) {
    auto basis = quatBasis(quat_);
    core::Vec3 tauBody{core::dot(basis[0], torqueWorld), core::dot(basis[1], torqueWorld),
                       core::dot(basis[2], torqueWorld)};
    core::Vec3 iw{inertia_.x * angVel_.x, inertia_.y * angVel_.y, inertia_.z * angVel_.z};
    core::Vec3 gyro = core::cross(angVel_, iw);
    angVel_.x += (tauBody.x - gyro.x) / std::max(inertia_.x, 1e-6f) * dt;
    angVel_.y += (tauBody.y - gyro.y) / std::max(inertia_.y, 1e-6f) * dt;
    angVel_.z += (tauBody.z - gyro.z) / std::max(inertia_.z, 1e-6f) * dt;
    vel3_ += forceWorld * (dt / std::max(params_.massKg, 1.0f));
    pos3_ += vel3_ * dt;
    core::Vec3 omW = basis[0] * angVel_.x + basis[1] * angVel_.y + basis[2] * angVel_.z;
    core::Quat omegaQ{omW.x, omW.y, omW.z, 0.0f};
    core::Quat q{quat_[0], quat_[1], quat_[2], quat_[3]};
    core::Quat dq = omegaQ * q;
    quat_ = {(q.x + 0.5f * dt * dq.x), (q.y + 0.5f * dt * dq.y), (q.z + 0.5f * dt * dq.z),
             (q.w + 0.5f * dt * dq.w)};
    float len = std::sqrt(quat_[0] * quat_[0] + quat_[1] * quat_[1] + quat_[2] * quat_[2] +
                          quat_[3] * quat_[3]);
    if (len > 1e-9f) {
        float inv = 1.0f / len;
        quat_ = {quat_[0] * inv, quat_[1] * inv, quat_[2] * inv, quat_[3] * inv};
    }
}

}  // namespace nfsmw::game
