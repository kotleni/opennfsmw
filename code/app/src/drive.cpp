// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive.hpp>
#include <app/light_materials.hpp>
#include <assets/geometry.hpp>
#include <assets/track_height.hpp>
#include <assets/vpak.hpp>
#include <audio/audio_engine.hpp>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>
#include <numbers>

namespace nfsmw::app {
namespace {

game::VehicleInput readInput(const platform::IWindow& window) {
    game::VehicleInput in;
    in.throttle =
        (window.isKeyDown(platform::Key::W) || window.isKeyDown(platform::Key::Up)) ? 1.0f : 0.0f;
    in.brake =
        (window.isKeyDown(platform::Key::S) || window.isKeyDown(platform::Key::Down)) ? 1.0f : 0.0f;
    in.steer =
        ((window.isKeyDown(platform::Key::A) || window.isKeyDown(platform::Key::Left)) ? 1.0f
                                                                                       : 0.0f) -
        ((window.isKeyDown(platform::Key::D) || window.isKeyDown(platform::Key::Right)) ? 1.0f
                                                                                        : 0.0f);
    in.handbrake = window.isKeyDown(platform::Key::Space);
    return in;
}

// Sweeps the car footprint from prevPose to its current pose against
// walls/barriers and slides it along the first contact found.
void resolveWalls(game::ArcadeVehicle& vehicle, const assets::CollisionWorld& world,
                  const core::Vec3& prevPos, float prevYaw) {
    const core::Vec3& target = vehicle.state().position;
    float yaw = vehicle.state().yaw;
    auto pointAt = [](const core::Vec3& origin, float heading, float fOff, float rOff, float z) {
        float c = std::cos(heading), s = std::sin(heading);
        return core::Vec3{origin.x + c * fOff + s * rOff, origin.y + s * fOff - c * rOff, z};
    };
    static constexpr float kOffsets[8][2] = {{2.1f, 0},      {-2.1f, 0},     {0, 0.95f},
                                             {0, -0.95f},    {1.9f, 0.85f},  {1.9f, -0.85f},
                                             {-1.9f, 0.85f}, {-1.9f, -0.85f}};
    std::optional<assets::SegmentSample> best;
    for (float h : {0.35f, 0.95f}) {
        for (const auto& off : kOffsets) {
            core::Vec3 from = pointAt(prevPos, prevYaw, off[0], off[1], prevPos.z + h);
            core::Vec3 to = pointAt(target, yaw, off[0], off[1], prevPos.z + h);
            if (auto hit = assets::sampleWallSegment(world, from, to);
                hit && (!best || hit->t < best->t))
                best = hit;
        }
    }
    if (!best) return;
    core::Vec2 nrm{best->normal.x, best->normal.y};
    float len = std::sqrt(nrm.x * nrm.x + nrm.y * nrm.y);
    if (len < 0.1f) return;
    nrm.x /= len;
    nrm.y /= len;
    core::Vec2 disp{target.x - prevPos.x, target.y - prevPos.y};
    float t = std::clamp(best->t, 0.0f, 1.0f);
    core::Vec2 atHit{prevPos.x + disp.x * t, prevPos.y + disp.y * t};
    core::Vec2 remaining{disp.x * (1.0f - t), disp.y * (1.0f - t)};
    float rn = remaining.x * nrm.x + remaining.y * nrm.y;
    if (rn < 0.0f) {
        remaining.x -= nrm.x * rn;
        remaining.y -= nrm.y * rn;
    }
    core::Vec3 resolved{atHit.x + remaining.x - nrm.x * 0.03f,
                        atHit.y + remaining.y - nrm.y * 0.03f,
                        prevPos.z + (target.z - prevPos.z) * t};
    vehicle.setPosition(resolved);
    vehicle.applyWallImpact(nrm);
}

// simsurface Aud_Skid_Type: 1 = grass/dirt-like skid loop, 0 = road-like
// (hashes probed from attributes.bin; grip fallback for unknown hashes).
bool skidIsLoose(std::uint32_t hash,
                 const std::unordered_map<std::uint32_t, assets::SimSurface>& surfaces) {
    static constexpr std::uint32_t kLooseSkidHashes[] = {
        0x772fb736, 0xd929e923, 0x999acd78, 0xc1c577d6, 0x3010962f, 0xef405bc5,
        0x4511499e, 0x3e25caab, 0x1a20e734, 0xa3840311, 0x58ec09dd, 0x93399738};
    for (std::uint32_t loose : kLooseSkidHashes)
        if (loose == hash) return true;
    auto it = surfaces.find(hash);
    return it != surfaces.end() &&
           (it->second.lateralGrip < 0.8f || it->second.rollingResistance > 2.0f);
}

void loadDriveLoop(fs::IFileSystem& fs, audio::IAudioEngine& audio, audio::LoopVoice voice,
                   const char* path) {
    auto data = fs.read(path);
    if (!data) {
        core::logWarn(std::format("audio: drive loop asset missing: {}", path));
        return;
    }
    audio.loadLoop(voice, *data);  // warns itself while the EA codec is unimplemented
    audio.startLoop(voice);
}

}  // namespace

bool DriveController::init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
                           const std::string& textureSubstring, bool showDamage) {
    fsForEnv_ = &fs;
    if (!trackViewer_.initTrack(fs, renderer)) return false;
    if (!carViewer_.init(fs, renderer, car, textureSubstring, showDamage)) return false;
    // Real tuning from attributes.bin when available (VPAK).
    if (auto attr = fs.read("GLOBAL/attributes.bin")) {
        surfaces_ = assets::loadSimSurfaces(*attr);
        std::string lower = car;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (auto tuning = assets::loadCarTuning(*attr, lower); tuning && tuning->found) {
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
            vehicle_.setParams(params);
            idleRpm_ = tuning->idleRpm;
            redLineRpm_ = tuning->redLineRpm;
            float peak = 0.0f;
            for (float t : tuning->torqueCurve) peak = std::max(peak, t);
            core::logInfo(
                std::format("drive: tuning {} mass={:.0f}kg peakTorque={:.0f} wheelBase={:.2f}m "
                            "gears={} surfaces={}",
                            car, tuning->massKg, peak, tuning->wheelBase, tuning->gearRatios.size(),
                            surfaces_.size()));
        }
    }
    active_ = true;
    if (audioEngine_) {
        // Per-car CAR_NN bank mapping is not in attributes.bin; CAR_00 is
        // the placeholder candidate until the MUS/ABK codec lands.
        loadDriveLoop(fs, *audioEngine_, audio::LoopVoice::Engine,
                      "SOUND/ENGINE/CAR_00_ENG_MB_EE.abk");
        loadDriveLoop(fs, *audioEngine_, audio::LoopVoice::Skid, "SOUND/SKIDS/SKID_BIG_MB.abk");
        loadDriveLoop(fs, *audioEngine_, audio::LoopVoice::SkidLoose,
                      "SOUND/SKIDS/SKID_SML_MB.abk");
    }
    respawn();
    if (const char* e = std::getenv("NFSMW_SHADOWS")) shadowsEnabled_ = std::atoi(e) != 0;
    if (const char* e = std::getenv("NFSMW_ENV_REFRESH")) envRefresh_ = std::atoi(e) != 0;
    if (const char* e = std::getenv("NFSMW_SHADOW_SIZE")) shadowSize_ = std::max(256, std::atoi(e));
    captureEnvironment(renderer, fs);
    renderer.bindPostGainMap(loadGainMapTexture(fs, renderer));
    return true;
}

