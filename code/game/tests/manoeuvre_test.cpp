// SPDX-License-Identifier: GPL-2.0-only
// Driving manoeuvre regression suite for game::ArcadeVehicle.
//
// Loads real Punto tuning and simsurface data from a game directory
// (--game-dir, default "game") and runs flat-ground scenarios per
// surface. The Punto field mapping into VehicleParams mirrors
// code/app/src/drive.cpp. Measured baselines (real tuning, --game-dir
// game, first run) are recorded per scenario below; tolerances are
// generous so legitimate physics changes do not trip them, only
// regressions in behaviour do.
//
// Baselines (Punto, real surfaces; update on intentional physics changes):
// straight-line 5s: asphalt 119.2km/h/86.2m, grass 17.2/12.0,
// sand 44.5/30.9, golf_green 12.4/8.6
// brake dive: 110.0->18.3km/h in 1.5s, minPitch -0.0106rad
// steady turn: 92.1km/h entry, maxAbsRoll 0.0124rad,
// finalYawRate 0.537rad/s, finalSpeed 117.3km/h
// landing: finalZ 0.000m (minZ -0.190m), pitch -0.0011rad,
// roll 0.0000rad, grounded, x drift +3.7m
// handbrake drift: 90.2km/h entry, peakAbsYawRate 1.600rad/s,
// peakDrift 1.00, finalDrift 0.00, finalSpeed 30.2km/h
// coast-down 5s: asphalt 100.2->14.5km/h (drop 85.6),
// grass 100.2->81.0km/h (drop 19.1)
// Known failure: coast_down/grass_slower FAILS (grass final >> asphalt
// final). rollingResistance is stored in Probe but unused by the tire
// model, and the muTotal ellipse cap (grass 0.13 vs asphalt 0.82) caps
// grass engine-braking force, so grass coasts down far slower than
// asphalt despite RR=6. Straight-line grass/golf speeds above show the
// same cap (grass tops out near 51km/h under its own power).

#include <algorithm>
#include <assets/vpak.hpp>
#include <cmath>
#include <cstdint>
#include <format>
#include <fs/file_system.hpp>
#include <game/vehicle.hpp>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace nfsmw;

constexpr float kDt = 1.0f / 60.0f;

struct Suite {
    int passed = 0;
    int failed = 0;
    void expect(bool ok, const std::string& label, const std::string& detail) {
        std::cout << std::format("[{}] {}: {}\n", ok ? "PASS" : "FAIL", label, detail);
        if (ok)
            ++passed;
        else
            ++failed;
    }
    int summary() {
        std::cout << std::format("SUMMARY: {} passed, {} failed ({} checks) -> {}\n", passed,
                                 failed, passed + failed, failed == 0 ? "PASS" : "FAIL");
        return failed == 0 ? 0 : 1;
    }
};

// Required surfaces; knownHash is the fallback collection key .
struct NamedSurface {
    const char* name;
    std::uint32_t knownHash;
};
constexpr NamedSurface kNamedSurfaces[] = {
    {"asphalt", 0x19db2f1eu},
    {"grass", 0x772fb736u},
    {"sand", 0x999acd78u},
    {"golf_green", 0xa3840311u},
};

// Resolves a simsurface by vltHash(name), falling back to the known
// collection key. On success outHash is the key actually found.
bool resolveSurface(const std::unordered_map<std::uint32_t, assets::SimSurface>& surfaces,
                    const NamedSurface& named, assets::SimSurface& out, std::uint32_t& outHash) {
    const std::uint32_t byName = assets::vltHash(named.name);
    if (auto it = surfaces.find(byName); it != surfaces.end()) {
        out = it->second;
        outHash = byName;
        return true;
    }
    if (auto it = surfaces.find(named.knownHash); it != surfaces.end()) {
        out = it->second;
        outHash = named.knownHash;
        return true;
    }
    return false;
}

game::WheelGround wheelGroundFrom(const assets::SimSurface& surf) {
    game::WheelGround g;
    g.height = 0.0f;
    g.normal = core::Vec3{0, 0, 1};
    g.lateralGrip = surf.lateralGrip;
    g.driveGrip = surf.driveGrip;
    g.rollingResistance = surf.rollingResistance;
    g.groundFriction = surf.groundFriction;
    g.muTotal = surf.muTotal;
    return g;
}

