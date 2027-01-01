// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/race.hpp>
#include <assets/texture.hpp>
#include <cctype>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>
#include <numbers>

namespace nfsmw::app {
namespace {

constexpr float kCountdownSeconds = 3.0f;
constexpr float kCheckpointRadius = 40.0f;
constexpr float kHalfHeight = 240.0f;

std::string formatTime(float seconds) {
    if (!(seconds > 0.0f) || !std::isfinite(seconds)) return "0:00.0";
    int totalTenths = static_cast<int>(seconds * 10.0f + 0.5f);
    int minutes = totalTenths / 600;
    int secs = (totalTenths / 10) % 60;
    int tenths = totalTenths % 10;
    return std::format("{}:{:02d}.{}", minutes, secs, tenths);
}

std::string normalizeName(const std::string& name) {
    std::string out;
    for (char ch : name) {
        unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            out += static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    return out;
}

std::string stemOf(const std::string& resource) {
    size_t slash = resource.find_last_of("\\/");
    std::string base = slash == std::string::npos ? resource : resource.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return normalizeName(base);
}

}  // namespace

bool RaceController::init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
                          const std::string& textureSubstring, bool showDamage, int laps,
                          int trafficCount) {
    route_ = loadRaceRoute(fs);
    if (!route_) return false;
    totalLaps_ = std::clamp(laps, 1, 20);
    if (!drive_.init(fs, renderer, car, textureSubstring, showDamage)) return false;
    placePlayerAtStart();
    initTraffic(fs, renderer, car, trafficCount);  // non-fatal: race runs without traffic
    initHudFont(fs, renderer);                     // non-fatal: HUD lines fall back to logs
    active_ = true;
    core::logInfo(std::format("race: countdown start, {} laps, traffic {}, first target {}",
                              totalLaps_, traffic_.size(), route_->checkpoints[1].name));
    return true;
}

void RaceController::placePlayerAtStart() {
    const auto& cps = route_->checkpoints;
    const RaceCheckpoint& first = cps.front();
    const RaceCheckpoint& second = cps[1];
    float dx = second.position.x - first.position.x;
    float dy = second.position.y - first.position.y;
    float len = std::sqrt(dx * dx + dy * dy);
    float ux = len > 0.0f ? dx / len : 1.0f, uy = len > 0.0f ? dy / len : 0.0f;
    // Spawn on the first checkpoint in route order (the start/finish
    // line, CP06 after loadRaceRoute's rotation), facing the second;
    // the first target is therefore the next checkpoint, so the car
    // cannot instantly "pass" the line it is standing on.
    // Grid-slot offset: right of the centre line, so the first target
    // checkpoint and left-lane traffic ahead stay visible past the car.
    core::Vec3 spawn{first.position.x + uy * 4.0f, first.position.y - ux * 4.0f, first.position.z};
    if (auto h = drive_.groundHeightAt(spawn.x, spawn.y, first.position.z + 60.0f)) spawn.z = *h;
    float yaw = std::atan2(uy, ux);
    drive_.placeAt(spawn, yaw);
    nextCp_ = 1;
    playerLoopS_ = 0.0f;
    core::logInfo(std::format("race: start at ({:.0f}, {:.0f}, {:.1f}) yaw {:.2f} toward {}",
                              spawn.x, spawn.y, spawn.z, yaw, first.name));
}

void RaceController::step(const platform::IWindow& window, float dt) {
    if (!active_) return;
    if (checkpointFlashT_ > 0.0f) checkpointFlashT_ -= dt;
    switch (state_) {
        case RaceState::Countdown: {
            // Player is held (drive_.step not called) so the start is a
            // launch hold; the countdown runs on the timer alone.
            countdownT_ += dt;
            int shown = static_cast<int>(std::ceil(kCountdownSeconds - countdownT_));
            shown = std::clamp(shown, 1, 3);
            if (shown != countdownShown_) {
                countdownShown_ = shown;
                core::logInfo(std::format("race: countdown {}", shown));
            }
            if (countdownT_ >= kCountdownSeconds) {
                state_ = RaceState::Racing;
                raceTime_ = 0.0f;
                lapStart_ = 0.0f;
                core::logInfo("race: GO");
            }
            break;
        }
        case RaceState::Racing:
            drive_.step(window, dt);
            raceTime_ += dt;
            updateProgress(dt);
            stepTraffic(dt);
            collideTraffic();
            break;
        case RaceState::Finished:
            drive_.step(window, dt);
            stepTraffic(dt);
            collideTraffic();
            break;
    }
}

void RaceController::updateProgress(float dt) {
    const auto& cps = route_->checkpoints;
    const int n = static_cast<int>(cps.size());
    const core::Vec3& pos = drive_.position();
    const RaceCheckpoint& target = cps[static_cast<size_t>(nextCp_)];
    const RaceCheckpoint& prev = cps[static_cast<size_t>((nextCp_ + n - 1) % n)];
    float dx = target.position.x - prev.position.x;
    float dy = target.position.y - prev.position.y;
    float segLen = std::sqrt(dx * dx + dy * dy);
    float proj = 0.0f;
    if (segLen > 0.0f)
        proj = ((pos.x - prev.position.x) * dx + (pos.y - prev.position.y) * dy) / segLen;
    float distToTarget = std::sqrt((pos.x - target.position.x) * (pos.x - target.position.x) +
                                   (pos.y - target.position.y) * (pos.y - target.position.y));
    // Loop arc length estimate for the position ranking.
    float segStart = route_->cumulative[static_cast<size_t>((nextCp_ + n - 1) % n)];
    playerLoopS_ = segStart + std::clamp(proj, 0.0f, segLen);
    int ahead = 0;
    for (const TrafficCar& car : traffic_) {
        float diff = std::fmod(car.routeS - playerLoopS_ + route_->loopLength, route_->loopLength);
        if (diff < 0.0f) diff += route_->loopLength;
        if (diff < route_->loopLength * 0.5f) ++ahead;
    }
    positionEstimate_ = 1 + ahead;
    // Wrong way: moving while behind the previous checkpoint.
    float speed = std::sqrt(drive_.velocity().x * drive_.velocity().x +
                            drive_.velocity().y * drive_.velocity().y);
    if (proj < -15.0f && speed > 3.0f)
        wrongTimer_ += dt;
    else
        wrongTimer_ = std::max(0.0f, wrongTimer_ - dt * 2.0f);
    wrongWay_ = wrongTimer_ > 1.2f;
    if (distToTarget < kCheckpointRadius && std::abs(pos.z - target.position.z) < 60.0f)
        passCheckpoint();
}

void RaceController::passCheckpoint() {
    const auto& cps = route_->checkpoints;
    const int n = static_cast<int>(cps.size());
    const RaceCheckpoint& hit = cps[static_cast<size_t>(nextCp_)];
    ++passedCount_;
    checkpointFlashT_ = 1.5f;
    bool wasLast = nextCp_ == n - 1;
    core::logInfo(std::format("race: checkpoint {}/{} {} at {}",
                              passedCount_ % n == 0 ? n : passedCount_ % n, n, hit.name,
                              formatTime(raceTime_)));
    nextCp_ = (nextCp_ + 1) % n;
    if (!wasLast) return;
    lastLapTime_ = raceTime_ - lapStart_;
    lapTimes_.push_back(lastLapTime_);
    if (bestLapTime_ <= 0.0f || lastLapTime_ < bestLapTime_) bestLapTime_ = lastLapTime_;
    core::logInfo(std::format("race: lap {} done in {} (best {})", currentLap_,
                              formatTime(lastLapTime_), formatTime(bestLapTime_)));
    if (currentLap_ >= totalLaps_) {
        state_ = RaceState::Finished;
        totalTime_ = raceTime_;
        core::logInfo(std::format("race: FINISHED total {} best lap {}", formatTime(totalTime_),
                                  formatTime(bestLapTime_)));
        return;
    }
    ++currentLap_;
    lapStart_ = raceTime_;
}

void RaceController::draw(render::IRenderer& renderer, float aspect, const core::Vec3& carTint) {
    if (!active_) return;
    drive_.draw(renderer, aspect, carTint);
    if (!traffic_.empty()) {
        core::Mat4 view, proj;
        drive_.viewProjection(aspect, view, proj);
        drawTraffic(renderer, view, proj);
    }
    drawHud(renderer, aspect);
}

bool RaceController::initHudFont(fs::IFileSystem& fs, render::IRenderer& renderer) {
    auto ga = fs::openArchive(fs, "GLOBAL/GLOBALA.BUN");
    if (!ga) {
        core::logWarn("race: GLOBAL/GLOBALA.BUN missing, HUD text disabled");
        return false;
    }
    std::optional<assets::FrontendFont> best;
    for (size_t i = 0; i < ga->entries().size(); ++i) {
        if ((ga->entries()[i].typeId & 0x7fffffffu) != 0x30201u) continue;
        auto payload = ga->read(i);
        if (!payload) continue;
        auto font = assets::parseFont(*payload);
        if (!font || font->glyphs.empty()) continue;
        if (!best || font->glyphs.size() > best->glyphs.size()) best = std::move(*font);
    }
    if (!best) {
        core::logWarn("race: no font package in GLOBALA.BUN, HUD text disabled");
        return false;
    }
    const std::string stem = stemOf(best->bitmapName);
    for (assets::DecodedTexture& tex : assets::parseTextures(*ga)) {
        if (stem.empty() || normalizeName(tex.name).find(stem) == std::string::npos) continue;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                      : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                      : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                   : render::TextureFormat::Dxt5;
        data.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        data.pixels = tex.pixels;
        fontTexture_ = renderer.uploadTexture(data);
        atlasW_ = static_cast<float>(std::max(tex.width, 1));
        atlasH_ = static_cast<float>(std::max(tex.height, 1));
        break;
    }
    if (fontTexture_ == 0) {
        core::logWarn("race: HUD font atlas texture not found, HUD text disabled");
        return false;
    }
    font_ = std::move(*best);
    cellH_ = 1.0f;
    for (const assets::FrontendGlyph& g : font_.glyphs) {
        glyphs_[g.code] = &g;
        cellH_ = std::max(cellH_, static_cast<float>(g.topOffset + g.height));
    }
    fontReady_ = true;
    core::logInfo(std::format("race: HUD font {} ({} glyphs)", font_.name, font_.glyphs.size()));
    return true;
}

float RaceController::textWidth(const std::string& text, float scale) const {
    float total = 0.0f;
    for (unsigned char ch : text) {
        auto it = glyphs_.find(ch);
        if (it != glyphs_.end()) total += it->second->advance * scale;
    }
    return total;
}

std::uint64_t RaceController::textMesh(render::IRenderer& renderer, const std::string& text,
                                       float scale) {
    // Vertex colour is white: the GL shader lifts authored colours
    // toward grey, so HUD colour is applied via renderer tint instead.
    std::string key = std::format("{}|{:.3f}", text, scale);
    auto cached = textCache_.find(key);
    if (cached != textCache_.end()) return cached->second;
    render::MeshData mesh;
    mesh.transparent = true;
    float penX = 0.0f;
    for (unsigned char ch : text) {
        auto it = glyphs_.find(ch);
        if (it == glyphs_.end()) {
            penX += 8.0f * scale;
            continue;
        }
        const assets::FrontendGlyph& g = *it->second;
        float gw = g.width * scale, gh = g.height * scale;
        float x0 = penX + g.bearingX * scale;
        float y0 = -cellH_ * scale * 0.5f + g.topOffset * scale;
        core::Vec3 corners[4] = {
            {x0, y0, 0}, {x0 + gw, y0, 0}, {x0 + gw, y0 + gh, 0}, {x0, y0 + gh, 0}};
        float u0 = g.atlasX / atlasW_, v0 = g.atlasY / atlasH_;
        float u1 = (g.atlasX + g.width) / atlasW_, v1 = (g.atlasY + g.height) / atlasH_;
        core::Vec2 uvs[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size());
        for (int k = 0; k < 4; ++k) {
            mesh.positions.push_back(corners[k]);
            mesh.normals.push_back({0, 0, 1});
            mesh.uvs.push_back(uvs[k]);
            mesh.colors.push_back({1, 1, 1});
        }
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
        penX += g.advance * scale;
    }
    std::uint64_t id = mesh.positions.empty() ? 0 : renderer.uploadMesh(mesh);
    textCache_[key] = id;
    return id;
}

void RaceController::drawHudLine(render::IRenderer& renderer, const core::Mat4& proj, float& order,
                                 const std::string& text, float x, float y, float scale,
                                 const core::Vec3& color, int align) {
    if (!fontReady_ || text.empty()) return;
    std::uint64_t mesh = textMesh(renderer, text, scale);
    if (mesh == 0) return;
    float w = textWidth(text, scale);
    float offsetX = align == 0 ? x - w * 0.5f : (align < 0 ? x : x - w);
    // Dark shadow pass (tint multiplies the atlas directly), then the
    // coloured pass: keeps text readable over bright road and sky.
    auto pass = [&](float ox, float oy, const core::Vec3& tint) {
        renderer.setTint(tint);
        renderer.setMatrices(core::Mat4::identity(), proj,
                             core::Mat4::translation({offsetX + ox, y + oy, order * 0.05f}));
        renderer.bindTexture(fontTexture_);
        renderer.drawMesh(mesh);
        ++order;
    };
    pass(2.5f, 2.5f, {0.05f, 0.05f, 0.06f});
    pass(0.0f, 0.0f, color);
}

void RaceController::drawHud(render::IRenderer& renderer, float aspect) {
    if (!fontReady_) return;
    float halfW = kHalfHeight * (aspect > 0.0f ? aspect : 1.0f);
    core::Mat4 proj =
        core::Mat4::orthographic(-halfW, halfW, kHalfHeight, -kHalfHeight, -1000.0f, 1000.0f);
    renderer.setTint({1, 1, 1});
    renderer.setWireframe(false);
    float order = 0.0f;
    const float small = 26.0f / cellH_;
    const core::Vec3 white{1, 1, 1};
    if (state_ == RaceState::Countdown) {
        int shown = std::clamp(static_cast<int>(std::ceil(kCountdownSeconds - countdownT_)), 1, 3);
        drawHudLine(renderer, proj, order, "GET READY", 0, -70, small * 1.6f, {1.0f, 0.75f, 0.15f},
                    0);
        drawHudLine(renderer, proj, order, std::to_string(shown), 0, 20, 130.0f / cellH_,
                    {1.0f, 0.32f, 0.0f}, 0);
        return;
    }
    drawHudLine(renderer, proj, order, std::format("LAP {}/{}", currentLap_, totalLaps_),
                -halfW + 14, -kHalfHeight + 30, small, white, -1);
    drawHudLine(renderer, proj, order,
                formatTime(state_ == RaceState::Finished ? totalTime_ : raceTime_), -halfW + 14,
                -kHalfHeight + 62, small, white, -1);
    drawHudLine(renderer, proj, order,
                std::format("CHECKPOINT {}/{}", nextCp_ + 1, checkpointCount()), halfW - 14,
                -kHalfHeight + 30, small, white, 1);
    if (!traffic_.empty())
        drawHudLine(
            renderer, proj, order,
            std::format("POS {}/{} EST", positionEstimate_, 1 + static_cast<int>(traffic_.size())),
            halfW - 14, -kHalfHeight + 62, small, {1.0f, 0.85f, 0.3f}, 1);
    if (checkpointFlashT_ > 0.0f && state_ == RaceState::Racing)
        drawHudLine(renderer, proj, order, "CHECKPOINT", 0, -60, small * 1.8f, {0.4f, 1.0f, 0.45f},
                    0);
    if (wrongWay_ && state_ == RaceState::Racing)
        drawHudLine(renderer, proj, order, "WRONG WAY", 0, 30, small * 2.0f, {1.0f, 0.25f, 0.2f},
                    0);
    if (state_ == RaceState::Finished) {
        drawHudLine(renderer, proj, order, "FINISHED", 0, -95, small * 2.2f, {1.0f, 0.75f, 0.15f},
                    0);
        drawHudLine(renderer, proj, order, "TOTAL " + formatTime(totalTime_), 0, -45, small * 1.4f,
                    white, 0);
        drawHudLine(renderer, proj, order, "BEST LAP " + formatTime(bestLapTime_), 0, -12,
                    small * 1.4f, white, 0);
        for (size_t i = 0; i < lapTimes_.size(); ++i)
            drawHudLine(renderer, proj, order,
                        std::format("LAP {} {}", i + 1, formatTime(lapTimes_[i])), 0,
                        22.0f + static_cast<float>(i) * 34.0f, small * 1.2f, white, 0);
    }
}

}  // namespace nfsmw::app
