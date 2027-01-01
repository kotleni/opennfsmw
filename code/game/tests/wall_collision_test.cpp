// SPDX-License-Identifier: GPL-2.0-only
// Slow-speed wall clipping regression suite for assets::resolveWallSlide.
//
// Loads real Punto tuning from a game directory (--game-dir, default
// "game") plus the real collision world, places the car on the
// drivable side of the barrier nearest the first garage spawn, and
// drives it into that barrier slowly (creep servo ~5 km/h, held
// against the wall), in reverse, angled, and steering into it, plus
// one fast approach. Every step asserts no footprint point ends up
// past the barrier plane. Regression covered: resolveWalls used to
// push the car 0.03 m INTO the wall on contact, after which the
// one-sided barrier side check skipped it for good and slow drives
// clipped straight through.

#include <algorithm>
#include <array>
#include <assets/collision.hpp>
#include <assets/vpak.hpp>
#include <cmath>
#include <core/math.hpp>
#include <format>
#include <fs/archive.hpp>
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
constexpr std::array<std::array<float, 2>, 8> kOffsets{{
    {2.1f, 0}, {-2.1f, 0}, {0, 0.95f}, {0, -0.95f},
    {1.9f, 0.85f}, {1.9f, -0.85f}, {-1.9f, 0.85f}, {-1.9f, -0.85f},
}};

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

bool finite(float x) { return std::isfinite(x); }

// Signed distance from a footprint point to the barrier plane when the
// point's projection falls inside the segment and its height is within
// the barrier's span; NaN otherwise (plane sign undefined there).
float signedToBarrier(const core::Vec3& p, const assets::CollisionBarrier& b) {
    float dx = b.b.x - b.a.x, dy = b.b.y - b.a.y;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-9f) return NAN;
    float u = ((p.x - b.a.x) * dx + (p.y - b.a.y) * dy) / len2;
    if (u < 0.0f || u > 1.0f) return NAN;
    if (p.z <= b.minZ || p.z >= b.maxZ) return NAN;
    return (p.x - b.a.x) * b.normal.x + (p.y - b.a.y) * b.normal.y;
}

float segmentDistance(const core::Vec3& p, const assets::CollisionBarrier& b, float* uOut = nullptr) {
    float dx = b.b.x - b.a.x, dy = b.b.y - b.a.y;
    float len2 = dx * dx + dy * dy;
    float u = len2 > 0.0f ? std::clamp(((p.x - b.a.x) * dx + (p.y - b.a.y) * dy) / len2, 0.0f, 1.0f)
                          : 0.0f;
    if (uOut) *uOut = u;
    return std::hypot(p.x - (b.a.x + dx * u), p.y - (b.a.y + dy * u));
}

core::Vec3 footprintPoint(const core::Vec3& origin, float yaw, const std::array<float, 2>& off,
                          float z) {
    float c = std::cos(yaw), s = std::sin(yaw);
    return {origin.x + c * off[0] + s * off[1], origin.y + s * off[0] - c * off[1], z};
}

struct ScenarioOutcome {
    float minSigned = 1e30f;
    float maxPen = 0.0f;
    bool fellOut = false;
    float finalSpeedKmh = 0.0f;
    core::Vec3 finalPos{};
};