void DriveController::captureEnvironment(render::IRenderer& renderer, fs::IFileSystem& fs) {
    core::Vec3 sun = defaultSunDir();
    renderer.setLightRig(gameplayLightRig(sun));
    renderer.setAtmosphere(sharedAtmosphere(fs, sun));
    renderer.clear(core::Color{0.37f, 0.60f, 1.0f, 1.0f});
    int envSize = 128;
    if (const char* e = std::getenv("NFSMW_ENV_SIZE")) envSize = std::max(16, std::atoi(e));
    core::Vec3 center = vehicle_.state().position + core::Vec3{0, 0, 0.95f};
    std::uint64_t fresh = renderer.captureEnvironmentMap(
        center, envSize, [&](const core::Mat4& view, const core::Mat4& proj) {
            trackViewer_.drawWith(renderer, view, proj, core::Mat4::identity());
        });
    if (fresh != 0) {
        if (envMapId_ != 0) renderer.deleteTexture(envMapId_);
        envMapId_ = fresh;
    }
    renderer.bindEnvironmentMap(envMapId_);
    core::logInfo(std::format("drive: environment cube captured ({}px)", envSize));
}

void DriveController::respawn() {
    const assets::CollisionWorld* world = trackViewer_.collisionWorld();
    const assets::HeightGrid* grid = trackViewer_.heightGrid();
    auto sampleSpawn = [&](float x, float y) -> std::optional<float> {
        if (world) {
            auto g = assets::sampleGround(*world, x, y, 200.0f);
            if (g && g->normal.z > 0.8f) return g->height;
            return std::nullopt;
        }
        if (grid) return assets::sampleHeightBelow(*grid, x, y, 200.0f);
        return std::nullopt;
    };
    core::Vec3 spawn{0.0f, -150.0f, 0.0f};
    float yaw = 0.0f;
    float bestScore = 1e30f;
    for (float radius : {16.0f, 8.0f}) {
        bestScore = 1e30f;
        for (float x = -2000.0f; x <= 2000.0f; x += 50.0f) {
            for (float y = -2000.0f; y <= 2000.0f; y += 50.0f) {
                auto h = sampleSpawn(x, y);
                if (!h || *h < -5.0f || *h > 120.0f) continue;
                float slope = 0.0f;
                bool ok = true;
                for (float dx : {-radius, 0.0f, radius}) {
                    for (float dy : {-radius, 0.0f, radius}) {
                        if (dx == 0.0f && dy == 0.0f) continue;
                        auto hn = sampleSpawn(x + dx, y + dy);
                        if (!hn || std::abs(*hn - *h) > 1.5f) {
                            ok = false;
                            break;
                        }
                        slope = std::max(slope, std::abs(*hn - *h));
                    }
                    if (!ok) break;
                }
                if (ok && slope < bestScore) {
                    bestScore = slope;
                    spawn = {x, y, *h};
                }
            }
        }
        if (bestScore < 1e29f) break;
    }
    vehicle_.reset(spawn, yaw);
    prevPosition_ = vehicle_.state().position;
    prevYaw_ = vehicle_.state().yaw;
    prevPitchRad_ = vehicle_.state().pitchRad;
    prevRollRad_ = vehicle_.state().rollRad;
    airTime_ = 0.0f;
    lastGroundZ_ = spawn.z;
    cameraInit_ = false;
    core::logInfo(std::format("drive: spawned at ({:.0f}, {:.0f}, {:.1f}) slope {:.2f}", spawn.x,
                              spawn.y, spawn.z, bestScore < 1e29f ? bestScore : -1.0f));
}