game::ArcadeVehicle::GroundFn groundFnFor(const assets::SimSurface& surf) {
    const game::WheelGround g = wheelGroundFrom(surf);
    return [g](float, float, float) { return std::optional<game::WheelGround>{g}; };
}

game::ArcadeVehicle makeVehicle(const game::VehicleParams& params, float startZ) {
    game::ArcadeVehicle v;
    v.setParams(params);
    v.reset(core::Vec3{0.0f, 0.0f, startZ}, 0.0f);
    return v;
}

// Runs fixed-step updates; onStep (if given) runs after each step.
template <typename OnStep>
void runSeconds(game::ArcadeVehicle& v, float seconds, const game::VehicleInput& in,
                const game::ArcadeVehicle::GroundFn& groundFn, OnStep&& onStep) {
    const int steps = static_cast<int>(std::round(seconds / kDt));
    for (int i = 0; i < steps; ++i) {
        v.update(kDt, in, groundFn);
        onStep(v);
    }
}
void runSeconds(game::ArcadeVehicle& v, float seconds, const game::VehicleInput& in,
                const game::ArcadeVehicle::GroundFn& groundFn) {
    runSeconds(v, seconds, in, groundFn, [](const game::ArcadeVehicle&) {});
}

// Full-throttle until target speed or timeout; returns whether reached.
bool accelerateTo(game::ArcadeVehicle& v, const game::ArcadeVehicle::GroundFn& groundFn,
                  float targetKmh, float maxSeconds, float throttle = 1.0f) {
    game::VehicleInput in;
    in.throttle = throttle;
    const int steps = static_cast<int>(std::round(maxSeconds / kDt));
    for (int i = 0; i < steps; ++i) {
        v.update(kDt, in, groundFn);
        if (v.speedKmh() >= targetKmh) return true;
    }
    return v.speedKmh() >= targetKmh;
}

bool finite(float x) { return std::isfinite(x); }

// (a) Straight-line 5s full throttle per surface.
void straightLine(Suite& suite, const game::VehicleParams& params,
                  const std::vector<const NamedSurface*>& order,
                  const std::unordered_map<std::string, assets::SimSurface>& resolved) {
    for (const NamedSurface* named : order) {
        const auto& surf = resolved.at(named->name);
        game::ArcadeVehicle v = makeVehicle(params, 0.0f);
        game::VehicleInput in;
        in.throttle = 1.0f;
        runSeconds(v, 5.0f, in, groundFnFor(surf));
        const auto& st = v.state();
        const float dist = std::hypot(st.position.x, st.position.y);
        const float speed = v.speedKmh();
        const bool ok = finite(speed) && finite(dist) && speed >= 5.0f && dist >= 2.0f &&
                        st.grounded;
        suite.expect(ok, std::format("straight_line/{}", named->name),
                     std::format("speed5s={:.1f}km/h distance={:.1f}m pos=({:.1f},{:.1f}) "
                                 "grounded={} wheelsOnGround={}",
                                 speed, dist, st.position.x, st.position.y,
                                 st.grounded ? "yes" : "no", st.wheelsOnGround));
    }
}

// (b) Brake dive: accelerate to ~110 km/h, brake 1.5s, min pitch in (-0.05, 0).
void brakeDive(Suite& suite, const game::VehicleParams& params, const assets::SimSurface& asphalt) {
    game::ArcadeVehicle v = makeVehicle(params, 0.0f);
    const auto groundFn = groundFnFor(asphalt);
    const bool reached = accelerateTo(v, groundFn, 110.0f, 15.0f);
    const float speedBefore = v.speedKmh();
    game::VehicleInput in;
    in.brake = 1.0f;
    float minPitch = 1e30f;
    runSeconds(v, 1.5f, in, groundFn,
               [&](const game::ArcadeVehicle& veh) { minPitch = std::min(minPitch, veh.state().pitchRad); });
    const float speedAfter = v.speedKmh();
    const bool ok = finite(minPitch) && minPitch < 0.0f && minPitch > -0.05f &&
                    speedAfter < speedBefore - 1.0f;
    suite.expect(ok, "brake_dive",
                 std::format("reached110={} speedBefore={:.1f}km/h minPitch={:.4f}rad "
                             "finalPitch={:.4f}rad speedAfter={:.1f}km/h",
                             reached ? "yes" : "no", speedBefore, minPitch, v.state().pitchRad,
                             speedAfter));
}