// Drives with a creep-speed servo (throttle/brake to hold targetKmh;
// mode 1 = reverse servo), resolving walls exactly as
// DriveController does, and measures signed distance of every
// footprint point to the barrier plane after every step.
ScenarioOutcome runScenario(const game::VehicleParams& params, const assets::CollisionWorld& world,
                            const std::unordered_map<std::uint32_t, assets::SimSurface>& surfaces,
                            const assets::CollisionBarrier& barrier, const core::Vec3& start,
                            float yaw, float targetKmh, float steer, int mode, float seconds) {
    game::ArcadeVehicle vehicle;
    vehicle.setParams(params);
    vehicle.reset(start, yaw);
    const game::ArcadeVehicle::GroundFn groundFn =
        [&world, &surfaces](float x, float y, float ceiling) -> std::optional<game::WheelGround> {
        if (auto g = assets::sampleGround(world, x, y, ceiling)) {
            game::WheelGround out;
            out.height = g->height;
            out.normal = g->normal;
            if (auto it = surfaces.find(g->surfaceHash); it != surfaces.end()) {
                out.lateralGrip = it->second.lateralGrip;
                out.driveGrip = it->second.driveGrip;
                out.rollingResistance = it->second.rollingResistance;
                out.groundFriction = it->second.groundFriction;
                out.muTotal = it->second.muTotal;
            }
            return out;
        }
        return std::nullopt;
    };
    ScenarioOutcome out;
    const int steps = static_cast<int>(std::round(seconds / kDt));
    for (int i = 0; i < steps; ++i) {
        core::Vec3 prevPos = vehicle.state().position;
        float prevYaw = vehicle.state().yaw;
        game::VehicleInput in;
        in.steer = steer;
        float kmh = vehicle.speedKmh();
        if (mode == 1) {
            in.brake = kmh < targetKmh ? 0.5f : 0.15f;
        } else {
            in.throttle = std::clamp(0.30f + (targetKmh - kmh) * 0.08f, 0.0f, 0.8f);
            if (kmh > targetKmh + 3.0f) in.brake = 0.2f;
        }
        vehicle.update(kDt, in, groundFn);
        const game::VehicleState& moved = vehicle.state();
        if (auto resolved = assets::resolveWallSlide(world, prevPos, prevYaw, moved.position,
                                                     moved.yaw, kOffsets)) {
            vehicle.setPosition(resolved->position);
            vehicle.applyWallImpact(resolved->normal);
        }
        const game::VehicleState& st = vehicle.state();
        for (float h : {0.35f, 0.95f}) {
            for (const auto& off : kOffsets) {
                float s = signedToBarrier(footprintPoint(st.position, st.yaw, off, st.position.z + h),
                                          barrier);
                if (!std::isnan(s)) {
                    out.minSigned = std::min(out.minSigned, s);
                    out.maxPen = std::max(out.maxPen, -s);
                }
            }
        }
        if (st.fellOut || st.position.z < -40.0f ||
            !finite(st.position.x) || !finite(st.position.y) || !finite(st.position.z)) {
            out.fellOut = true;
            break;
        }
    }
    out.finalPos = vehicle.state().position;
    out.finalSpeedKmh = vehicle.speedKmh();
    return out;
}

void checkScenario(Suite& suite, const char* label, const ScenarioOutcome& out) {
    const bool contact = out.minSigned < 0.05f;
    const bool ok = contact && out.maxPen <= 0.002f && !out.fellOut && finite(out.finalPos.x) &&
                    finite(out.finalPos.y) && finite(out.finalPos.z);
    suite.expect(ok, label,
                 std::format("minSigned={:.4f}m maxPenetration={:.4f}m contact={} fellOut={} "
                             "finalPos=({:.1f},{:.1f},{:.1f}) finalSpeed={:.1f}km/h",
                             out.minSigned == 1e30f ? NAN : out.minSigned, out.maxPen,
                             contact ? "yes" : "no", out.fellOut ? "yes" : "no", out.finalPos.x,
                             out.finalPos.y, out.finalPos.z, out.finalSpeedKmh));
}

}  // namespace

