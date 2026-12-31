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

}  // namespace

void ArcadeVehicle::computeSuspensionLoads(float dt, std::array<Probe, 4>& probes, float downforce,
                                           float transferLongAxle,
                                           const std::array<float, 2>& latTransferAxle) {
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
        float c = std::clamp(c0 + (probes[i].height - state_.position.z) * probes[i].normal.z, 0.0f,
                             c0 + travelM);
        float rise = 0.0f;
        if (compPrevValid_[i] && dt > 0.0f) rise = (c - compPrev_[i]) / dt;
        compPrev_[i] = c;
        compPrevValid_[i] = true;
        comp_[i] = c;
        springF[i] = (1.0f + c * springProg_[axle]) * springK_[axle] * c;
        float coeff = rise >= 0.0f ? damperBump_[axle] : damperExt_[axle];
        float mag = std::abs(rise);
        float valve = shockValve_[axle];
        if (valve > 1e-6f && mag > valve) mag = valve * std::pow(mag / valve, shockDigrExp_[axle]);
        float damp = coeff * (rise >= 0.0f ? mag : -mag);
        if (std::abs(damp) > blowoutForce_) damp = 0.0f;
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
            float load =
                springF[i] + dampF[i] + swayF + transferF[i] * kTransferLoadScale + downF[i];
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
    float pitchTarget = 0.0f, rollTarget = 0.0f;
    float wb = std::max(params_.wheelBase, 0.1f);
    if (loadedAvg(0, 1, avgFrontC) && loadedAvg(2, 3, avgRearC))
        pitchTarget = std::atan2(avgRearC - avgFrontC, wb);
    float avgTrack = std::max((params_.trackWidth[0] + params_.trackWidth[1]) * 0.5f, 0.1f);
    if (loadedAvg(0, 2, avgLeftC) && loadedAvg(1, 3, avgRightC))
        rollTarget = std::atan2(avgRightC - avgLeftC, avgTrack);
    // Body attitude is travel-limited.
    pitchTarget = std::clamp(pitchTarget, -0.052f, 0.052f);
    rollTarget = std::clamp(rollTarget, -0.105f, 0.105f);
    float blend = 1.0f - std::exp(-dt / kAttitudeTau);
    state_.pitchRad += (pitchTarget - state_.pitchRad) * blend;
    state_.rollRad += (rollTarget - state_.rollRad) * blend;
}

}  // namespace nfsmw::game
