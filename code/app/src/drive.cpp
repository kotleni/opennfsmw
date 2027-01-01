// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive.hpp>
#include <app/light_materials.hpp>
#include <assets/audio_decode.hpp>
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

// Bank loops are mastered hot (decoded engine layers measure RMS
// 0.50..0.72 at full scale). Scale samples so each loop reaches the
// same RMS (peak-capped) before encoding; the drive volume mapping
// then stays layer-independent and cannot clip at sane gains.
void normalizeLoopToRms(assets::DecodedAudio& sound, double targetRms, double peakCap) {
    if (sound.samples.empty()) return;
    double peak = 0.0, sumSq = 0.0;
    for (std::int16_t v : sound.samples) {
        peak = std::max(peak, std::abs(static_cast<double>(v)));
        sumSq += static_cast<double>(v) * static_cast<double>(v);
    }
    double rms = std::sqrt(sumSq / static_cast<double>(sound.samples.size()));
    if (rms <= 0.0 || peak <= 0.0) return;
    double scale = std::min(targetRms * 32768.0 / rms, peakCap * 32768.0 / peak);
    scale = std::clamp(scale, 0.05, 4.0);
    for (std::int16_t& v : sound.samples) {
        double scaled = std::clamp(static_cast<double>(v) * scale, -32767.0, 32767.0);
        v = static_cast<std::int16_t>(std::lround(scaled));
    }
}

std::vector<std::byte> encodeNormalizedLoop(const assets::DecodedAudio& sound, double targetRms,
                                            double peakCap) {
    assets::DecodedAudio copy = sound;
    normalizeLoopToRms(copy, targetRms, peakCap);
    return assets::encodeWavPcm16(copy);
}

// Soft radial alpha disc used for the contact blob shadow.
render::TextureData makeBlobTexture() {
    constexpr int kSize = 128;
    render::TextureData tex;
    tex.width = kSize;
    tex.height = kSize;
    tex.format = render::TextureFormat::Rgba8;
    tex.hasAlpha = true;
    tex.pixels.resize(static_cast<size_t>(kSize * kSize * 4));
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            float dx = (x + 0.5f) / kSize - 0.5f;
            float dy = (y + 0.5f) / kSize - 0.5f;
            float d = std::sqrt(dx * dx + dy * dy) * 2.0f;  // 0 centre .. 1 edge
            float a = std::clamp((1.0f - d) / 0.35f, 0.0f, 1.0f);
            a = a * a * (3.0f - 2.0f * a);
            size_t at = static_cast<size_t>((y * kSize + x) * 4);
            tex.pixels[at] = std::byte{255};
            tex.pixels[at + 1] = std::byte{255};
            tex.pixels[at + 2] = std::byte{255};
            tex.pixels[at + 3] = std::byte{static_cast<unsigned char>(a * 255.0f)};
        }
    }
    return tex;
}

// Decodes one looped sound out of an ABK bank (EA-XA to PCM, wrapped
// as WAV for the backend). The bank's AEMS crossfade graph is not
// reproduced; RMS normalization keeps loudness sane instead.
void loadDriveLoop(fs::IFileSystem& fs, audio::IAudioEngine& audio, audio::LoopVoice voice,
                   const char* path, size_t soundIndex, double targetRms) {
    auto data = fs.read(path);
    if (!data) {
        core::logWarn(std::format("audio: drive loop asset missing: {}", path));
        return;
    }
    auto sounds = assets::decodeAbkSounds(*data);
    if (sounds.empty()) {
        core::logWarn(std::format("audio: no sounds decoded from {}", path));
        return;
    }
    const assets::DecodedAudio& sound = sounds[std::min(soundIndex, sounds.size() - 1)];
    auto wav = encodeNormalizedLoop(sound, targetRms, 0.85);
    core::logInfo(std::format("audio: {} -> {} ({} Hz, {} ch, {} samples, loop {}..{})", path,
                              soundIndex < sounds.size() ? "sound" : "fallback sound",
                              sound.sampleRate, sound.channels, sound.sampleCount, sound.loopStart,
                              sound.loopEnd));
    if (audio.loadLoop(voice, wav)) audio.startLoop(voice);
}

