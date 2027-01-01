// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend_backdrop.hpp>
#include <assets/geometry.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <unordered_set>

namespace nfsmw::app {
namespace {

float envFloat(const char* name, float fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    char* end = nullptr;
    float f = std::strtof(v, &end);
    return end != v ? f : fallback;
}

float deg2rad(float d) { return d * 0.0174532925f; }

core::Vec3 rotZ(const core::Vec3& v, float rad) {
    float c = std::cos(rad), s = std::sin(rad);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

render::TextureFormat toRenderFormat(assets::TextureFormat fmt) {
    switch (fmt) {
        case assets::TextureFormat::Dxt1:
            return render::TextureFormat::Dxt1;
        case assets::TextureFormat::Dxt3:
            return render::TextureFormat::Dxt3;
        case assets::TextureFormat::Rgba8:
            return render::TextureFormat::Rgba8;
        default:
            return render::TextureFormat::Dxt5;
    }
}

bool decodedHasAlpha(assets::TextureFormat fmt, const std::vector<std::byte>& pixels) {
    return fmt != assets::TextureFormat::Dxt1;
}

std::uint64_t uploadTexture(render::IRenderer& renderer, assets::DecodedTexture& tex) {
    render::TextureData data;
    data.width = tex.width;
    data.height = tex.height;
    data.format = toRenderFormat(tex.format);
    data.hasAlpha = decodedHasAlpha(tex.format, tex.pixels);
    data.pixels = std::move(tex.pixels);
    return renderer.uploadTexture(data);
}

}  // namespace

void FrontendBackdrop::attach(fs::IFileSystem& fs, render::IRenderer& renderer) {
    fs_ = &fs;
    renderer_ = &renderer;
}

bool FrontendBackdrop::ready() { return ensureLoaded(); }

bool FrontendBackdrop::ensureLoaded() {
    if (tried_) return loaded_;
    tried_ = true;
    if (!fs_ || !renderer_) return false;
    render::IRenderer& renderer = *renderer_;

    const float centreX = envFloat("FE_BD_X", 0.0f);
    const float centreY = envFloat("FE_BD_Y", 0.0f);
    float groundZ = 0.0f;
    carYaw_ = deg2rad(envFloat("FE_CAR_YAW", 132.7f));

    // --- Platform stage (FRONTEND/PLATFORMS/*.BIN) ------------------------
    const char* platformPath = std::getenv("FE_BD_PLATFORM");
    std::string platform = platformPath ? platformPath : "FRONTEND/PLATFORMS/PlatformCrib.BIN";
    auto arch = fs::openArchive(*fs_, platform);
    if (!arch) {
        core::logError(std::format("backdrop: cannot open {}", platform));
        return false;
    }
    auto model = assets::parseGeometry(*arch, "backdrop");
    if (!model) {
        core::logError("backdrop: no platform geometry parsed");
        return false;
    }
    std::vector<assets::GeometryPart> stageParts;
    for (auto& part : model->parts) {
        if (part.name.find("BACKDROP") == std::string::npos) continue;
        if (part.name.find("CAST_SHADOW_MAP") != std::string::npos) continue;
        // Skip giant skybox/shell parts (CURRGEN sphere): clear colour covers sky.
        core::Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        for (const core::Vec3& v : part.positions) {
            mn = {std::min(mn.x, v.x), std::min(mn.y, v.y), std::min(mn.z, v.z)};
            mx = {std::max(mx.x, v.x), std::max(mx.y, v.y), std::max(mx.z, v.z)};
        }
        float diag = std::sqrt((mx.x - mn.x) * (mx.x - mn.x) + (mx.y - mn.y) * (mx.y - mn.y) +
                               (mx.z - mn.z) * (mx.z - mn.z));
        if (diag > 250.0f) continue;
        stageParts.push_back(std::move(part));
    }
    model.reset();
    if (stageParts.empty()) {
        core::logWarn("backdrop: no BACKDROP parts in platform");
        return false;
    }
    groundZ = envFloat("FE_BD_Z", 0.0f);
    carPos_ = {centreX, centreY, groundZ};

    // Upload only textures the stage parts reference.
    std::unordered_set<std::uint32_t> needed;
    for (const auto& part : stageParts) {
        if (part.diffuseHash) needed.insert(part.diffuseHash);
        for (std::uint32_t h : part.textureHashes) needed.insert(h);
    }
    std::map<std::uint32_t, std::uint64_t> texByHash;
    for (assets::DecodedTexture& tex : assets::parseTextures(*arch)) {
        if (!needed.count(tex.hash)) continue;
        std::uint64_t id = uploadTexture(renderer, tex);
        if (!texByHash.count(tex.hash)) texByHash[tex.hash] = id;
    }
    for (const auto& part : stageParts) {
        std::uint64_t textureId = 0;
        if (part.diffuseHash) {
            if (auto it = texByHash.find(part.diffuseHash); it != texByHash.end())
                textureId = it->second;
        }
        if (textureId == 0) {
            for (std::uint32_t h : part.textureHashes) {
                if (auto it = texByHash.find(h); it != texByHash.end()) {
                    textureId = it->second;
                    break;
                }
            }
        }
        render::MeshData mesh;
        mesh.positions = part.positions;
        mesh.normals = part.normals;
        mesh.uvs = part.uvs;
        mesh.colors = part.colors;
        mesh.indices = part.indices;
        parts_.push_back({renderer.uploadMesh(mesh), textureId});
    }
    stageParts.clear();
    stageParts.shrink_to_fit();
    core::logInfo(std::format("backdrop: platform {} stage parts={} textures={}", platform,
                              parts_.size(), texByHash.size()));

    // --- Hero car (BMWM3GTR) ----------------------------------------------
    auto carArch = fs::openArchive(*fs_, "CARS/BMWM3GTR/GEOMETRY.BIN");
    auto carTexts = fs::openArchive(*fs_, "CARS/BMWM3GTR/TEXTURES.BIN");
    if (carArch) {
        auto car = assets::parseCarGeometry(*carArch, "BMWM3GTR");
        std::map<std::uint32_t, std::uint64_t> carTex;
        if (car && carTexts) {
            for (assets::DecodedTexture& tex : assets::parseTextures(*carTexts)) {
                std::uint64_t id = uploadTexture(renderer, tex);
                if (!carTex.count(tex.hash)) carTex[tex.hash] = id;
            }
            // Livery/vinyl layers live in VINYLS.BIN (+PREVINYL.BIN bases).
            for (const char* extra : {"CARS/BMWM3GTR/VINYLS.BIN", "CARS/BMWM3GTR/PREVINYL.BIN"}) {
                if (auto extraArch = fs::openArchive(*fs_, extra)) {
                    for (assets::DecodedTexture& tex : assets::parseTextures(*extraArch)) {
                        std::uint64_t id = uploadTexture(renderer, tex);
                        if (!carTex.count(tex.hash)) carTex[tex.hash] = id;
                    }
                }
            }
        }
        if (car) {
            // Best LOD per part group (name suffix _A=highest .. _E).
            std::map<std::string, char> bestLod;
            for (const auto& part : car->parts) {
                if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
                    part.name.back() >= 'A' && part.name.back() <= 'Z') {
                    std::string group = part.name.substr(0, part.name.size() - 2);
                    auto it = bestLod.find(group);
                    if (it == bestLod.end() || part.name.back() < it->second)
                        bestLod[group] = part.name.back();
                }
            }
            // Wheel arch measurement (same approach as the car viewer):
            // arch midpoint is the largest x gap between low wide verts.
            float frontArchX = 1.5f, rearArchX = -1.5f, outerY = 0.9f;
            const assets::GeometryPart* bodyPart = nullptr;
            size_t bestVerts = 0;
            for (const auto& p : car->parts)
                if (p.positions.size() > bestVerts) {
                    bestVerts = p.positions.size();
                    bodyPart = &p;
                }
            if (bodyPart) {
                auto measureArch = [&](bool rear, float fallback) {
                    std::vector<float> xs;
                    for (const core::Vec3& v : bodyPart->positions) {
                        if ((rear ? v.x < -0.8f : v.x > 0.8f) && std::abs(v.y) > 0.75f &&
                            v.z < 0.45f) {
                            xs.push_back(v.x);
                            outerY = std::max(outerY, std::abs(v.y));
                        }
                    }
                    if (xs.size() < 2) return fallback;
                    std::sort(xs.begin(), xs.end());
                    float bestGap = 0.0f, centre = (xs.front() + xs.back()) * 0.5f;
                    for (size_t i = 1; i < xs.size(); ++i)
                        if (xs[i] - xs[i - 1] > bestGap) {
                            bestGap = xs[i] - xs[i - 1];
                            centre = (xs[i] + xs[i - 1]) * 0.5f;
                        }
                    return bestGap > 0.2f ? centre : (xs.front() + xs.back()) * 0.5f;
                };
                frontArchX = measureArch(false, frontArchX);
                rearArchX = measureArch(true, rearArchX);
            }
            auto isWheelName = [](const std::string& n) {
                return n.find("FRONT_TIRE") != std::string::npos ||
                       n.find("REAR_TIRE") != std::string::npos ||
                       n.find("FRONT_BRAKE") != std::string::npos ||
                       n.find("REAR_BRAKE") != std::string::npos;
            };
            core::Vec3 wheelMn{1e30f, 1e30f, 1e30f}, wheelMx{-1e30f, -1e30f, -1e30f};
            bool hasWheel = false;
            for (const auto& part : car->parts) {
                if (!isWheelName(part.name)) continue;
                for (const core::Vec3& p : part.positions) {
                    hasWheel = true;
                    wheelMn = {std::min(wheelMn.x, p.x), std::min(wheelMn.y, p.y),
                               std::min(wheelMn.z, p.z)};
                    wheelMx = {std::max(wheelMx.x, p.x), std::max(wheelMx.y, p.y),
                               std::max(wheelMx.z, p.z)};
                }
            }
            float groundLocalZ = car->boundsMin.z;
            float wheelRadius = hasWheel ? (wheelMx.z - wheelMn.z) * 0.5f : 0.32f;
            core::Vec3 wheelCentre = hasWheel ? (wheelMn + wheelMx) * 0.5f : core::Vec3{};
            auto toWorld = [&](const core::Vec3& local) {
                core::Vec3 centred{local.x, local.y, local.z - groundLocalZ};
                return carPos_ + rotZ(centred, carYaw_);
            };
            for (const auto& part : car->parts) {
                if (part.name.find("DAMAGE") != std::string::npos) continue;
                if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
                    part.name.back() >= 'A' && part.name.back() <= 'Z') {
                    std::string group = part.name.substr(0, part.name.size() - 2);
                    if (bestLod[group] != part.name.back()) continue;
                }
                std::uint64_t textureId = 0;
                if (part.diffuseHash != 0) {
                    if (auto it = carTex.find(part.diffuseHash); it != carTex.end())
                        textureId = it->second;
                }
                // No textureHashes fallback: atlas fragments on body panels.
                bool frontTire = part.name.find("FRONT_TIRE") != std::string::npos;
                bool rearTire = part.name.find("REAR_TIRE") != std::string::npos;
                bool frontBrake = part.name.find("FRONT_BRAKE") != std::string::npos;
                bool rearBrake = part.name.find("REAR_BRAKE") != std::string::npos;
                bool isWheelPart = frontTire || rearTire || frontBrake || rearBrake;
                auto emit = [&](const render::MeshData& mesh) {
                    parts_.push_back({renderer.uploadMesh(mesh), textureId});
                };
                if (!isWheelPart) {
                    render::MeshData mesh;
                    mesh.positions.reserve(part.positions.size());
                    for (const core::Vec3& p : part.positions) mesh.positions.push_back(toWorld(p));
                    mesh.normals.reserve(part.normals.size());
                    for (const core::Vec3& n : part.normals)
                        mesh.normals.push_back(rotZ(n, carYaw_));
                    mesh.uvs = part.uvs;
                    mesh.colors = part.colors;
                    mesh.indices = part.indices;
                    if (textureId == 0 && part.name.find("BODY") != std::string::npos) {
                        for (core::Vec3& c : mesh.colors)
                            c = {c.x * 0.50f, c.y * 0.52f, c.z * 0.58f};
                    }
                    if (part.name.find("WINDOW") != std::string::npos) mesh.transparent = true;
                    emit(mesh);
                    continue;
                }
                float wheelWidth = hasWheel ? (wheelMx.y - wheelMn.y) : 0.22f;
                for (int axle = 0; axle < 2; ++axle) {
                    const bool front = axle == 0;
                    if (front ? !(frontBrake || frontTire) : !(rearBrake || rearTire || frontTire))
                        continue;
                    const float axleX = front ? frontArchX : rearArchX;
                    for (float side : {1.0f, -1.0f}) {
                        render::MeshData mesh;
                        mesh.positions.reserve(part.positions.size());
                        mesh.normals.reserve(part.normals.size());
                        core::Vec3 arch{axleX, side * (outerY - wheelWidth * 0.5f),
                                        groundLocalZ + wheelRadius};
                        for (size_t vi = 0; vi < part.positions.size(); ++vi) {
                            const core::Vec3& pt = part.positions[vi];
                            core::Vec3 local{pt.x - wheelCentre.x, side * (pt.y - wheelCentre.y),
                                             pt.z - wheelCentre.z};
                            mesh.positions.push_back(toWorld(arch + local));
                            const core::Vec3& n = part.normals[vi];
                            mesh.normals.push_back(rotZ({n.x, side * n.y, n.z}, carYaw_));
                        }
                        mesh.uvs = part.uvs;
                        mesh.colors = part.colors;
                        mesh.indices = part.indices;
                        if (side < 0)
                            for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
                                std::swap(mesh.indices[t + 1], mesh.indices[t + 2]);
                        emit(mesh);
                    }
                }
            }
            core::logInfo(std::format("backdrop: car textures={} total parts={}", carTex.size(),
                                      parts_.size()));
        }
    }
    // Soft contact shadow quad under the hero car.
    {
        render::MeshData quad;
        quad.transparent = true;
        quad.opacity = 0.38f;
        float hl = 2.7f, hw = 1.25f;
        core::Vec3 corners[4] = {{-hl, -hw, 0}, {hl, -hw, 0}, {hl, hw, 0}, {-hl, hw, 0}};
        for (const core::Vec3& c : corners) {
            quad.positions.push_back(carPos_ + rotZ(c, carYaw_) + core::Vec3{0, 0, 0.04f});
            quad.normals.push_back({0, 0, 1});
            quad.uvs.push_back({0, 0});
            quad.colors.push_back({0, 0, 0});
        }
        quad.indices = {0, 1, 2, 0, 2, 3};
        shadowMesh_ = renderer.uploadMesh(quad);
    }
    loaded_ = true;
    return true;
}