void DriveController::placeAt(const core::Vec3& position, float yaw) {
    vehicle_.reset(position, yaw);
    prevPosition_ = vehicle_.state().position;
    prevYaw_ = vehicle_.state().yaw;
    prevPitchRad_ = vehicle_.state().pitchRad;
    prevRollRad_ = vehicle_.state().rollRad;
    spinAngles_.fill(0.0f);
    airTime_ = 0.0f;
    lastGroundZ_ = position.z;
    cameraInit_ = false;
}

void DriveController::pushPlayerTo(const core::Vec3& position) {
    vehicle_.setPosition(position);
    prevPosition_ = position;
}

std::optional<float> DriveController::groundHeightAt(float x, float y, float ceilingZ) const {
    if (const assets::CollisionWorld* world = trackViewer_.collisionWorld()) {
        if (auto g = assets::sampleGround(*world, x, y, ceilingZ); g && g->normal.z > 0.5f)
            return g->height;
    }
    if (const assets::HeightGrid* grid = trackViewer_.heightGrid())
        return assets::sampleHeightBelow(*grid, x, y, ceilingZ);
    return std::nullopt;
}

std::optional<float> DriveController::terrainHeightAt(float x, float y) const {
    if (const assets::HeightGrid* grid = trackViewer_.heightGrid())
        return assets::sampleHeight(*grid, x, y);
    return std::nullopt;
}

