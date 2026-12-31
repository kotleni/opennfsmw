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
    const float cy = std::cos(state_.yaw), sy = std::sin(state_.yaw);
    const core::Vec2 fwd{cy, sy};
    const core::Vec2 right{sy, -cy};
    const core::Vec2 left{-sy, cy};
    auto bodyPoint = [&](float fOff, float rOff, float& wx, float& wy) {
        wx = state_.position.x + fwd.x * fOff + right.x * rOff;
        wy = state_.position.y + fwd.y * fOff + right.y * rOff;
    };
    // Ground probes at the current pose.
    std::array<Probe, 4> probes;
    int groundedCount = 0;
    float gAbs = std::abs(params_.gravity);
    float biasFrac = params_.frontWeightBias * 0.01f;
    for (int i = 0; i < 4; ++i) {
        int axle = i < 2 ? 0 : 1;
        float wx, wy;
        bodyPoint(armF_[i], armR_[i], wx, wy);
        auto g = groundAt(wx, wy, state_.position.z + 0.75f);
        float travelM = params_.travel[axle] * kInch;
        if (!g || g->normal.z <= 0.2f) continue;
        if (g->height > state_.position.z + 0.75f ||
            g->height < state_.position.z - (travelM + 0.25f))
            continue;
        probes[i] = {true, g->height, g->normal, g->lateralGrip, g->driveGrip, g->rollingResistance,
                     0};
        float staticLoad = params_.massKg * gAbs * (axle == 0 ? biasFrac : 1.0f - biasFrac) * 0.5f;
        probes[i].load = staticLoad;
        ++groundedCount;
    }
    state_.wheelsOnGround = groundedCount;
    float fwdSpeed = state_.velocity.x * fwd.x + state_.velocity.y * fwd.y;
    float latSpeedBody = state_.velocity.x * left.x + state_.velocity.y * left.y;
    float bodySpeed =
        std::sqrt(state_.velocity.x * state_.velocity.x + state_.velocity.y * state_.velocity.y);
    float absSpeed = std::abs(fwdSpeed);

    // Steering: speed-sensitive range with Ackermann split.
    static constexpr float kRange[10] = {40, 20, 10, 5.5f, 4.5f, 3.25f, 2.9f, 2.9f, 2.9f, 2.9f};
    static constexpr float kSpeedCoef[10] = {1, 1, 1, 0.56f, 0.5f, 0.35f, 0.3f, 0.3f, 0.3f, 0.3f};
    static constexpr float kRangeCoef[6] = {1, 1, 1.1f, 1.2f, 1.25f, 1.35f};
    float throttleIn = std::clamp(input.throttle, 0.0f, 1.0f);
    float brakeIn = std::clamp(input.brake, 0.0f, 1.0f);
    float steerIn = std::clamp(input.steer, -1.0f, 1.0f);
    float tb = std::clamp(
        1.0f - (throttleIn + 1.0f - (brakeIn + (input.handbrake ? 1.0f : 0.0f)) * 0.5f) * 0.5f,
        0.0f, 1.0f);
    float maxSteerDeg = tableLookup(kRange, 10, absSpeed, 0.0f, 160.0f) *
                        (1.45f * tb * tableLookup(kSpeedCoef, 10, absSpeed, 0.0f, 160.0f) + 1.0f);
    maxSteerDeg *=
        tableLookup(kRangeCoef, 6, std::abs(steerIn), 0.0f, 1.0f) * params_.steeringFactor;
    maxSteerDeg = std::min(maxSteerDeg, 45.0f);
    float steerRadTarget = steerIn * maxSteerDeg * 0.01745329f;
    float inside = std::abs(steerRadTarget);
    float outside =
        params_.wheelBase * inside / (params_.trackWidth[0] * inside + params_.wheelBase);
    float steerL = steerRadTarget >= 0 ? inside : -outside;
    float steerR = steerRadTarget >= 0 ? outside : -inside;
    state_.steerAngleRad = (steerL + steerR) * 0.5f;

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
    static constexpr float kGripTable[10] = {0.833f, 0.958f, 1.008f,  1.0167f, 1.033f,
                                             1.033f, 1.033f, 1.0167f, 1.0f,    1.0f};
    float rSpeed = ramp01(bodySpeed, 0.0f, 38.0f);
    float gripBoost = tableLookup(kGripTable, 10, rSpeed, 0.0f, 1.0f) * 1.2f;
    float tractionBoost =
        inReverse ? 2.0f : tableLookup(kTractionTable, 10, rSpeed, 0.0f, 1.0f) * 1.1f;
    float maxSlipSpeed = 0.5f + ramp01(bodySpeed, 10.0f, 71.0f);

    // Aerodynamic loads added to the tires this step.
    float downforce = 0.0f;
    if (bodySpeed > 1e-4f) {
        core::Vec2 moveDir{state_.velocity.x / bodySpeed, state_.velocity.y / bodySpeed};
        float forwardness =
            std::max(0.4f, std::sqrt(std::max(moveDir.x * fwd.x + moveDir.y * fwd.y, 0.0f)));
        downforce = forwardness * bodySpeed * 2.0f * params_.aeroCoefficient * 1000.0f;
        if (groundedCount == 0) downforce *= 0.8f;
    }
    float cgHeight =
        params_.rideHeight[0] * kInch * 0.5f + params_.rideHeight[1] * kInch * 0.5f + 0.25f;
    float transferN =
        params_.massKg * accelLongPrev_ * cgHeight / std::max(params_.wheelBase, 0.1f);
    for (int i = 0; i < 4; ++i) {
        if (!probes[i].loaded) continue;
        int axle = i < 2 ? 0 : 1;
        float share = axle == 0 ? params_.aeroCg * 0.01f : 1.0f - params_.aeroCg * 0.01f;
        probes[i].load += downforce * share * 0.5f;
        probes[i].load += (axle == 0 ? -transferN : transferN) * 0.5f;
        probes[i].load = std::max(probes[i].load, 0.0f);
    }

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
    float speedFactor = maxW > minW ? (maxW - minW) / maxW : 0.0f;
    float omegaTransOld = omegaTrans_;
    if (gear != 1) omegaTrans_ = speedFactor * ratio * drivenMean + minW;
    float transAccel = dt > 0 ? (omegaTrans_ - omegaTransOld) / dt : 0.0f;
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
        float r = (ae - transAccel) / response;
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
    if (clutchState_ == 0 && groundedCount > 0 && throttle > 0.2f && drivenSlip > 0.1f &&
        gear == 2 && omegaTrans_ < omega_ && ratio != 0.0f) {
        omegaTrans_ = omega_;
        for (int i = 0; i < 4; ++i) {
            bool driven =
                (i < 2 && params_.torqueSplit > 0.0f) || (i >= 2 && params_.torqueSplit < 1.0f);
            if (driven) wheelAv_[i] = omega_ / ratio;
        }
    }
    float alpha = (totalT + roadT) / inertia;
    omega_ = std::clamp(omega_ + alpha * dt, minW, maxW);
    if (omegaTrans_ > maxW && ratio != 0.0f) {
        if (driveT * ratio > 0.0f) driveT = 0.0f;
        omegaTrans_ = maxW;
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
            for (int s = 0; s < 2; ++s) {
                int i = a * 2 + s;
                if (probes[i].loaded) wheelDriveTorque[i] = axleTorque * split[s];
            }
        }
    }

    TireContext ctx;
    ctx.fwd = fwd;
    ctx.right = right;
    ctx.left = left;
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
    ctx.handbrake = input.handbrake;
    ctx.steerIn = steerIn;
    TireResult tireResult = computeTireForces(dt, ctx);
    core::Vec2 totalForce = tireResult.force;
    float yawTorque = tireResult.yawTorque;

    // Aerodynamic drag (doubled off throttle), applied at the body.
    float dragCoef = bodySpeed * params_.dragCoefficient * (2.0f - throttle);
    totalForce.x -= state_.velocity.x * dragCoef;
    totalForce.y -= state_.velocity.y * dragCoef;

    float yawAccel = yawTorque * params_.yawSpeed / yawInertia_;
    state_.yawVelocity += yawAccel * dt;
    state_.yaw += state_.yawVelocity * dt;
    core::Vec2 accel{totalForce.x / params_.massKg, totalForce.y / params_.massKg};
    accelLongPrev_ = accel.x * fwd.x + accel.y * fwd.y;
    state_.velocity.x += accel.x * dt;
    state_.velocity.y += accel.y * dt;
    state_.position.x += state_.velocity.x * dt;
    state_.position.y += state_.velocity.y * dt;

    // Vertical: follow the average loaded wheel surface, else fall.
    float travelStep =
        std::sqrt(state_.velocity.x * state_.velocity.x + state_.velocity.y * state_.velocity.y) *
        dt;
    float sumH = 0.0f;
    int cnt = 0;
    const float ncy = std::cos(state_.yaw), nsy = std::sin(state_.yaw);
    for (int i = 0; i < 4; ++i) {
        int axle = i < 2 ? 0 : 1;
        float wx = state_.position.x + ncy * armF_[i] + nsy * armR_[i];
        float wy = state_.position.y + nsy * armF_[i] - ncy * armR_[i];
        auto g = groundAt(wx, wy, state_.position.z + 0.75f + travelStep);
        float travelM = params_.travel[axle] * kInch;
        if (!g || g->normal.z <= 0.2f) continue;
        if (g->height > state_.position.z + 0.75f + travelStep) continue;
        if (g->height < state_.position.z - (travelM + 0.25f)) continue;
        sumH += g->height;
        ++cnt;
    }
    if (cnt > 0) {
        state_.position.z = sumH / static_cast<float>(cnt);
        state_.verticalVelocity = 0.0f;
        state_.grounded = true;
    } else {
        state_.verticalVelocity = std::max(state_.verticalVelocity - gAbs * dt, -60.0f);
        state_.position.z += state_.verticalVelocity * dt;
        state_.grounded = false;
        if (state_.position.z < -100.0f) state_.fellOut = true;
    }
}

}  // namespace nfsmw::game
