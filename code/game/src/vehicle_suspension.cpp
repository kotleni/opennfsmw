// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <array>
#include <cmath>
#include <game/vehicle.hpp>

namespace nfsmw::game {
namespace {

constexpr float kInch = 0.0254f;
// Body pitch/roll deflects well past wheel-spring compression under
// load transfer; attitude compression scales transfer by these gains
// over the nominal wheel rate (roll compliance softer than pitch).
constexpr float kPitchGain = 3.6f;
constexpr float kRollGain = 4.6f;
constexpr float kAttitudeTau = 0.10f;
constexpr float kTransferLoadScale = 1.0f;
// Lag for the ground-plane estimate used as the compression reference:
// steady grades/camber are absorbed into the plane within ~0.1 s, so
// they do not unload downhill wheels, while faster height changes
// (crests, bumps) still read as real compression.
constexpr float kPlaneTau = 0.10f;
constexpr float kMaxPlaneSlope = 0.8f;

}  // namespace

void ArcadeVehicle::computeSuspensionLoads(float dt, std::array<Probe, 4>& probes, float downforce,
                                           float transferLongAxle,
                                           const std::array<float, 2>& latTransferAxle) {
    // Reference plane through the wheel contacts: intercept at the
    // mean loaded probe height, slopes from front/rear and left/right
    // probe-height averages, centred on the mean wheel arm. Slopes
    // are lagged (see kPlaneTau); compression is measured against
    // this inclined plane instead of the flat body plane, so a steady
    // grade keeps every wheel near its static compression regardless
    // of the body-height following lag along the slope.
    float meanArmF = 0.0f, meanArmR = 0.0f;
    for (int i = 0; i < 4; ++i) {
        meanArmF += armF_[i];
        meanArmR += armR_[i];
    }
    meanArmF *= 0.25f;
    meanArmR *= 0.25f;
    auto probeDelta = [&](int i) { return probes[i].height - state_.position.z; };
    auto axleAvg = [&](int first, int& cnt, float& out) {
        float sum = 0.0f;
        cnt = 0;
        for (int i : {first, first + 1}) {
            if (probes[i].loaded) {
                sum += probeDelta(i);
                ++cnt;
            }
        }
        if (cnt == 0) return false;
        out = sum / static_cast<float>(cnt);
        return true;
    };
    // The lagged gradient is kept in the world frame so it does not
    // chase the body axes while yawing on a slope; body-frame slopes
    // are derived from it each step.
    const float cy = std::cos(state_.yaw), sy = std::sin(state_.yaw);
    auto deriveSlopes = [&]() {
        planeSlopeF_ = planeGradX_ * cy + planeGradY_ * sy;
        planeSlopeR_ = planeGradX_ * sy - planeGradY_ * cy;
    };
    deriveSlopes();
    if (dt > 0.0f) {
        float blend = 1.0f - std::exp(-dt / kPlaneTau);
        float frontD = 0.0f, rearD = 0.0f;
        int cntF = 0, cntR = 0;
        bool hasF = axleAvg(0, cntF, frontD);
        bool hasR = axleAvg(2, cntR, rearD);
        float gradTX = planeGradX_, gradTY = planeGradY_;
        if (hasF && hasR) {
            float denomF = 0.5f * (armF_[0] + armF_[1] - armF_[2] - armF_[3]);
            if (std::abs(denomF) < 0.1f) denomF = params_.wheelBase;
            float target = std::clamp((frontD - rearD) / denomF, -kMaxPlaneSlope, kMaxPlaneSlope);
            gradTX += (target - planeSlopeF_) * cy;
            gradTY += (target - planeSlopeF_) * sy;
        }
        float sumL = 0.0f, sumRgt = 0.0f;
        int cntL = 0, cntRgt = 0;
        for (int i : {0, 2}) {
            if (probes[i].loaded) {
                sumL += probeDelta(i);
                ++cntL;
            }
        }
        for (int i : {1, 3}) {
            if (probes[i].loaded) {
                sumRgt += probeDelta(i);
                ++cntRgt;
            }
        }
        if (cntL > 0 && cntRgt > 0) {
            float denomR = 0.5f * (armR_[1] + armR_[3] - armR_[0] - armR_[2]);
            if (std::abs(denomR) < 0.1f)
                denomR = (params_.trackWidth[0] + params_.trackWidth[1]) * 0.5f;
            float target = std::clamp((sumRgt / cntRgt - sumL / cntL) / denomR, -kMaxPlaneSlope,
                                      kMaxPlaneSlope);
            gradTX += (target - planeSlopeR_) * sy;
            gradTY += (target - planeSlopeR_) * (-cy);
        }
        planeGradX_ += (gradTX - planeGradX_) * blend;
        planeGradY_ += (gradTY - planeGradY_) * blend;
        deriveSlopes();
    }
    auto planeOffset = [&](int i) {
        return planeSlopeF_ * (armF_[i] - meanArmF) + planeSlopeR_ * (armR_[i] - meanArmR);
    };
    float meanH = state_.position.z;
    {
        float sum = 0.0f;
        int cnt = 0;
        for (int i = 0; i < 4; ++i) {
            if (!probes[i].loaded) continue;
            sum += probes[i].height;
            ++cnt;
        }
        if (cnt > 0) meanH = sum / static_cast<float>(cnt);
    }

    std::array<float, 4> compBody{};
    std::array<float, 4> springF{};
    std::array<float, 4> dampF{};
    std::array<float, 4> transferF{};
    std::array<float, 4> downF{};
    for (int i = 0; i < 4; ++i) {
        int axle = i < 2 ? 0 : 1;
        if (!probes[i].loaded) {
            comp_[i] = 0.0f;
            compPrevValid_[i] = false;
            wheelLoad_[i] = 0.0f;
            probes[i].load = 0.0f;
            continue;
        }
        float travelM = params_.travel[axle] * kInch;
        float c0 = suspC0_[axle];
        float c = std::clamp(c0 + (probes[i].height - meanH - planeOffset(i)) * probes[i].normal.z,
                             0.0f, c0 + travelM);
        float rise = 0.0f;
        if (compPrevValid_[i] && dt > 0.0f) rise = (c - compPrev_[i]) / dt;
        compPrev_[i] = c;
        compPrevValid_[i] = true;
        comp_[i] = c;
        springF[i] = (1.0f + c * springProg_[axle]) * springK_[axle] * c;
        float coeff = rise >= 0.0f ? damperBump_[axle] : damperExt_[axle];
        float mag = std::abs(rise);
        float valve = shockValve_[axle];
        // Digression: past the valve speed the rise saturates flat
        // (no growth with |rise|) when digression is below 1.
        if (valve > 1e-6f && mag > valve && params_.shockDigression[axle] < 1.0f)
            mag = valve * std::sqrt(valve);
        float damp = coeff * (rise >= 0.0f ? mag : -mag);
        dampF[i] = damp;
        float share = axle == 0 ? params_.aeroCg * 0.01f : 1.0f - params_.aeroCg * 0.01f;
        downF[i] = downforce * share * 0.5f;
        float transferLong = (axle == 0 ? -transferLongAxle : transferLongAxle) * 0.5f;
        float transferLat =
            (armR_[i] >= 0.0f ? latTransferAxle[axle] : -latTransferAxle[axle]) * 0.5f;
        transferF[i] = transferLong + transferLat;
        float kNominal = std::max(springK_[axle], 1.0f);
        compBody[i] = c + (kPitchGain * transferLong + kRollGain * transferLat) / kNominal;
    }
    for (int a = 0; a < 2; ++a) {
        int leftI = a * 2, rightI = a * 2 + 1;
        float sway = 0.0f;
        if (probes[leftI].loaded && probes[rightI].loaded)
            sway = (comp_[leftI] - comp_[rightI]) * swayK_[a];
        for (int s = 0; s < 2; ++s) {
            int i = a * 2 + s;
            if (!probes[i].loaded) continue;
            float swayF = s == 0 ? sway : -sway;
            // Blow-out: damper term only zeroes past the threshold
            // (mass * g * tuning), spring/sway keep acting.
            if (std::abs(dampF[i]) > blowoutForce_) dampF[i] = 0.0f;
            float suspForce = springF[i] + dampF[i] + swayF;
            // Tire load = suspension force * alignment scale
            // clamp(4*dot(bodyUp, groundNormal)-3, 0.3, inf).
            core::Vec3 fwd2{std::cos(state_.yaw), std::sin(state_.yaw), 0.0f};
            core::Vec3 right2{std::sin(state_.yaw), -std::cos(state_.yaw), 0.0f};
            core::Vec3 upVec = core::Vec3{0, 0, 1} - fwd2 * std::sin(state_.pitchRad) -
                               right2 * std::sin(state_.rollRad);
            float upLen = std::sqrt(upVec.x * upVec.x + upVec.y * upVec.y + upVec.z * upVec.z);
            float align = upLen > 1e-6f ? std::max(4.0f *
                                                           (upVec.x * probes[i].normal.x +
                                                            upVec.y * probes[i].normal.y +
                                                            upVec.z * probes[i].normal.z) /
                                                           upLen -
                                                       3.0f,
                                                   0.3f)
                                        : 1.0f;
            float load = suspForce * align + transferF[i] * kTransferLoadScale + downF[i];
            probes[i].load = std::max(load, 0.0f);
            wheelLoad_[i] = probes[i].load;
        }
    }
    auto loadedAvg = [&](int first, int second, float& out) {
        float sum = 0.0f;
        int cnt = 0;
        for (int i : {first, second}) {
            if (probes[i].loaded) {
                sum += compBody[i];
                ++cnt;
            }
        }
        if (cnt == 0) return false;
        out = sum / static_cast<float>(cnt);
        return true;
    };
    float avgFrontC = 0.0f, avgRearC = 0.0f, avgLeftC = 0.0f, avgRightC = 0.0f;
    // Dynamic attitude from compression differences (load transfer):
    // pitch positive nose-up, roll positive right side compressed.
    float pitchDyn = 0.0f, rollDyn = 0.0f;
    float wb = std::max(params_.wheelBase, 0.1f);
    if (loadedAvg(0, 1, avgFrontC) && loadedAvg(2, 3, avgRearC))
        pitchDyn = std::atan2(avgRearC - avgFrontC, wb);
    float avgTrack = std::max((params_.trackWidth[0] + params_.trackWidth[1]) * 0.5f, 0.1f);
    if (loadedAvg(0, 2, avgLeftC) && loadedAvg(1, 3, avgRightC))
        rollDyn = std::atan2(avgRightC - avgLeftC, avgTrack);
    // Dynamic attitude stays travel-limited; ground attitude adds the
    // slope alignment so the body follows grades/camber when rendered.
    pitchDyn = std::clamp(pitchDyn, -0.052f, 0.052f);
    rollDyn = std::clamp(rollDyn, -0.105f, 0.105f);
    float pitchGround = std::clamp(std::atan(planeSlopeF_), -0.7f, 0.7f);
    float rollGround = std::clamp(-std::atan(planeSlopeR_), -0.7f, 0.7f);
    float pitchTarget = std::clamp(pitchGround + pitchDyn, -0.75f, 0.75f);
    float rollTarget = std::clamp(rollGround + rollDyn, -0.75f, 0.75f);
    float blend = 1.0f - std::exp(-dt / kAttitudeTau);
    state_.pitchRad += (pitchTarget - state_.pitchRad) * blend;
    state_.rollRad += (rollTarget - state_.rollRad) * blend;
}

}  // namespace nfsmw::game