void DriveController::step(const platform::IWindow& window, float dt) {
    envTimer_ += dt;
    if (!active_) return;
    bool reset = window.isKeyDown(platform::Key::R);
    if (reset && !prevResetKey_) respawn();
    prevResetKey_ = reset;
    const assets::CollisionWorld* world = trackViewer_.collisionWorld();
    const assets::HeightGrid* grid = trackViewer_.heightGrid();
    core::Vec3 prevPos = vehicle_.state().position;
    float prevYaw = vehicle_.state().yaw;
    prevPosition_ = prevPos;
    prevYaw_ = prevYaw;
    prevPitchRad_ = vehicle_.state().pitchRad;
    prevRollRad_ = vehicle_.state().rollRad;
    game::VehicleInput input = readInput(window);
    vehicle_.update(
        dt, input,
        [this, world, grid](float x, float y, float ceiling) -> std::optional<game::WheelGround> {
            if (world) {
                if (auto g = assets::sampleGround(*world, x, y, ceiling)) {
                    game::WheelGround out;
                    out.height = g->height;
                    out.normal = g->normal;
                    if (auto it = surfaces_.find(g->surfaceHash); it != surfaces_.end()) {
                        out.lateralGrip = it->second.lateralGrip;
                        out.driveGrip = it->second.driveGrip;
                        out.rollingResistance = it->second.rollingResistance;
                        out.groundFriction = it->second.groundFriction;
                        out.muTotal = it->second.muTotal;
                    }
                    return out;
                }
            }
            if (grid) {
                if (auto h = assets::sampleHeightBelow(*grid, x, y, ceiling))
                    return game::WheelGround{*h, core::Vec3{0, 0, 1}, 1.0f, 1.0f, 1.0f, 1.0f};
            }
            return std::nullopt;
        });
    if (world) resolveWalls(vehicle_, *world, prevPos, prevYaw);
    const game::VehicleState& st = vehicle_.state();
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    for (int i = 0; i < 4; ++i) {
        float spin = std::fmod(spinAngles_[i] + st.wheelSpeed[i] * dt, kTwoPi);
        spinAngles_[i] = spin < 0.0f ? spin + kTwoPi : spin;
    }
    if (audioEngine_) {
        float rpmNorm =
            std::clamp((st.rpm - idleRpm_) / std::max(redLineRpm_ - idleRpm_, 1.0f), 0.0f, 1.0f);
        float pitchTarget = 0.5f + 1.5f * rpmNorm;  // idle..redline -> 0.5x..2x playback rate
        float volumeTarget =
            std::clamp(0.3f + 0.45f * input.throttle + 0.25f * rpmNorm, 0.0f, 1.0f);
        if (!st.grounded) volumeTarget *= 0.6f;
        float k = 1.0f - std::exp(-dt * 10.0f);
        enginePitchSmooth_ += (pitchTarget - enginePitchSmooth_) * k;
        engineVolumeSmooth_ += (volumeTarget - engineVolumeSmooth_) * k;
        audioEngine_->setLoopPitch(audio::LoopVoice::Engine, enginePitchSmooth_);
        audioEngine_->setLoopVolume(audio::LoopVoice::Engine, engineVolumeSmooth_);

        float cy = std::cos(st.yaw), sy = std::sin(st.yaw);
        float fwdSpeed = st.velocity.x * cy + st.velocity.y * sy;
        float latSpeed = -st.velocity.x * sy + st.velocity.y * cy;
        float latSlip = std::clamp((std::abs(latSpeed) - 1.5f) / 6.0f, 0.0f, 1.0f);
        float speed = std::sqrt(fwdSpeed * fwdSpeed + latSpeed * latSpeed);
        float drift = speed > 3.0f ? vehicle_.driftFactor() : 0.0f;
        float rearGroundSpeed = std::max(st.wheelSpeed[2], st.wheelSpeed[3]) * 0.34f;
        float spinSlip =
            input.throttle > 0.3f
                ? std::clamp((rearGroundSpeed - std::abs(fwdSpeed) - 3.0f) / 8.0f, 0.0f, 1.0f)
                : 0.0f;
        float slip = std::max({latSlip, drift, spinSlip});

        bool loose = false;
        if (world) {
            if (auto g = assets::sampleGround(*world, st.position.x, st.position.y,
                                              st.position.z + 5.0f))
                loose = skidIsLoose(g->surfaceHash, surfaces_);
        }
        float skidTarget = (st.grounded ? slip : 0.0f) * (loose ? 0.85f : 0.6f);
        skidVolumeSmooth_ += (skidTarget - skidVolumeSmooth_) * k;
        audioEngine_->setLoopPitch(audio::LoopVoice::Skid, 1.0f);
        audioEngine_->setLoopPitch(audio::LoopVoice::SkidLoose, 0.78f);
        audioEngine_->setLoopVolume(audio::LoopVoice::Skid, loose ? 0.0f : skidVolumeSmooth_);
        audioEngine_->setLoopVolume(audio::LoopVoice::SkidLoose, loose ? skidVolumeSmooth_ : 0.0f);
    }
    if (st.grounded) {
        airTime_ = 0.0f;
        lastGroundZ_ = st.position.z;
    } else {
        airTime_ += dt;
    }
    bool lost = airTime_ > 2.5f && st.position.z < lastGroundZ_ - 30.0f;
    if (st.fellOut || lost || !std::isfinite(st.position.x) || !std::isfinite(st.position.y) ||
        !std::isfinite(st.position.z) || st.position.z < -40.0f)
        respawn();
}