int main(int argc, char** argv) {
    std::string gameDir = "game";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--game-dir" && i + 1 < argc) {
            gameDir = argv[++i];
        } else if (arg.rfind("--game-dir=", 0) == 0) {
            gameDir = arg.substr(std::string("--game-dir=").size());
        } else if (arg == "-h" || arg == "--help") {
            std::cout << "usage: wall_collision_test [--game-dir <path>]  (default game)\n";
            return 0;
        } else {
            std::cerr << "wall_collision_test: unknown argument '" << arg << "'\n"
                      << "usage: wall_collision_test [--game-dir <path>]  (default game)\n";
            return 2;
        }
    }

    Suite suite;
    auto fs = fs::createLooseFileSystem(gameDir);
    auto attr = fs->read("GLOBAL/attributes.bin");
    auto gp = fs->read("GLOBAL/gameplay.bin");
    if (!attr || !gp) {
        suite.expect(false, "load/attributes",
                     std::format("GLOBAL/attributes.bin or gameplay.bin not found under '{}'",
                                 gameDir));
        return suite.summary();
    }
    auto tuning = assets::loadCarTuning(*attr, "punto");
    if (!tuning || !tuning->found) {
        suite.expect(false, "load/punto_tuning", "loadCarTuning(attributes, \"punto\") not found");
        return suite.summary();
    }
    // Field mapping mirrors code/app/src/drive.cpp (see manoeuvre_test).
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

    auto archive = fs::openArchive(*fs, "TRACKS/STREAML2RA.BUN");
    if (!archive) {
        suite.expect(false, "load/collision_archive", "TRACKS/STREAML2RA.BUN not found");
        return suite.summary();
    }
    assets::CollisionWorld world = assets::loadCollisionWorld(*archive);
    suite.expect(world.packCount > 0 && !world.barriers.empty(), "load/collision_world",
                 std::format("packs={} tris={} barriers={}", world.packCount,
                             world.triangles.size(), world.barriers.size()));

    auto garage = assets::loadFirstGarageSpawn(*gp, *attr);
    if (!garage) {
        suite.expect(false, "load/garage_spawn", "loadFirstGarageSpawn not found");
        return suite.summary();
    }
    core::Vec3 spawn = garage->position;
    if (auto g = assets::sampleGround(world, spawn.x, spawn.y, spawn.z + 3.0f)) spawn.z = g->height;

    // Target: barrier nearest the garage spawn on whose drivable side
    // the spawn lies with clearance (segment distance > 3 m).
    const assets::CollisionBarrier* barrier = nullptr;
    float barrierDist = 1e30f;
    for (const auto& b : world.barriers) {
        float sd = (spawn.x - b.a.x) * b.normal.x + (spawn.y - b.a.y) * b.normal.y;
        float d = segmentDistance(spawn, b);
        if (sd > 3.0f && d < barrierDist) {
            barrierDist = d;
            barrier = &b;
        }
    }
    suite.expect(barrier != nullptr, "load/target_barrier",
                 barrier ? std::format("distFromSpawn={:.2f}m normal=({:.3f},{:.3f}) flags={:#x}",
                                       barrierDist, barrier->normal.x, barrier->normal.y,
                                       barrier->flags)
                         : "no qualifying barrier near garage spawn");
    if (!barrier) return suite.summary();

    float u = 0.0f;
    (void)segmentDistance(spawn, *barrier, &u);
    core::Vec3 closest{barrier->a.x + (barrier->b.x - barrier->a.x) * u,
                       barrier->a.y + (barrier->b.y - barrier->a.y) * u, spawn.z};
    auto startAt = [&](float distAlongNormal) {
        core::Vec3 s{closest.x + barrier->normal.x * distAlongNormal,
                     closest.y + barrier->normal.y * distAlongNormal, spawn.z};
        if (auto g = assets::sampleGround(world, s.x, s.y, spawn.z + 10.0f)) s.z = g->height;
        return s;
    };
    // Same, from the segment midpoint (the angled approach slides
    // along the wall and would run off the end from the spawn-side
    // closest point).
    auto startAtMid = [&](float distAlongNormal) {
        core::Vec3 s{(barrier->a.x + barrier->b.x) * 0.5f + barrier->normal.x * distAlongNormal,
                     (barrier->a.y + barrier->b.y) * 0.5f + barrier->normal.y * distAlongNormal,
                     spawn.z};
        if (auto g = assets::sampleGround(world, s.x, s.y, spawn.z + 10.0f)) s.z = g->height;
        return s;
    };
    const float intoWallYaw = std::atan2(-barrier->normal.y, -barrier->normal.x);

    checkScenario(suite, "wall/creep_headon",
                  runScenario(params, world, surfaces, *barrier, startAt(7.0f), intoWallYaw, 5.0f,
                              0.0f, 0, 20.0f));
    checkScenario(suite, "wall/creep_reverse",
                  runScenario(params, world, surfaces, *barrier, startAt(7.0f),
                              std::atan2(barrier->normal.y, barrier->normal.x), 5.0f, 0.0f, 1,
                              20.0f));
    checkScenario(suite, "wall/creep_steer_into_wall",
                  runScenario(params, world, surfaces, *barrier, startAt(3.4f), intoWallYaw, 5.0f,
                              1.0f, 0, 20.0f));
    checkScenario(suite, "wall/creep_angled",
                  runScenario(params, world, surfaces, *barrier, startAtMid(7.0f),
                              intoWallYaw + 0.7f, 5.0f, 0.0f, 0, 20.0f));
    checkScenario(suite, "wall/fast_approach",
                  runScenario(params, world, surfaces, *barrier, startAt(25.0f), intoWallYaw, 60.0f,
                              0.0f, 0, 10.0f));
    return suite.summary();
}
