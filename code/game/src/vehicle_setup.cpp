// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <array>
#include <cmath>
#include <game/vehicle.hpp>

namespace nfsmw::game {
namespace {

constexpr float kInch = 0.0254f;
constexpr float kRadPerRpm = 0.10471976f;
constexpr float kLbInToNm = 175.1268f;  // lbf per inch, in N/m (and N*s/m)

float tableLookup(const float* values, int count, float x, float lo, float hi) {
    if (count <= 0) return 0.0f;
    if (count == 1 || hi <= lo) return values[0];
    float pos = (x - lo) / (hi - lo) * static_cast<float>(count - 1);
    pos = std::clamp(pos, 0.0f, static_cast<float>(count - 1));
    int i = static_cast<int>(std::floor(pos));
    float t = pos - static_cast<float>(i);
    return values[i] + (values[std::min(i + 1, count - 1)] - values[i]) * t;
}

}  // namespace

float ArcadeVehicle::curveLookup(const std::vector<float>& points, float x, float lo,
                                 float hi) const {
    if (points.empty()) return 0.0f;
    return tableLookup(points.data(), static_cast<int>(points.size()), x, lo, hi);
}

float ArcadeVehicle::torqueFtLb(float rpm) const {
    if (params_.torqueCurve.size() <= 1) return 0.0f;
    float clamped = std::clamp(rpm, params_.idleRpm, params_.redLineRpm);
    return curveLookup(params_.torqueCurve, clamped, params_.idleRpm, params_.maxRpm);
}

void ArcadeVehicle::computeDerived() {
    for (int a = 0; a < 2; ++a) {
        float diameter = params_.rimSize[a] * kInch +
                         params_.sectionWidth[a] * 0.001f * 2.0f * params_.aspectRatio[a] * 0.01f;
        wheelRadius_[a] = std::max(diameter * 0.5f, 0.1f);
    }
    float bias = params_.frontWeightBias * 0.01f;
    float frontF = params_.frontAxle;
    float rearF = frontF - params_.wheelBase;
    cgF_ = rearF + params_.wheelBase * bias;
    float dFront = frontF - cgF_, dRear = cgF_ - rearF;
    yawInertia_ = std::max(
        params_.massKg * 1.1f * (bias * dFront * dFront + (1.0f - bias) * dRear * dRear), 1.0f);
    // CG height at rest equals the roll-center height (binary cog
    // formula: cog rides at roll_center above the ground plane), and
    // box-formula principal inertias, scaled so the yaw axis matches
    // the legacy yawInertia_ tuning exactly.
    cgHeight_ = params_.rollCenter * kInch;
    {
        float len = params_.wheelBase * 1.38f;
        float wid = (params_.trackWidth[0] + params_.trackWidth[1]) * 0.5f + 0.25f;
        float hei = 1.35f;
        float m = params_.massKg;
        float ix = m * (wid * wid + hei * hei) / 6.0f;
        float iy = m * (len * len + hei * hei) / 6.0f;
        float iz = m * (len * len + wid * wid) / 6.0f;
        float scale = iz > 1e-6f ? yawInertia_ / iz : 1.0f;
        inertia_ = {ix * scale, iy * scale, iz * scale};
    }
    // Suspension rates and the static compression per wheel solving
    // (1 + c*prog)*k*c = static axle load per wheel (stable quadratic).
    float gAbs = std::abs(params_.gravity);
    if (gAbs < 0.1f) gAbs = 9.81f;
    for (int a = 0; a < 2; ++a) {
        float k = std::max(params_.springStiffness[a] * kLbInToNm, 1.0f);
        springK_[a] = k;
        springProg_[a] = std::max(params_.springProgression[a], 0.0f);
        float staticWheel = params_.massKg * gAbs * (a == 0 ? bias : 1.0f - bias) * 0.5f;
        float disc = std::sqrt(k * k + 4.0f * springProg_[a] * k * staticWheel);
        suspC0_[a] = 2.0f * staticWheel / (k + disc);
        damperBump_[a] = std::max(params_.shockStiffness[a] * kLbInToNm, 0.0f);
        damperExt_[a] = std::max(params_.shockExtStiffness[a] * kLbInToNm, 0.0f);
        shockValve_[a] = std::max(params_.shockValving[a] * kInch, 0.0f);
        swayK_[a] = std::max(params_.swaybarStiffness[a] * kLbInToNm, 0.0f);
    }
    // Total wheel suspension force blow-out threshold: one vehicle
    // weight. The retained shockBlowout tuning field is not used.
    blowoutForce_ = params_.massKg * 9.81f;
    // Wheel arms (FL, FR, RL, RR), right-positive lateral offsets.
    bool haveOffsets = false;
    for (const auto& o : params_.tireOffsets)
        if (o[0] != 0.0f || o[1] != 0.0f) haveOffsets = true;
    if (haveOffsets) {
        std::array<std::array<float, 2>, 2> bySideRear{};
        (void)bySideRear;
        for (const auto& o : params_.tireOffsets) {
            int axle = o[0] >= 0.0f ? 0 : 1;
            int side = o[1] >= 0.0f ? 0 : 1;  // stored y is left-positive in the data
            int idx = axle * 2 + side;
            armF_[idx] = o[0];
            armR_[idx] = -o[1];
        }
    } else {
        for (int a = 0; a < 2; ++a) {
            float halfTrack = (params_.trackWidth[a] - params_.sectionWidth[a] * 0.001f) * 0.5f;
            float fwd = a == 0 ? frontF : rearF;
            armF_[a * 2] = fwd;
            armF_[a * 2 + 1] = fwd;
            armR_[a * 2] = -halfTrack;
            armR_[a * 2 + 1] = halfTrack;
        }
    }
    // Shift points per gear pair.
    shiftUp_.assign(params_.gearRatios.size(), params_.redLineRpm);
    shiftDown_.assign(params_.gearRatios.size(), 0.0f);
    int top = static_cast<int>(params_.gearRatios.size()) - 1;
    for (int j = 2; j < top; ++j) {
        float g1 = params_.gearRatios[j], g2 = params_.gearRatios[j + 1];
        if (g1 <= 0.0f) continue;
        float rpm = (params_.redLineRpm + params_.idleRpm) * 0.5f;
        while (rpm < params_.redLineRpm) {
            float cur = torqueFtLb(rpm);
            float nxt = torqueFtLb(rpm * g2 / g1) * (g2 / g1);
            if (nxt > cur) break;
            rpm += 50.0f;
        }
        shiftUp_[j] = rpm < params_.redLineRpm ? rpm : params_.redLineRpm - 100.0f;
        shiftDown_[j + 1] = shiftUp_[j] * g2 / g1;
    }
    if (top >= 0) shiftUp_[top] = params_.redLineRpm;
    peakTorqueRpm_ = params_.idleRpm;
    float peak = -1.0f;
    int n = static_cast<int>(params_.torqueCurve.size());
    for (int i = 0; i < n; ++i) {
        if (params_.torqueCurve[i] > peak) {
            peak = params_.torqueCurve[i];
            peakTorqueRpm_ = n > 1 ? params_.idleRpm + (params_.maxRpm - params_.idleRpm) *
                                                           static_cast<float>(i) /
                                                           static_cast<float>(n - 1)
                                   : params_.idleRpm;
        }
    }
}

void ArcadeVehicle::setParams(const VehicleParams& params) {
    params_ = params;
    computeDerived();
}

void ArcadeVehicle::reset(const core::Vec3& position, float yaw) {
    if (shiftUp_.empty()) computeDerived();
    state_ = {};
    state_.position = position;
    state_.yaw = yaw;
    quat_ = {0.0f, 0.0f, std::sin(yaw * 0.5f), std::cos(yaw * 0.5f)};
    angVel_ = {};
    vel3_ = {};
    pos3_ = position + core::Vec3{0, 0, cgHeight_};
    prevGroundedCount_ = 0;
    state_.gear = params_.gearRatios.size() > 2 ? 2 : 1;
    state_.rpm = params_.idleRpm;
    omega_ = params_.idleRpm * kRadPerRpm;
    omegaTrans_ = omega_;
    rpmDisplay_ = params_.idleRpm;
    clutchState_ = 0;
    clutchTimer_ = 0.0f;
    shiftTimer_ = 0.0f;
    accelLongPrev_ = 0.0f;
    accelLatPrev_ = 0.0f;
    transAccelSmooth_ = 0.0f;
    steerRaw_ = 0.0f;
    steerStateDeg_ = 0.0f;
    prevShapedSteer_ = 0.0f;
    steerTimeAccum_ = 0.0f;
    launchTimer_ = 1.0f;
    airTimer_ = 0.0f;
    hangHeight_ = 0.0f;
    maSteer_.reset(0.55f);
    maDeriv_.reset(0.15f);
    driftValue_ = 0.0f;
    yawAssistTimer_ = 0.0f;
    yawAssistState_ = 0;
    splitSmooth_ = {0.5f, 0.5f};
    planeGradX_ = 0.0f;
    planeGradY_ = 0.0f;
    planeSlopeF_ = 0.0f;
    planeSlopeR_ = 0.0f;
    comp_ = {};
    compPrev_ = {};
    compPrevValid_ = {};
    wheelLoad_ = {};
    wheelAv_ = {};
    traction_ = {1, 1, 1, 1};
    slip_ = {};
    roadSpeed_ = {};
    fwdAccSmooth_ = {};
    angAcc_ = {};
    lastTorque_ = {};
    locked_ = {};
    avSign_ = {};
}

float ArcadeVehicle::speedKmh() const {
    return std::sqrt(state_.velocity.x * state_.velocity.x +
                     state_.velocity.y * state_.velocity.y) *
           3.6f;
}

void ArcadeVehicle::shiftTo(int newGear) {
    int top = static_cast<int>(params_.gearRatios.size()) - 1;
    if (newGear < 0 || newGear > top || newGear == state_.gear) return;
    float delay = params_.shiftSpeed * params_.gearRatios[newGear];
    shiftTimer_ = newGear < state_.gear ? delay * 0.25f : delay;
    state_.gear = newGear;
    clutchState_ = 2;
}

void ArcadeVehicle::applyWallImpact(const core::Vec2& outwardNormal) {
    float len = std::sqrt(outwardNormal.x * outwardNormal.x + outwardNormal.y * outwardNormal.y);
    if (len < 1e-6f) return;
    core::Vec2 n{outwardNormal.x / len, outwardNormal.y / len};
    float vn = state_.velocity.x * n.x + state_.velocity.y * n.y;
    if (vn >= 0.0f) return;
    float tx = state_.velocity.x - n.x * vn, ty = state_.velocity.y - n.y * vn;
    float scrub = std::clamp(1.0f - params_.wallFriction * std::min(1.0f, -vn * 0.1f), 0.4f, 1.0f);
    float bounce = -vn * params_.wallRestitution;
    state_.velocity.x = tx * scrub + n.x * bounce;
    state_.velocity.y = ty * scrub + n.y * bounce;
    vel3_.x = state_.velocity.x;
    vel3_.y = state_.velocity.y;
}

}  // namespace nfsmw::game
