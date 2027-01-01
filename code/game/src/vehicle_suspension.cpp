// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <array>
#include <cmath>
#include <game/vehicle.hpp>

namespace nfsmw::game {
namespace {

constexpr float kInch = 0.0254f;

}  // namespace

// Compression is geometrical from the 3D body pose: each wheel mount's
// distance to the probed ground along the body up axis defines the
// compression (rest gap = wheel radius at static compression c0).
// Spring/damper/sway forces (damper-only blow-out) act along body up
// at the mount; tire load = suspension force * alignment scale.
std::array<core::Vec3, 4> ArcadeVehicle::computeSuspensionLoads(
    float dt, std::array<Probe, 4>& probes, const std::array<core::Vec3, 4>& mountWorld,
    const core::Vec3& up, float& maxDropOut) {
    std::array<core::Vec3, 4> forces{};
    maxDropOut = 0.0f;
    std::array<float, 4> springF{};
    std::array<float, 4> dampF{};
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
        core::Vec3 groundPt{mountWorld[i].x, mountWorld[i].y, probes[i].height};
        float dist = (mountWorld[i] - groundPt).x * up.x + (mountWorld[i] - groundPt).y * up.y +
                     (mountWorld[i] - groundPt).z * up.z;
        float cRaw = c0 + wheelRadius_[axle] - dist;
        float c = std::clamp(cRaw, 0.0f, c0 + travelM);
        maxDropOut = std::max(maxDropOut, cRaw - (c0 + travelM));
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
        dampF[i] = coeff * (rise >= 0.0f ? mag : -mag);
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
            float alignDot =
                up.x * probes[i].normal.x + up.y * probes[i].normal.y + up.z * probes[i].normal.z;
            float align = std::max(4.0f * alignDot - 3.0f, 0.3f);
            float load = std::max(suspForce * align, 0.0f);
            probes[i].load = load;
            wheelLoad_[i] = load;
            forces[i] = up * std::max(suspForce, 0.0f);
        }
    }
    return forces;
}

}  // namespace nfsmw::game