// (c) Steady turn: throttle 0.7 for 5s, then steer 0.6 for 3s.
// Max |rollRad| must stay < 0.15 rad; final yawRate finite (and turning).
void steadyTurn(Suite& suite, const game::VehicleParams& params,
                const assets::SimSurface& asphalt) {
    game::ArcadeVehicle v = makeVehicle(params, 0.0f);
    const auto groundFn = groundFnFor(asphalt);
    game::VehicleInput in;
    in.throttle = 0.7f;
    runSeconds(v, 5.0f, in, groundFn);
    const float speedBefore = v.speedKmh();
    in.steer = 0.6f;
    float maxAbsRoll = 0.0f;
    runSeconds(v, 3.0f, in, groundFn, [&](const game::ArcadeVehicle& veh) {
        maxAbsRoll = std::max(maxAbsRoll, std::abs(veh.state().rollRad));
    });
    const auto& st = v.state();
    const bool ok = finite(maxAbsRoll) && maxAbsRoll < 0.15f && finite(st.yawVelocity) &&
                    std::abs(st.yawVelocity) > 0.05f && finite(st.rollRad);
    suite.expect(ok, "steady_turn",
                 std::format("speedBeforeTurn={:.1f}km/h maxAbsRoll={:.4f}rad finalRoll={:.4f}rad "
                             "finalYawRate={:.3f}rad/s finalSpeed={:.1f}km/h grounded={}",
                             speedBefore, maxAbsRoll, st.rollRad, st.yawVelocity, v.speedKmh(),
                             st.grounded ? "yes" : "no"));
}

// (d) Landing: spawn 2m above flat ground, settle 5s with no input.
void landing(Suite& suite, const game::VehicleParams& params, const assets::SimSurface& asphalt) {
    game::ArcadeVehicle v = makeVehicle(params, 2.0f);
    const auto groundFn = groundFnFor(asphalt);
    const game::VehicleInput in;
    float minZ = 1e30f;
    runSeconds(v, 5.0f, in, groundFn, [&](const game::ArcadeVehicle& veh) {
        minZ = std::min(minZ, veh.state().position.z);
    });
    const auto& st = v.state();
    const bool ok = finite(st.position.z) && std::abs(st.position.z) < 0.1f &&
                    std::abs(st.pitchRad) < 0.02f && std::abs(st.rollRad) < 0.02f && st.grounded;
    suite.expect(ok, "landing",
                 std::format("finalZ={:.3f}m minZ={:.3f}m pitch={:.4f}rad roll={:.4f}rad "
                             "grounded={} wheelsOnGround={} pos=({:.1f},{:.1f})",
                             st.position.z, minZ, st.pitchRad, st.rollRad,
                             st.grounded ? "yes" : "no", st.wheelsOnGround, st.position.x,
                             st.position.y));
}

// (e) Handbrake drift: accelerate, then steer 1.0 + handbrake (throttle 0.4) 2s.
void handbrakeDrift(Suite& suite, const game::VehicleParams& params,
                    const assets::SimSurface& asphalt) {
    game::ArcadeVehicle v = makeVehicle(params, 0.0f);
    const auto groundFn = groundFnFor(asphalt);
    const bool reached = accelerateTo(v, groundFn, 90.0f, 10.0f);
    const float speedBefore = v.speedKmh();
    game::VehicleInput in;
    in.throttle = 0.4f;
    in.steer = 1.0f;
    in.handbrake = true;
    float peakAbsYaw = 0.0f;
    float peakDrift = 0.0f;
    runSeconds(v, 2.0f, in, groundFn, [&](const game::ArcadeVehicle& veh) {
        peakAbsYaw = std::max(peakAbsYaw, std::abs(veh.state().yawVelocity));
        peakDrift = std::max(peakDrift, veh.driftFactor());
    });
 // Drift factor is a during-the-manoeuvre state: it decays once
 // bodySpeed falls below the 13.4 m/s drift threshold, so peak (not
 // final) drift is what must exceed 0.5. Final drift is reported.
    const bool ok = finite(peakAbsYaw) && peakAbsYaw > 0.3f && finite(peakDrift) &&
                    peakDrift > 0.5f;
    suite.expect(ok, "handbrake_drift",
                 std::format("reached90={} speedBefore={:.1f}km/h peakAbsYawRate={:.3f}rad/s "
                             "finalYawRate={:.3f}rad/s peakDrift={:.2f} finalDrift={:.2f} "
                             "finalSpeed={:.1f}km/h",
                             reached ? "yes" : "no", speedBefore, peakAbsYaw,
                             v.state().yawVelocity, peakDrift, v.driftFactor(), v.speedKmh()));
}