void DriveController::setInterpolation(float alpha) {
    interpolationAlpha_ = std::clamp(alpha, 0.0f, 1.0f);
}

DriveController::Pose DriveController::renderPose() const {
    const game::VehicleState& s = vehicle_.state();
    float alpha = std::clamp(interpolationAlpha_, 0.0f, 1.0f);
    // alpha is the fraction of a step elapsed since the last step, so the
    // pose at frame time extends the last segment by alpha from the latest
    // pose. Respawn sets prev == current, keeping the extension at zero.
    Pose pose;
    pose.position = s.position + (s.position - prevPosition_) * alpha;
    constexpr float kPi = std::numbers::pi_v<float>;
    float delta = std::fmod(s.yaw - prevYaw_ + kPi, 2.0f * kPi);
    if (delta < 0.0f) delta += 2.0f * kPi;
    delta -= kPi;
    pose.yaw = s.yaw + delta * alpha;
    pose.pitchRad = s.pitchRad + (s.pitchRad - prevPitchRad_) * alpha;
    pose.rollRad = s.rollRad + (s.rollRad - prevRollRad_) * alpha;
    return pose;
}

void DriveController::updateCamera(float frameDt) {
    if (!active_) return;
    const game::VehicleState& s = vehicle_.state();
    Pose pose = renderPose();
    // Look ahead along the velocity so the chase camera tracks motion
    // instead of trailing it; the offset is capped so it stays a lead,
    // not a teleport, at high speed.
    core::Vec2 look{s.velocity.x * 0.12f, s.velocity.y * 0.12f};
    float lookLen = std::sqrt(look.x * look.x + look.y * look.y);
    if (lookLen > 2.0f) {
        look.x *= 2.0f / lookLen;
        look.y *= 2.0f / lookLen;
    }
    float lookZ = std::clamp(s.verticalVelocity * 0.12f, -1.0f, 1.0f);
    core::Vec3 anchor{pose.position.x + look.x, pose.position.y + look.y, pose.position.z + lookZ};
    float cy = std::cos(pose.yaw), sy = std::sin(pose.yaw);
    core::Vec3 desired{anchor.x - cy * 9.0f, anchor.y - sy * 9.0f, anchor.z + 3.2f};
    if (!cameraInit_) {
        cameraPos_ = desired;
        cameraInit_ = true;
        return;
    }
    // Exponential smoothing is frame-rate independent; the stiffer
    // rates keep the camera close without overshoot.
    float kx = 1.0f - std::exp(-frameDt * 14.0f);
    float kz = 1.0f - std::exp(-frameDt * 20.0f);
    cameraPos_.x += (desired.x - cameraPos_.x) * kx;
    cameraPos_.y += (desired.y - cameraPos_.y) * kx;
    cameraPos_.z += (desired.z - cameraPos_.z) * kz;
}