void FrontendBackdrop::render(render::IRenderer& renderer, int windowW, int windowH) {
    if (!ensureLoaded() || parts_.empty()) return;
    float aspect =
        windowH > 0 ? static_cast<float>(windowW) / static_cast<float>(windowH) : 1.7778f;
    float fov = deg2rad(envFloat("FE_CAM_FOV", 55.0f));
    float dist = envFloat("FE_CAM_DIST", 7.0f);
    float camH = envFloat("FE_CAM_H", 0.55f);
    float camYawRel = deg2rad(envFloat("FE_CAM_YAW", -32.0f));
    float roll = deg2rad(envFloat("FE_CAM_ROLL", 7.3f));
    core::Vec3 lookOffset = rotZ({1.2f, -0.3f, 0.3f}, carYaw_);
    core::Vec3 target = carPos_ + lookOffset + core::Vec3{0, 0, 0.35f};
    core::Vec3 eye;
    const char* modeEnv = std::getenv("FE_CAM_MODE");
    if (modeEnv && std::strcmp(modeEnv, "linear") == 0) {
        core::Vec3 camDir = rotZ({1, 0, 0}, carYaw_ + camYawRel);
        eye = carPos_ + camDir * dist + core::Vec3{0, 0, camH + 0.35f};
    } else {
        // Orbit camera from angle3 fields: radius @80=5.5, azimuth @60=97.7deg,
        // elevation @84=-3deg (env-tunable FE_CAM_AZ/FE_CAM_EL/FE_CAM_DIST).
        float az = deg2rad(envFloat("FE_CAM_AZ", 97.7f));
        float el = deg2rad(envFloat("FE_CAM_EL", -3.0f));
        float r = envFloat("FE_CAM_DIST", envFloat("FE_CAM_R", 5.5f));
        core::Vec3 dir{std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el)};
        eye = target + dir * r;
    }
    core::Vec3 fwd = target - eye;
    float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
    if (fl > 1e-6f) fwd = fwd * (1.0f / fl);
    core::Vec3 right{fwd.y * 1.0f - fwd.z * 0.0f, fwd.z * 0.0f - fwd.x * 1.0f, 0.0f};
    // right = normalize(cross(fwd, up0)) with up0 = +Z
    right = {fwd.y, -fwd.x, 0.0f};
    float rl = std::sqrt(right.x * right.x + right.y * right.y);
    if (rl > 1e-6f) right = right * (1.0f / rl);
    core::Vec3 up0{right.y * fwd.z - right.z * fwd.y, right.z * fwd.x - right.x * fwd.z,
                   right.x * fwd.y - right.y * fwd.x};
    core::Vec3 up = up0 * std::cos(roll) + right * std::sin(roll);
    core::Mat4 view = core::Mat4::lookAt(eye, target, up);
    core::Mat4 proj = core::Mat4::perspective(fov, aspect, 0.1f, 800.0f);
    renderer.setTint({1, 1, 1});
    renderer.setWireframe(false);
    for (const auto& [mesh, tex] : parts_) {
        renderer.setMatrices(view, proj, core::Mat4::identity());
        renderer.bindTexture(tex);
        renderer.drawMesh(mesh);
    }
    if (shadowMesh_ != 0) {
        renderer.setMatrices(view, proj, core::Mat4::identity());
        renderer.bindTexture(0);
        renderer.drawMesh(shadowMesh_);
    }
}

}  // namespace nfsmw::app