// (f) Coast-down: from 100 km/h, no input, 5s, per surface. Both runs
// launch on asphalt to 100 km/h (identical speed/gear/rpm at the switch)
// so only the coasting surface differs; grass cannot reach 100 km/h
// under its own power (muTotal cap), which straight_line shows.
struct CoastResult {
    bool reached = false;
    float startSpeed = 0.0f;
    float finalSpeed = 0.0f;
};
CoastResult coastDown(const game::VehicleParams& params, const assets::SimSurface& launch,
                      const assets::SimSurface& coast) {
    game::ArcadeVehicle v = makeVehicle(params, 0.0f);
    CoastResult r;
    r.reached = accelerateTo(v, groundFnFor(launch), 100.0f, 15.0f);
    r.startSpeed = v.speedKmh();
    runSeconds(v, 5.0f, game::VehicleInput{}, groundFnFor(coast));
    r.finalSpeed = v.speedKmh();
    return r;
}
void coastDownCheck(Suite& suite, const game::VehicleParams& params,
                    const assets::SimSurface& asphalt, const assets::SimSurface& grass) {
    const CoastResult a = coastDown(params, asphalt, asphalt);
    const CoastResult g = coastDown(params, asphalt, grass);
    const float dropA = a.startSpeed - a.finalSpeed;
    const float dropG = g.startSpeed - g.finalSpeed;
    suite.expect(finite(dropA) && finite(dropG) && dropA > 1.0f && dropG > 1.0f, "coast_down/drop",
                 std::format("asphalt {:.1f}->{:.1f}km/h (drop {:.1f}, reached100={}) "
                             "grass {:.1f}->{:.1f}km/h (drop {:.1f}, reached100={})",
                             a.startSpeed, a.finalSpeed, dropA, a.reached ? "yes" : "no",
                             g.startSpeed, g.finalSpeed, dropG, g.reached ? "yes" : "no"));
    suite.expect(finite(g.finalSpeed) && finite(a.finalSpeed) && g.finalSpeed < a.finalSpeed,
                 "coast_down/grass_slower",
                 std::format("grassFinal={:.1f}km/h < asphaltFinal={:.1f}km/h",
                             g.finalSpeed, a.finalSpeed));
}

} // namespace