void DriveController::viewProjection(float aspect, core::Mat4& view, core::Mat4& proj) const {
    Pose pose = renderPose();
    float cy = std::cos(pose.yaw), sy = std::sin(pose.yaw);
    core::Vec3 look{pose.position.x + cy * 4.0f, pose.position.y + sy * 4.0f,
                    pose.position.z + 1.2f};
    view = core::Mat4::lookAt(cameraPos_, look, core::Vec3{0, 0, 1});
    proj = core::Mat4::perspective(1.0f, aspect > 0.0f ? aspect : 1.0f, 0.1f, 20000.0f);
}

void DriveController::draw(render::IRenderer& renderer, float aspect, const core::Vec3& carTint) {
    if (envRefresh_ && envTimer_ > 3.0f && active_ && fsForEnv_) {
        envTimer_ = 0.0f;
        captureEnvironment(renderer, *fsForEnv_);
    }
    renderer.bindEnvironmentMap(envMapId_);
    if (!active_) return;
    Pose pose = renderPose();
    core::Mat4 view, proj;
    viewProjection(aspect, view, proj);
    renderer.setTint(core::Vec3{1.0f, 1.0f, 1.0f});
    trackViewer_.drawWith(renderer, view, proj, core::Mat4::identity());
    renderer.setTint(carTint);
    core::Vec3 carPos = pose.position;
    carPos.z -= carViewer_.modelBoundsMinZ();
    core::Mat4 carPose = core::Mat4::translation(carPos) * core::Mat4::rotationZ(pose.yaw) *
                         core::Mat4::rotationY(-pose.pitchRad) *
                         core::Mat4::rotationX(pose.rollRad);
    if (roadWetFromEnv() > 0.0f) {
        float planeZ = pose.position.z;
        core::Vec3 eyeM{cameraPos_.x, cameraPos_.y, 2.0f * planeZ - cameraPos_.z};
        float cy = std::cos(pose.yaw), sy = std::sin(pose.yaw);
        core::Vec3 look{pose.position.x + cy * 4.0f, pose.position.y + sy * 4.0f,
                        planeZ + 1.2f};
        core::Vec3 lookM{look.x, look.y, 2.0f * planeZ - look.z};
        core::Mat4 rview = core::Mat4::lookAt(eyeM, lookM, core::Vec3{0, 0, -1});
        reflMapId_ =
            renderer.renderReflectionMap(rview, proj, planeZ, 320, 240,
                                         [&](const core::Mat4& v2, const core::Mat4& p2) {
                                             trackViewer_.drawWith(renderer, v2, p2,
                                                                   core::Mat4::identity());
                                             carViewer_.drawWith(renderer, v2, p2, carPose);
                                             carViewer_.drawWheels(
                                                 renderer, v2, p2, carPose, vehicle_.state().steerLeftRad,
                                                 vehicle_.state().steerRightRad, spinAngles_);
                                         });
        renderer.bindReflectionTexture(reflMapId_);
    } else {
        renderer.bindReflectionTexture(0);
    }
    if (shadowsEnabled_) {
        core::Vec3 sun = defaultSunDir();
        core::Vec3 obbCenter, obbHalf;
        carViewer_.modelBounds(obbCenter, obbHalf);
        ShadowCamera sc = shadowCameraFitted(view, proj, sun, carPose, obbCenter, obbHalf);
        renderer.renderShadowMap(sc.view, sc.proj, shadowSize_,
                                 [&](const core::Mat4& lview, const core::Mat4& lproj) {
                                     trackViewer_.drawWith(renderer, lview, lproj,
                                                             core::Mat4::identity());
                                     carViewer_.drawWith(renderer, lview, lproj, carPose);
                                     carViewer_.drawWheels(renderer, lview, lproj, carPose,
                                                           vehicle_.state().steerLeftRad, vehicle_.state().steerRightRad,
                                                           spinAngles_);
                                 });
        float strength = 0.1f + 0.8f * std::clamp((sun.z - 0.14f) / 0.537f, 0.0f, 1.0f);
        renderer.setShadowStrength(strength);
    } else {
        renderer.setShadowStrength(0.0f);
    }
    carViewer_.drawWith(renderer, view, proj, carPose);
    const game::VehicleState& st = vehicle_.state();
    carViewer_.drawWheels(renderer, view, proj, carPose, st.steerLeftRad, st.steerRightRad,
                          spinAngles_);
}

}  // namespace nfsmw::app
