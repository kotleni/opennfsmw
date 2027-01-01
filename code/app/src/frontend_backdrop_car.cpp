// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend_backdrop.hpp>
#include <app/light_materials.hpp>
#include <app/viewer.hpp>
#include <assets/geometry.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <map>
#include <unordered_set>

namespace nfsmw::app {
namespace {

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

}  // namespace

// Hero car for the backdrop: best-LOD car geometry with wheel arch
// placement in world space (carPos_/carYaw_), cached per car name.
// Falls back to BMWM3GTR when the requested car cannot be loaded.
const FrontendBackdrop::CarAssets* FrontendBackdrop::ensureCar(const std::string& carName) {
    auto cached = cars_.find(carName);
    if (cached != cars_.end()) {
        if (cached->second.ok) return &cached->second;
        if (carName == "BMWM3GTR") return nullptr;
        return cars_.count("BMWM3GTR") ? &cars_["BMWM3GTR"] : ensureCar("BMWM3GTR");
    }
    CarAssets assets;
    auto fail = [&](const std::string& why) -> const CarAssets* {
        core::logWarn(std::format("backdrop: car {} unavailable ({})", carName, why));
        const CarAssets* stored = &cars_.emplace(carName, std::move(assets)).first->second;
        if (carName == "BMWM3GTR") return nullptr;
        const CarAssets* fallback = ensureCar("BMWM3GTR");
        return fallback && fallback->ok ? fallback : stored;
    };
    if (!fs_ || !renderer_) return fail("no fs/renderer");
    const std::string geoPath = "CARS/" + carName + "/GEOMETRY.BIN";
    const std::string texPath = "CARS/" + carName + "/TEXTURES.BIN";
    auto carArch = fs::openArchive(*fs_, geoPath);
    auto carTexts = fs::openArchive(*fs_, texPath);
    if (!carArch) return fail("no geometry archive");
    auto car = assets::parseCarGeometry(*carArch, carName);
    if (!car) return fail("geometry parse failed");
    std::map<std::uint32_t, std::uint64_t> carTex;
    std::map<std::uint32_t, std::string> carTexNames;
    std::unordered_set<std::uint32_t> referenced;
    for (const auto& part : car->parts) {
        referenced.insert(part.diffuseHash);
        for (std::uint32_t h : part.textureHashes) referenced.insert(h);
    }
    auto uploadTex = [&](assets::DecodedTexture& tex) {
        if (!referenced.count(tex.hash)) return;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = toRenderFormat(tex.format);
        data.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
        data.pixels = std::move(tex.pixels);
        std::uint64_t id = renderer_->uploadTexture(data);
        if (!carTex.count(tex.hash)) {
            carTex[tex.hash] = id;
            carTexNames[tex.hash] = tex.name;
        }
    };
    auto addTextures = [&](fs::IArchive& archive) {
        for (assets::DecodedTexture& tex : assets::parseTextures(archive)) uploadTex(tex);
    };
    if (carTexts) addTextures(*carTexts);
    // Livery/vinyl layers live in VINYLS.BIN (+PREVINYL.BIN bases).
    for (const char* extra : {"VINYLS.BIN", "PREVINYL.BIN"}) {
        const std::string path = "CARS/" + carName + "/" + extra;
        if (auto extraArch = fs::openArchive(*fs_, path)) addTextures(*extraArch);
    }
    // Shared car textures (glass, decals, masks) from global bundles.
    for (assets::DecodedTexture& tex : assets::loadSharedCarTextures(*fs_)) uploadTex(tex);
    auto lightMats = loadLightMaterials(*fs_);
    auto resolveMaterial = [&](const assets::GeometryPart& part, const CarPartTexturePick& pick) {
        if (part.lightMaterialHash != 0) {
            if (auto it = lightMats.find(part.lightMaterialHash); it != lightMats.end())
                return it->second;
        }
        if (pick.paint) return paintMaterialParams(carPaintColor());
        if (part.effectId == 5) return glassMaterialParams();
        if (part.effectId == 4) return defaultCarMaterialParams();
        return render::MaterialParams{};
    };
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
                if ((rear ? v.x < -0.8f : v.x > 0.8f) && std::abs(v.y) > 0.75f && v.z < 0.45f) {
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
        CarPartTexturePick pick = pickCarPartTexture(part, carName, carTex, carTexNames);
        if (pick.skip) continue;
        std::uint64_t textureId = pick.id;
        std::uint64_t normalId = 0, specId = 0;
        if (part.effectId == 1 || part.effectId == 3) {
            size_t d = static_cast<size_t>(part.diffuseSlot);
            if (d + 2 < part.textureHashes.size()) {
                if (auto it = carTex.find(part.textureHashes[d + 2]); it != carTex.end())
                    normalId = it->second;
            }
            if (d + 1 < part.textureHashes.size()) {
                if (auto it = carTex.find(part.textureHashes[d + 1]); it != carTex.end())
                    specId = it->second;
            }
        }
        bool frontTire = part.name.find("FRONT_TIRE") != std::string::npos;
        bool rearTire = part.name.find("REAR_TIRE") != std::string::npos;
        bool frontBrake = part.name.find("FRONT_BRAKE") != std::string::npos;
        bool rearBrake = part.name.find("REAR_BRAKE") != std::string::npos;
        bool isWheelPart = frontTire || rearTire || frontBrake || rearBrake;
        auto emit = [&](const render::MeshData& mesh) {
            assets.parts.push_back({renderer_->uploadMesh(mesh), textureId, normalId, specId});
        };
        if (!isWheelPart) {
            render::MeshData mesh;
            mesh.positions.reserve(part.positions.size());
            for (const core::Vec3& p : part.positions) mesh.positions.push_back(toWorld(p));
            mesh.normals.reserve(part.normals.size());
            for (const core::Vec3& n : part.normals) mesh.normals.push_back(rotZ(n, carYaw_));
            mesh.uvs = part.uvs;
            mesh.colors = part.colors;
            mesh.colorAlphas = part.colorAlphas;
            mesh.tangents = part.tangents;
            mesh.uvs1 = part.uvs1;
            mesh.indices = part.indices;
            mesh.effectId = static_cast<int>(part.effectId);
            mesh.material = resolveMaterial(part, pick);
            if (part.effectId == 5) mesh.transparent = true;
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
                mesh.colorAlphas = part.colorAlphas;
                mesh.tangents = part.tangents;
                mesh.uvs1 = part.uvs1;
                mesh.indices = part.indices;
                mesh.effectId = static_cast<int>(part.effectId);
                mesh.material = resolveMaterial(part, pick);
                mesh.alphaCutout = true;  // square wheel textures: corners lie outside the tire
                if (side < 0)
                    for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
                        std::swap(mesh.indices[t + 1], mesh.indices[t + 2]);
                emit(mesh);
            }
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
        assets.shadowMesh = renderer_->uploadMesh(quad);
    }
    assets.ok = true;
    core::logInfo(std::format("backdrop: car {} textures={} parts={}", carName, carTex.size(),
                              assets.parts.size()));
    return &cars_.emplace(carName, std::move(assets)).first->second;
}

}  // namespace nfsmw::app