int main(int argc, char** argv) {
    std::string gameDir = "game";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--game-dir" && i + 1 < argc) {
            gameDir = argv[++i];
        } else if (arg.rfind("--game-dir=", 0) == 0) {
            gameDir = arg.substr(std::string("--game-dir=").size());
        } else if (arg == "-h" || arg == "--help") {
            std::cout << "usage: manoeuvre_test [--game-dir <path>]  (default game)\n";
            return 0;
        } else {
            std::cerr << "manoeuvre_test: unknown argument '" << arg << "'\n"
                      << "usage: manoeuvre_test [--game-dir <path>]  (default game)\n";
            return 2;
        }
    }

    Suite suite;
    auto fs = fs::createLooseFileSystem(gameDir);
    auto attr = fs->read("GLOBAL/attributes.bin");
    if (!attr) {
        suite.expect(false, "load/attributes",
                     std::format("GLOBAL/attributes.bin not found under '{}'", gameDir));
        return suite.summary();
    }
    auto tuning = assets::loadCarTuning(*attr, "punto");
    if (!tuning || !tuning->found) {
        suite.expect(false, "load/punto_tuning", "loadCarTuning(attributes, \"punto\") not found");
        return suite.summary();
    }
 // Field mapping mirrors code/app/src/drive.cpp (makeVehicle params).
    game::VehicleParams params;
    params.massKg = tuning->massKg;
    params.torqueCurve = tuning->torqueCurve;
    params.idleRpm = tuning->idleRpm;
    params.redLineRpm = tuning->redLineRpm;
    params.maxRpm = tuning->maxRpm;
    params.flywheelMass = tuning->flywheelMass;
    params.engineBraking = tuning->engineBraking;
    params.gearRatios = tuning->gearRatios;
    params.gearEfficiency = tuning->gearEfficiency;
    params.finalGear = tuning->finalGear;
    params.differential = tuning->differential;
    params.torqueSplit = tuning->torqueSplit;
    params.torqueConverter = tuning->torqueConverter;
    params.clutchSlip = tuning->clutchSlip;
    params.shiftSpeed = tuning->shiftSpeed;
    params.wheelBase = tuning->wheelBase;
    params.frontAxle = tuning->frontAxle;
    params.frontWeightBias = tuning->frontWeightBias;
    params.trackWidth = tuning->trackWidth;
    params.dragCoefficient = tuning->dragCoefficient;
    params.aeroCoefficient = tuning->aeroCoefficient;
    params.aeroCg = tuning->aeroCg;
    params.travel = tuning->travel;
    params.rideHeight = tuning->rideHeight;
    params.springStiffness = tuning->springStiffness;
    params.springProgression = tuning->springProgression;
    params.shockStiffness = tuning->shockStiffness;
    params.shockExtStiffness = tuning->shockExtStiffness;
    params.shockValving = tuning->shockValving;
    params.shockDigression = tuning->shockDigression;
    params.shockBlowout = tuning->shockBlowout;
    params.swaybarStiffness = tuning->swaybarStiffness;
    params.rollCenter = tuning->rollCenter;
    params.rimSize = tuning->rimSize;
    params.sectionWidth = tuning->sectionWidth;
    params.aspectRatio = tuning->aspectRatio;
    params.gripScale = tuning->gripScale;
    params.staticGrip = tuning->staticGrip;
    params.dynamicGrip = tuning->dynamicGrip;
    params.steeringFactor = tuning->steeringFactor;
    params.yawControl = tuning->yawControl;
    params.yawSpeed = tuning->yawSpeed;
    params.brakes = tuning->brakes;
    params.ebrake = tuning->ebrake;
    params.brakeLock = tuning->brakeLock;
    params.gravity = tuning->gravity;
    params.wallFriction = (tuning->wallFriction[0] + tuning->wallFriction[1]) * 0.5f;
    params.wallRestitution = tuning->objElasticityZ;
    params.tireOffsets = tuning->tireOffsets;

    const auto surfaces = assets::loadSimSurfaces(*attr);
    std::unordered_map<std::string, assets::SimSurface> resolved;
    std::vector<const NamedSurface*> order;
    bool allFound = true;
    for (const NamedSurface& named : kNamedSurfaces) {
        order.push_back(&named);
        assets::SimSurface surf;
        std::uint32_t hash = 0;
        const bool found = resolveSurface(surfaces, named, surf, hash);
        allFound = allFound && found;
        suite.expect(found, std::format("load/surface/{}", named.name),
                     found ? std::format("hash={:#x} LAT={:.3f} DRV={:.3f} RR={:.3f} GF={:.3f} "
                                         "muTotal={:.3f} vltHash(name)={:#x} known={:#x}",
                                         hash, surf.lateralGrip, surf.driveGrip,
                                         surf.rollingResistance, surf.groundFriction, surf.muTotal,
                                         assets::vltHash(named.name), named.knownHash)
                           : std::format("not in loadSimSurfaces ({} entries)", surfaces.size()));
        if (found) resolved[named.name] = surf;
    }
    std::cout << std::format("setup: gameDir={} car=punto mass={:.0f}kg surfacesLoaded={}\n",
                             gameDir, params.massKg, surfaces.size());
    if (!allFound) return suite.summary();

    const assets::SimSurface& asphalt = resolved.at("asphalt");
    straightLine(suite, params, order, resolved);
    brakeDive(suite, params, asphalt);
    steadyTurn(suite, params, asphalt);
    landing(suite, params, asphalt);
    handbrakeDrift(suite, params, asphalt);
    coastDownCheck(suite, params, asphalt, resolved.at("grass"));
    return suite.summary();
}