// Engine bank layout (docs/FORMATS.md 3.5): sounds 0..3 are
// off-throttle RPM layers low->high, 4..6 on-throttle, 7 redline.
// All layers are pre-decoded once; step() reloads the Engine voice
// on layer changes (with hysteresis + a volume duck) instead of
// pitching the lowest layer across the whole rev range.
bool loadEngineLayers(fs::IFileSystem& fs, audio::IAudioEngine& audio,
                      std::vector<std::vector<std::byte>>& wavs) {
    auto data = fs.read("SOUND/ENGINE/CAR_00_ENG_MB_EE.abk");
    if (!data) {
        core::logWarn("audio: drive loop asset missing: SOUND/ENGINE/CAR_00_ENG_MB_EE.abk");
        return false;
    }
    auto sounds = assets::decodeAbkSounds(*data);
    if (sounds.empty()) {
        core::logWarn("audio: no sounds decoded from SOUND/ENGINE/CAR_00_ENG_MB_EE.abk");
        return false;
    }
    wavs.clear();
    for (const assets::DecodedAudio& sound : sounds)
        wavs.push_back(encodeNormalizedLoop(sound, 0.22, 0.9));
    core::logInfo(
        std::format("audio: engine bank {} layers pre-decoded (RMS-normalized)", wavs.size()));
    if (audio.loadLoop(audio::LoopVoice::Engine, wavs.front()))
        audio.startLoop(audio::LoopVoice::Engine);
    return true;
}

int engineLayerFor(float rpmNorm, float throttle) {
    if (rpmNorm > 0.88f) return 7;
    if (throttle > 0.35f) return 4 + std::min(2, static_cast<int>(rpmNorm * 3.0f));
    return std::min(3, static_cast<int>(rpmNorm * 4.0f));
}

