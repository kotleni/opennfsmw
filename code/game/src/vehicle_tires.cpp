// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <array>
#include <cmath>
#include <game/vehicle.hpp>

namespace nfsmw::game {
namespace {

constexpr float kFtLb = 1.3558f;

float ramp01(float x, float lo, float hi) {
    if (hi <= lo) return x >= hi ? 1.0f : 0.0f;
    return std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
}

float lerpF(float a, float b, float t) { return a + (b - a) * t; }

float smooth01(float x, float lo, float hi) {
    float t = ramp01(x, lo, hi);
    return t * t * (3.0f - 2.0f * t);
}

float tableLookup(const float* values, int count, float x, float lo, float hi) {
    if (count <= 0) return 0.0f;
    if (count == 1 || hi <= lo) return values[0];
    float pos = (x - lo) / (hi - lo) * static_cast<float>(count - 1);
    pos = std::clamp(pos, 0.0f, static_cast<float>(count - 1));
    int i = static_cast<int>(std::floor(pos));
    float t = pos - static_cast<float>(i);
    return lerpF(values[i], values[std::min(i + 1, count - 1)], t);
}

float lateralCurve(float loadN, float slipDegAbs) {
    static constexpr float kFamilies[7][6] = {{0, 0, 0, 0, 0, 0},
                                              {0, 1.2f, 2.3f, 3.0f, 3.0f, 2.8f},
                                              {0, 1.7f, 3.2f, 4.3f, 5.1f, 5.2f},
                                              {0, 1.8f, 3.5f, 4.9f, 5.8f, 6.1f},
                                              {0, 1.83f, 3.6f, 5.0f, 5.96f, 6.4f},
                                              {0, 1.86f, 3.7f, 5.1f, 6.13f, 6.7f},
                                              {0, 1.9f, 3.8f, 5.2f, 6.3f, 7.1f}};
    float x = loadN * 0.001f * 0.8f;
    float seg = slipDegAbs * 0.5f;
    int k = static_cast<int>(std::floor(seg));
    float frac = seg - static_cast<float>(k);
    auto fam = [&](int row) { return tableLookup(kFamilies[row], 6, x, 0.0f, 10.0f); };
    if (k >= 6) return fam(6);
    if (k < 0) return fam(0);
    return fam(k) + frac * (fam(k + 1) - fam(k));
}

}  // namespace

ArcadeVehicle::TireResult ArcadeVehicle::computeTireForces(float dt, const TireContext& ctx) {
    // Drift state (handbrake-driven): rear friction drops while drifting.
    float bodySlipRad = ctx.fwdSpeed > 1.0f ? std::atan2(ctx.latSpeedBody, ctx.fwdSpeed) : 0.0f;
    if (ctx.handbrake && ctx.bodySpeed > 13.4f)
        driftValue_ = std::min(driftValue_ + 8.0f * dt, 1.0f);
    else
        driftValue_ = std::max(driftValue_ - 2.0f * dt, 0.0f);
    static constexpr float kDriftRear[10] = {1.1f, 0.95f, 0.87f, 0.77f, 0.67f,
                                             0.6f, 0.51f, 0.43f, 0.37f, 0.34f};
    // Rear grip factor (binary 0x6a9760): table over
    // (|steer|*4 + (|yawRate|+|slipRad|)*0.5) * assistTimer, with the
    // steer term gated by slip/steer sign agreement.
    float steerTerm = (bodySlipRad * ctx.steerIn > 0.0f) ? std::abs(ctx.steerIn) : 0.0f;
    float rearIndex =
        (steerTerm * 4.0f + (std::abs(ctx.yawRate) + std::abs(bodySlipRad)) * 0.5f) * ctx.yawTimer;
    float rearDriftFriction = tableLookup(kDriftRear, 10, std::min(rearIndex, 1.0f), 0.0f, 1.0f);

    // Per-wheel tire forces (world-frame forces returned to caller,
    // which accumulates torques about the CG).
    TireResult result;
    for (int i = 0; i < 4; ++i) {
        int axle = i < 2 ? 0 : 1;
        float radius = wheelRadius_[axle];
        const core::Vec3& pointVel = ctx.pointVel[i];
        const core::Vec3& wFwd = ctx.wheelFwd[i];
        const core::Vec3& wLat = ctx.wheelLat[i];
        float fwdVel = pointVel.x * wFwd.x + pointVel.y * wFwd.y + pointVel.z * wFwd.z;
        float latVel = pointVel.x * wLat.x + pointVel.y * wLat.y + pointVel.z * wLat.z;
        // Service-brake torque from the per-surface brake coefficient
        // (binary table +0x08, the ROLLING_RESISTANCE field) in addition
        // to the car's brake spec; unloaded wheels keep scale 1.
        float brakeSpec = params_.brakes[axle] * kFtLb * 4.0f *
                          (ctx.probes[i].loaded ? ctx.probes[i].rolling : 1.0f);
        // Same per-wheel scale as the service brakes: strong enough to
        // lock at parking speeds, but rolling (with slip) at speed so
        // the rear tires keep some lateral force while drifting.
        float ebrakeSpec = params_.ebrake * kFtLb * 4.0f;
        bool rear = axle == 1;
        if (!ctx.probes[i].loaded) {
            // Free wheel: torques only slow the spin; no drive torque.
            float sign = wheelAv_[i] > 0 ? 1.0f : wheelAv_[i] < 0 ? -1.0f : 0.0f;
            float avail = (ctx.brake * brakeSpec + (rear ? ctx.ebrake * ebrakeSpec : 0.0f)) * 1.2f;
            if ((ctx.brake > 0.0f || (rear && ctx.ebrake > 0.0f)) &&
                avail > std::abs(wheelAv_[i]) * 100.0f && avail > 1.0f) {
                locked_[i] = true;
                wheelAv_[i] = 0.0f;
            } else {
                locked_[i] = false;
                float torque =
                    -(ctx.brake * brakeSpec + (rear ? ctx.ebrake * ebrakeSpec : 0.0f)) * sign;
                angAcc_[i] = torque / 10.0f;
                wheelAv_[i] += angAcc_[i] * dt;
                if (avSign_[i] > 0 && wheelAv_[i] < 0) wheelAv_[i] = 0.0f;
                if (avSign_[i] < 0 && wheelAv_[i] > 0) wheelAv_[i] = 0.0f;
                if (wheelAv_[i] == 0.0f) avSign_[i] = 0;
                if (std::abs(wheelAv_[i]) > 1e-6f) avSign_[i] = wheelAv_[i] > 0 ? 1 : -1;
            }
            traction_[i] = 0.0f;
            slip_[i] = 0.0f;
            roadSpeed_[i] = fwdVel;
            fwdAccSmooth_[i] = 0.0f;
            continue;
        }
        float load = ctx.probes[i].load;
        float totalWheelTorque = ctx.driveTorque[i];
        if (std::abs(fwdVel) < 1.0f) {
            totalWheelTorque -= ctx.brake * load * fwdVel / radius;
            if (rear) {
                totalWheelTorque -= ctx.ebrake * load * fwdVel / radius;
                totalWheelTorque -= ctx.driveTorque[i] * ctx.ebrake;
            }
        } else {
            float sgn = wheelAv_[i] > 0 ? 1.0f : wheelAv_[i] < 0 ? -1.0f : 0.0f;
            totalWheelTorque -= ctx.brake * brakeSpec * sgn;
            if (rear) totalWheelTorque -= ctx.ebrake * ebrakeSpec * sgn;
        }
        float slipAngle = std::atan2(latVel, std::abs(fwdVel));
        float slipNow = wheelAv_[i] * radius - fwdVel;
        float fwdAccRaw = dt > 0 ? (fwdVel - roadSpeed_[i]) / dt : 0.0f;
        roadSpeed_[i] = fwdVel;
        fwdAccSmooth_[i] += (fwdAccRaw - fwdAccSmooth_[i]) * (1.0f - std::exp(-dt / 0.05f));
        float fwdAcc = fwdAccSmooth_[i];
        slip_[i] = slipNow;
        float pilot = 1.0f;
        if (rear && !locked_[i] && wheelAv_[i] >= 0.0f)
            pilot = 0.85f + 0.15f * ramp01(ctx.bodySpeed, 13.41f, 22.35f);
        float skid = std::sqrt(slipNow * slipNow + latVel * latVel);
        float dyn = 1.0f, groundFriction = 0.0f;
        bool wasLocked = locked_[i];
        if (skid > 1e-6f && (std::abs(fwdVel) > 1e-9f || std::abs(latVel) > 1e-9f)) {
            // Slide force uses the surface slide coefficient (binary
            // table +0x20; LATERAL_GRIP is the per-surface value), not
            // the car's dynamic grip.
            dyn = ctx.probes[i].latGrip * ctx.tractionBoost;
            groundFriction = load * dyn / skid;
            float lockSpec = params_.brakeLock[axle] * brakeSpec;
            float available =
                (ctx.brake * lockSpec + (rear ? ctx.ebrake * ebrakeSpec : 0.0f)) * 1.2f;
            if (available > groundFriction * radius + std::abs(wheelAv_[i]) * 100.0f) {
                locked_[i] = available > 1.0f;
                if (locked_[i]) wheelAv_[i] = 0.0f;
            } else {
                locked_[i] = false;
            }
            wasLocked = locked_[i];
        }
        float fx = 0.0f, fy = 0.0f;
        float prevTraction = traction_[i];
        // Lateral force from the slip-angle curve in every rolling
        // state, so cornering stiffness (and with it yaw damping)
        // survives into saturated cornering. Only a locked wheel
        // uses Coulomb friction against its slip velocity.
        float curve = lateralCurve(load, std::abs(slipAngle) * 57.29578f);
        float curveFy =
            -std::copysign(curve * params_.gripScale[axle] * ctx.gripBoost * pilot * 2500.0f,
                           latVel) *
            ctx.probes[i].latGrip;
        float fxGrip = totalWheelTorque / radius;
        if (!wasLocked) fxGrip += (angAcc_[i] * radius - fwdAcc) * 10.0f / radius;
        float fxSlide = groundFriction * slipNow;
        float fySlide = wasLocked ? -groundFriction * latVel : curveFy;
        if (ctx.bodySpeed < 0.447f && dyn > 0.1f) {
            fxSlide /= dyn;
            fySlide /= dyn;
        }
        if (!wasLocked && fxSlide * totalWheelTorque > 0.0f) {
            float cap = std::abs(totalWheelTorque) / radius;
            fxSlide = std::clamp(fxSlide, -cap, cap);
        }
        float gripW = wasLocked ? 0.0f : smooth01(prevTraction, 0.6f, 1.0f);
        fx = lerpF(fxSlide, fxGrip, gripW);
        fy = lerpF(fySlide, curveFy, gripW);
        // Tire lateral force falls off past the peak slip angle
        // instead of staying saturated at extreme angles, so a car
        // rotated far past its velocity direction stops being driven
        // around by the front tires.
        {
            float aDeg = std::abs(slipAngle) * 57.29578f;
            if (aDeg > 18.0f) fy *= std::clamp(1.0f - (aDeg - 18.0f) * 0.025f, 0.3f, 1.0f);
        }
        bool stretched = false;
        if (totalWheelTorque * fwdVel > 0.0f && !wasLocked) {
            fx *= 1.5f;
            stretched = true;
        }
        float driftFriction = rear ? rearDriftFriction : 1.0f;
        float muTotal = std::clamp(ctx.probes[i].muTotal, 0.05f, 2.0f);
        float maxF =
            load * muTotal * params_.gripScale[axle] * driftFriction * pilot * ctx.wheelGrip[i];
        if (rear) {
            // Handbrake rear-grip factor (binary 0x68ef10): boosts the rear
            // cap while sliding.
            float hb;
            if (ctx.ebrake > 0.5f && std::abs(bodySlipRad) < 0.34907f) {
                hb = 1.0f + std::abs(ctx.yawRate);
            } else {
                // Ramp endpoints are runtime-zero globals in the binary
                // (no writers found): ramp = speed/30.
                float ramp = ctx.bodySpeed / 30.0f;
                float f = std::min(ramp * std::abs(bodySlipRad) * rearDriftFriction, 0.35f);
                hb = 1.0f + std::abs(ctx.yawRate) + f;
            }
            maxF *= hb;
        }
        if (rear && !ctx.handbrake) {
            float boost =
                std::min(std::abs(bodySlipRad) * ctx.yawLimit * ctx.bodySpeed / 30.0f, 0.35f);
            maxF *= 1.0f + boost;
        }
        float tractionNow = 1.0f;
        float lenForce = std::sqrt(fx * fx + fy * fy);
        float allowedSlip = ctx.maxSlipSpeed;
        if (lenForce > maxF && lenForce > 0.001f) {
            float ratioF = maxF / lenForce;
            tractionNow = ratioF;
            fx *= ratioF;
            fy *= ratioF;
            allowedSlip = ratioF * ratioF * ctx.maxSlipSpeed;
        } else if (stretched) {
            fx /= 1.5f;
        }
        if (std::abs(slipNow) > allowedSlip && std::abs(slipNow) > 1e-9f)
            tractionNow *= allowedSlip / std::abs(slipNow);
        float tractionDelta = std::clamp(tractionNow - prevTraction, -10.0f * dt, 5.0f * dt);
        tractionNow = std::clamp(prevTraction + tractionDelta, 0.0f, 1.0f);
        traction_[i] = tractionNow;
        // Post-cap surface multipliers (binary order): Fx *= DRIVE_GRIP,
        // Fy *= LATERAL_GRIP, low-speed Fy scale, then coupling.
        fx *= ctx.probes[i].drvGrip;
        fy *= ctx.probes[i].latGrip;
        if (fwdVel <= 1.0f) {
            fy *= std::min(std::abs(latVel), 1.0f);
        }
        // Longitudinal/lateral coupling after the multipliers:
        // Fx -= sin(alpha) * Fy * k / surfLat, k in [0.85, 1.7] by drift.
        if (fwdVel > 1.0f) {
            float couplingK = 0.85f + 0.85f * std::min(rearIndex, 1.0f);
            fx -= std::sin(slipAngle) * fy * couplingK / std::max(ctx.probes[i].latGrip, 0.05f);
        }
        // Note: no rolling-resistance drag term in the original tire
        // functions (cruise drag is the aero helper); the RR field is
        // the surface brake coefficient above.
        if (wasLocked) {
            wheelAv_[i] = 0.0f;
            angAcc_[i] = 0.0f;
        } else {
            float acc = angAcc_[i];
            if (tractionNow < 1.0f) {
                float torque2 = (totalWheelTorque - fx * radius + lastTorque_[i]) * 0.5f;
                lastTorque_[i] = torque2;
                float eff = torque2 - wheelAv_[i] * 2.0f * ctx.probes[i].groundFriction;
                acc = eff / 10.0f - tractionNow * slipNow / (radius * dt);
            }
            acc = lerpF(acc, fwdAcc / radius, tractionNow);
            angAcc_[i] = acc;
            wheelAv_[i] += acc * dt;
            if (avSign_[i] > 0 && wheelAv_[i] < 0) wheelAv_[i] = 0.0f;
            if (avSign_[i] < 0 && wheelAv_[i] > 0) wheelAv_[i] = 0.0f;
            if (wheelAv_[i] == 0.0f) avSign_[i] = 0;
            if (std::abs(wheelAv_[i]) > 1e-6f) avSign_[i] = wheelAv_[i] > 0 ? 1 : -1;
        }
        // Tire forces act in the ground plane: project wheel axes onto
        // the contact normal plane (prevents roll feedback at angle).
        {
            core::Vec3 n = ctx.probes[i].normal;
            core::Vec3 fDir = wFwd - n * core::dot(wFwd, n);
            core::Vec3 lDir = wLat - n * core::dot(wLat, n);
            float fl = std::sqrt(core::dot(fDir, fDir));
            float ll = std::sqrt(core::dot(lDir, lDir));
            if (fl > 1e-6f) fDir = fDir * (1.0f / fl);
            if (ll > 1e-6f) lDir = lDir * (1.0f / ll);
            result.forces[i] = fDir * fx + lDir * fy;
        }
    }

    return result;
}

}  // namespace nfsmw::game