// Playback rate within a layer's RPM band (band edges are the
// layer-selection boundaries), kept near 1.0 so each layer is heard
// close to its recorded pitch.
float engineLayerPitch(int layer, float rpmNorm) {
    if (layer >= 7) return 0.95f + 0.30f * std::clamp((rpmNorm - 0.88f) / 0.12f, 0.0f, 1.0f);
    float band = layer >= 4 ? rpmNorm * 3.0f - static_cast<float>(layer - 4)
                            : rpmNorm * 4.0f - static_cast<float>(layer);
    return 0.82f + 0.36f * std::clamp(band, 0.0f, 1.0f);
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
        if (auto gp = fs.read("GLOBAL/gameplay.bin")) {
            garageSpawn_ = assets::loadFirstGarageSpawn(*gp, *attr);
            minimapPois_ = assets::loadMinimapPois(*gp, *attr);
            core::logInfo(std::format("drive: minimap POIs loaded ({})", minimapPois_.size()));
            if (garageSpawn_)
                core::logInfo(std::format("drive: first garage spawn ({:.1f}, {:.1f}, {:.1f}) yaw {:.1f} deg",
                                          garageSpawn_->position.x, garageSpawn_->position.y,
                                          garageSpawn_->position.z,
                                          garageSpawn_->yawRad * 57.2958f));
            else
                core::logWarn("drive: first garage spawn not found, flat-spot fallback");
        }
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
            // Rear wheel radius with the vehicle setup formula, for
            // the wheelspin estimate (a hardcoded 0.34 m read as
            // permanent slip at speed on smaller-wheeled cars).
            {
                float diameter = tuning->rimSize[1] * 0.0254f + tuning->sectionWidth[1] * 0.001f *
                                                                    2.0f * tuning->aspectRatio[1] *
                                                                    0.01f;
                rearWheelRadius_ = std::max(diameter * 0.5f, 0.1f);
            }
            if (tuning->wheelBase > 0.5f) wheelBase_ = tuning->wheelBase;
            if (tuning->frontAxle > 0.1f) frontAxle_ = tuning->frontAxle;
            if (tuning->trackWidth[0] > 0.3f) trackWidth_ = tuning->trackWidth[0];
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
        // Per-car CAR_NN bank mapping is not in attributes.bin; CAR_00
        // is used until the MUS/ABK codec lands.
        engineLayer_ = 0;
        loadEngineLayers(fs, *audioEngine_, engineLayerWavs_);
        loadDriveLoop(fs, *audioEngine_, audio::LoopVoice::Skid, "SOUND/SKIDS/SKID_BIG_MB.abk", 0,
                      0.18);
        loadDriveLoop(fs, *audioEngine_, audio::LoopVoice::SkidLoose, "SOUND/SKIDS/SKID_BIG_MB.abk",
                      2, 0.18);
    }
    if (!fx_.init(renderer)) core::logWarn("drive: FX init failed (particles disabled)");
    blobTex_ = renderer.uploadTexture(makeBlobTexture());
    {
        render::MeshData quad;
        quad.transparent = true;
        quad.opacity = 0.55f;
        quad.positions = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0}};
        quad.normals.assign(4, core::Vec3{0, 0, 1});
        quad.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        quad.colors.assign(4, core::Vec3{1, 1, 1});
        quad.indices = {0, 1, 2, 0, 2, 3};
        blobQuad_ = renderer.uploadMesh(quad);
    }
    if (!hud_.init(fs, renderer, redLineRpm_)) core::logWarn("drive: HUD init failed");
    hud_.setMinimapPois(minimapPois_);
    if (const char* e = std::getenv("NFSMW_CAM")) {
        if (std::string(e) == "hood")
            camMode_ = DriveCameraMode::Hood;
        else if (std::string(e) == "bumper")
            camMode_ = DriveCameraMode::Bumper;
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
    bool useGarage = false;
    if (garageSpawn_) {
        // First career garage (safehouse respawn marker), ground-snapped
        // just above the marker height so the building roof is excluded.
        spawn = garageSpawn_->position;
        yaw = garageSpawn_->yawRad;
        if (auto h = groundHeightAt(spawn.x, spawn.y, spawn.z + 3.0f)) spawn.z = *h;
        bestScore = -1.0f;
        useGarage = true;
    }
    for (float radius : {16.0f, 8.0f}) {
        if (useGarage) break;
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
    camTransT_ = 1.0f;
    shakeAmp_ = 0.0f;
    shakeOffset_ = {};
    fx_.clear();
    if (useGarage)
        core::logInfo(std::format("drive: spawned at first garage ({:.0f}, {:.0f}, {:.1f})",
                                  spawn.x, spawn.y, spawn.z));
    else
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
    camTransT_ = 1.0f;
    shakeAmp_ = 0.0f;
    shakeOffset_ = {};
    fx_.clear();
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
    bool camKey = window.isKeyDown(platform::Key::KeyC);
    if (camKey && !prevCamKey_) {
        camMode_ = static_cast<DriveCameraMode>((static_cast<int>(camMode_) + 1) % 3);
        if (cameraInit_) {
            camTransFromEye_ = camEye_;
            camTransFromLook_ = camLook_;
            camTransT_ = 0.0f;
        }
    }
    prevCamKey_ = camKey;
    const assets::CollisionWorld* world = trackViewer_.collisionWorld();
    const assets::HeightGrid* grid = trackViewer_.heightGrid();
    core::Vec3 prevPos = vehicle_.state().position;
    float prevYaw = vehicle_.state().yaw;
    prevPosition_ = prevPos;
    prevYaw_ = prevYaw;
    prevPitchRad_ = vehicle_.state().pitchRad;
    prevRollRad_ = vehicle_.state().rollRad;
    game::VehicleInput input = readInput(window);
    const float speedBefore =
        std::sqrt(vehicle_.state().velocity.x * vehicle_.state().velocity.x +
                  vehicle_.state().velocity.y * vehicle_.state().velocity.y) +
        std::abs(vehicle_.state().verticalVelocity);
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
    {
        float speedAfter = std::sqrt(st.velocity.x * st.velocity.x + st.velocity.y * st.velocity.y) +
                           std::abs(st.verticalVelocity);
        float drop = speedBefore - speedAfter;
        if (drop > 4.0f) shakeAmp_ = std::min(0.6f, shakeAmp_ + drop * 0.03f);
    }
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    for (int i = 0; i < 4; ++i) {
        float spin = std::fmod(spinAngles_[i] + st.wheelSpeed[i] * dt, kTwoPi);
        spinAngles_[i] = spin < 0.0f ? spin + kTwoPi : spin;
    }
    const float rpmNormFx =
        std::clamp((st.rpm - idleRpm_) / std::max(redLineRpm_ - idleRpm_, 1.0f), 0.0f, 1.0f);
    rpmNormFxLast_ = rpmNormFx;
    float cy, sy;
    float fwdSpeed = 0.0f, latSpeed = 0.0f, speed = 0.0f, drift = 0.0f, spinSlip = 0.0f;
    float slip = 0.0f;
    bool loose = false;
    {
        cy = std::cos(st.yaw);
        sy = std::sin(st.yaw);
        fwdSpeed = st.velocity.x * cy + st.velocity.y * sy;
        latSpeed = -st.velocity.x * sy + st.velocity.y * cy;
        speed = std::sqrt(fwdSpeed * fwdSpeed + latSpeed * latSpeed);
        // Skid needs real sliding, not airmanship flags: body slip
        // angle past ~6 deg (a fixed 1.5 m/s lateral threshold fired
        // in every gentle turn at speed), and wheelspin only past
        // the true rear radius plus a speed-scaled deadband (the old
        // hardcoded 0.34 m radius read ~0.2 slip in a straight
        // full-throttle run, growing with speed).
        float slipAngle = std::atan2(std::abs(latSpeed), std::abs(fwdSpeed));
        float latSlip = speed > 4.0f ? std::clamp((slipAngle - 0.10f) / 0.20f, 0.0f, 1.0f) : 0.0f;
        drift = speed > 3.0f ? vehicle_.driftFactor() : 0.0f;
        float rearGroundSpeed = std::max(st.wheelSpeed[2], st.wheelSpeed[3]) * rearWheelRadius_;
        float spinDead = std::max(2.5f, 0.18f * std::abs(fwdSpeed));
        spinSlip =
            input.throttle > 0.3f && st.grounded
                ? std::clamp((rearGroundSpeed - std::abs(fwdSpeed) - spinDead) / 6.0f, 0.0f, 1.0f)
                : 0.0f;
        slip = std::max({latSlip, drift, spinSlip});
        if (world) {
            if (auto g = assets::sampleGround(*world, st.position.x, st.position.y,
                                              st.position.z + 5.0f))
                loose = skidIsLoose(g->surfaceHash, surfaces_);
        }
        // Surface at the CG flips at boundaries; only switch the
        // skid voice after the new surface persists briefly.
        if (loose != skidLooseStable_) {
            skidLooseTimer_ += dt;
            if (skidLooseTimer_ > 0.15f) {
                skidLooseStable_ = loose;
                skidLooseTimer_ = 0.0f;
            }
        } else {
            skidLooseTimer_ = 0.0f;
        }
    }
    {
        DriveFxInput fxIn;
        fxIn.carPos = st.position;
        fxIn.yaw = st.yaw;
        fxIn.velocity = st.velocity;
        fxIn.fwdSpeed = fwdSpeed;
        fxIn.latSpeed = latSpeed;
        fxIn.speed = speed;
        fxIn.drift = drift;
        fxIn.spinSlip = spinSlip;
        fxIn.grounded = st.grounded;
        fxIn.looseSurface = loose;
        fxIn.throttle = input.throttle;
        fxIn.brake = input.brake;
        fxIn.rpmNorm = rpmNormFx;
        fxIn.wheelBase = wheelBase_;
        fxIn.frontAxle = frontAxle_;
        fxIn.trackWidth = trackWidth_;
        fx_.update(dt, fxIn, [this](float x, float y) {
            return groundHeightAt(x, y, vehicle_.state().position.z + 4.0f);
        });
    }
    if (audioEngine_) {
        float rpmNorm =
            std::clamp((st.rpm - idleRpm_) / std::max(redLineRpm_ - idleRpm_, 1.0f), 0.0f, 1.0f);
        // Layer switch (hysteresis at band edges, cooldown after a
        // switch): duck the volume first so the reload does not
        // click, and snap pitch to the new layer's band.
        engineLayerCooldown_ -= dt;
        if (!engineLayerWavs_.empty()) {
            int target = std::clamp(engineLayerFor(rpmNorm, input.throttle), 0,
                                    static_cast<int>(engineLayerWavs_.size()) - 1);
            bool groupChange =
                (engineLayer_ >= 4) != (target >= 4) && target != 7 && engineLayer_ != 7;
            bool bandClear = groupChange;
            if (!bandClear && target != engineLayer_) {
                if (target > engineLayer_) {
                    float edge = engineLayer_ >= 4 ? static_cast<float>(engineLayer_ - 3) / 3.0f
                                                   : static_cast<float>(engineLayer_ + 1) / 4.0f;
                    bandClear = rpmNorm > edge + 0.03f;
                } else {
                    float edge = engineLayer_ >= 4 ? static_cast<float>(engineLayer_ - 4) / 3.0f
                                                   : static_cast<float>(engineLayer_) / 4.0f;
                    bandClear = rpmNorm < edge - 0.03f;
                }
            }
            if (target != engineLayer_ && bandClear && engineLayerCooldown_ <= 0.0f) {
                engineVolumeSmooth_ *= 0.3f;
                audioEngine_->setLoopVolume(audio::LoopVoice::Engine, engineVolumeSmooth_);
                if (audioEngine_->loadLoop(audio::LoopVoice::Engine,
                                           engineLayerWavs_[static_cast<size_t>(target)])) {
                    audioEngine_->startLoop(audio::LoopVoice::Engine);
                    engineLayer_ = target;
                    engineLayerCooldown_ = 0.15f;
                    enginePitchSmooth_ = engineLayerPitch(engineLayer_, rpmNorm);
                }
            }
        }
        float pitchTarget = engineLayerPitch(engineLayer_, rpmNorm);
        // Layers are RMS-normalized to 0.22: idle ~0.16, full ~0.50
        // gain gives RMS ~0.04..0.11 with peaks well under clipping
        // (the previous 0.30..1.00 mapping on 0.5+ RMS loops was
        // constant full-scale loudness).
        float volumeTarget =
            std::clamp(0.16f + 0.20f * input.throttle + 0.14f * rpmNorm, 0.0f, 0.5f);
        if (!st.grounded) volumeTarget *= 0.6f;
        float k = 1.0f - std::exp(-dt * 10.0f);
        enginePitchSmooth_ += (pitchTarget - enginePitchSmooth_) * k;
        engineVolumeSmooth_ += (volumeTarget - engineVolumeSmooth_) * k;
        audioEngine_->setLoopPitch(audio::LoopVoice::Engine, enginePitchSmooth_);
        audioEngine_->setLoopVolume(audio::LoopVoice::Engine, engineVolumeSmooth_);

        float skidTarget = (st.grounded ? slip : 0.0f) * (skidLooseStable_ ? 0.5f : 0.4f);
        float skidRate = skidTarget > skidVolumeSmooth_ ? 12.0f : 20.0f;
        skidVolumeSmooth_ += (skidTarget - skidVolumeSmooth_) * (1.0f - std::exp(-dt * skidRate));
        if (skidTarget == 0.0f && skidVolumeSmooth_ < 0.002f) skidVolumeSmooth_ = 0.0f;
        audioEngine_->setLoopPitch(audio::LoopVoice::Skid, 1.0f);
        audioEngine_->setLoopPitch(audio::LoopVoice::SkidLoose, 0.78f);
        audioEngine_->setLoopVolume(audio::LoopVoice::Skid,
                                    skidLooseStable_ ? 0.0f : skidVolumeSmooth_);
        audioEngine_->setLoopVolume(audio::LoopVoice::SkidLoose,
                                    skidLooseStable_ ? skidVolumeSmooth_ : 0.0f);
    }
    if (st.grounded) {
        if (airTime_ > 0.18f)
            shakeAmp_ =
                std::min(0.6f, shakeAmp_ + std::clamp(std::abs(prevVertVel_) * 0.03f, 0.04f, 0.5f));
        airTime_ = 0.0f;
        lastGroundZ_ = st.position.z;
    } else {
        airTime_ += dt;
    }
    prevVertVel_ = st.verticalVelocity;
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
    const float cy = std::cos(pose.yaw), sy = std::sin(pose.yaw);
    const float cp = std::cos(pose.pitchRad), sp = std::sin(pose.pitchRad);
    const core::Vec3 fwd{cy * cp, sy * cp, sp};
    const float speedMps = std::sqrt(s.velocity.x * s.velocity.x + s.velocity.y * s.velocity.y);

    core::Vec3 desiredEye{};
    core::Vec3 desiredLook{};
    switch (camMode_) {
        case DriveCameraMode::Hood:
            desiredEye = pose.position + fwd * 0.8f;
            desiredEye.z = pose.position.z + 1.3f + sp * 0.8f;
            desiredLook = pose.position + fwd * 18.0f;
            desiredLook.z = pose.position.z + 0.8f;
            break;
        case DriveCameraMode::Bumper:
            desiredEye = pose.position + fwd * 2.0f;
            desiredEye.z = pose.position.z + 0.55f + sp * 2.0f;
            desiredLook = pose.position + fwd * 25.0f;
            desiredLook.z = pose.position.z + 0.35f;
            break;
        case DriveCameraMode::Chase:
        default: {
            // Look ahead along the velocity so the chase camera tracks
            // motion instead of trailing it; capped to a lead, not a
            // teleport, at high speed.
            core::Vec2 look{s.velocity.x * 0.12f, s.velocity.y * 0.12f};
            float lookLen = std::sqrt(look.x * look.x + look.y * look.y);
            if (lookLen > 2.0f) {
                look.x *= 2.0f / lookLen;
                look.y *= 2.0f / lookLen;
            }
            float lookZ = std::clamp(s.verticalVelocity * 0.12f, -1.0f, 1.0f);
            core::Vec3 anchor{pose.position.x + look.x, pose.position.y + look.y,
                              pose.position.z + lookZ};
            desiredEye = {anchor.x - cy * 6.2f, anchor.y - sy * 6.2f, anchor.z + 1.9f};
            desiredLook = {pose.position.x + cy * 4.0f, pose.position.y + sy * 4.0f,
                           pose.position.z + 1.0f};
            break;
        }
    }

    auto lerp3 = [](const core::Vec3& a, const core::Vec3& b, float t) {
        return core::Vec3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    };
    if (!cameraInit_) {
        camEye_ = desiredEye;
        camLook_ = desiredLook;
        cameraInit_ = true;
        camTransT_ = 1.0f;
    } else {
        core::Vec3 smoothedEye = desiredEye;
        if (camMode_ == DriveCameraMode::Chase) {
            // Exponential smoothing is frame-rate independent; stiffer
            // rates keep the camera close without overshoot.
            float kx = 1.0f - std::exp(-frameDt * 14.0f);
            float kz = 1.0f - std::exp(-frameDt * 20.0f);
            smoothedEye = {camEye_.x + (desiredEye.x - camEye_.x) * kx,
                           camEye_.y + (desiredEye.y - camEye_.y) * kx,
                           camEye_.z + (desiredEye.z - camEye_.z) * kz};
        }
        if (camTransT_ < 1.0f) {
            camTransT_ = std::min(1.0f, camTransT_ + frameDt / 0.35f);
            float t = camTransT_;
            t = t * t * (3.0f - 2.0f * t);
            camEye_ = lerp3(camTransFromEye_, smoothedEye, t);
            camLook_ = lerp3(camTransFromLook_, desiredLook, t);
        } else {
            camEye_ = smoothedEye;
            camLook_ = desiredLook;
        }
    }

    // Speed FOV kick: widen with speed, more in the cockpit views.
    const float baseFov = camMode_ == DriveCameraMode::Chase ? 1.10f
                          : (camMode_ == DriveCameraMode::Hood ? 1.10f : 1.14f);
    const float kickAmt = camMode_ == DriveCameraMode::Chase ? 0.16f : 0.24f;
    float fovTarget = baseFov + std::clamp(speedMps / 75.0f, 0.0f, 1.0f) * kickAmt;
    camFov_ += (fovTarget - camFov_) * (1.0f - std::exp(-frameDt * 4.0f));

    shakeTime_ += frameDt * 38.0f;
    shakeAmp_ *= std::exp(-frameDt * 5.0f);
    if (shakeAmp_ > 0.002f) {
        shakeOffset_ = core::Vec3{std::sin(shakeTime_ * 1.31f), std::sin(shakeTime_ * 2.17f + 1.7f),
                                  std::sin(shakeTime_ * 2.93f + 0.6f)} *
                       (shakeAmp_ * 0.12f);
    } else {
        shakeOffset_ = {};
    }
}

void DriveController::viewProjection(float aspect, core::Mat4& view, core::Mat4& proj) const {
    core::Vec3 eye = camEye_ + shakeOffset_;
    core::Vec3 look = camLook_ + shakeOffset_ * 1.5f;
    if (!cameraInit_) {
        Pose pose = renderPose();
        float cy = std::cos(pose.yaw), sy = std::sin(pose.yaw);
        eye = {pose.position.x - cy * 9.0f, pose.position.y - sy * 9.0f, pose.position.z + 3.2f};
        look = {pose.position.x + cy * 4.0f, pose.position.y + sy * 4.0f, pose.position.z + 1.2f};
    }
    view = core::Mat4::lookAt(eye, look, core::Vec3{0, 0, 1});
    proj = core::Mat4::perspective(camFov_, aspect > 0.0f ? aspect : 1.0f, 0.05f, 20000.0f);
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
    // Contact blob shadow: the sun shadow floor at sunset (0.1) is
    // too faint to ground the car, so draw a soft elliptical blob
    // snapped to the ground under the footprint (fades with height).
    if (blobTex_ != 0 && blobQuad_ != 0) {
        core::Vec3 gp = pose.position;
        if (auto gh = groundHeightAt(gp.x, gp.y, gp.z + 2.0f)) {
            float above = gp.z - *gh;
            if (above < 1.2f) {
                core::Mat4 sc = core::Mat4::identity();
                sc.m[0] = wheelBase_ + 1.7f;
                sc.m[5] = trackWidth_ + 0.45f;
                core::Mat4 model = core::Mat4::translation({gp.x, gp.y, *gh + 0.05f}) *
                                   core::Mat4::rotationZ(pose.yaw) * sc;
                renderer.setTint({0, 0, 0});
                renderer.setMatrices(view, proj, model);
                renderer.bindTexture(blobTex_);
                renderer.drawMesh(blobQuad_);
                renderer.setTint({1, 1, 1});
            }
        }
    }
    renderer.setTint(carTint);
    core::Vec3 carPos = pose.position;
    carPos.z -= carViewer_.modelBoundsMinZ();
    core::Mat4 carPose = core::Mat4::translation(carPos) * core::Mat4::rotationZ(pose.yaw) *
                         core::Mat4::rotationY(-pose.pitchRad) *
                         core::Mat4::rotationX(pose.rollRad);
    if (roadWetFromEnv() > 0.0f) {
        float planeZ = pose.position.z;
        core::Vec3 eyeM{camEye_.x, camEye_.y, 2.0f * planeZ - camEye_.z};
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
    renderer.setMatrices(view, proj, core::Mat4::identity());
    fx_.draw(renderer, camEye_, camLook_);
    {
        DriveHudState hudState;
        hudState.speedKmh = vehicle_.speedKmh();
        hudState.rpm = st.rpm;
        hudState.rpmNorm = rpmNormFxLast_;
        hudState.yawRad = st.yaw;
        hudState.playerPos = st.position;
        hud_.updateMinimap(renderer, trackViewer_.collisionWorld(), surfaces_, st.position);
        hudState.gear = st.gear == 0 ? -2 : (st.gear == 1 ? -1 : st.gear - 1);
        hud_.draw(renderer, aspect, hudState);
    }
}

}  // namespace nfsmw::app
