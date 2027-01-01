// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/light_materials.hpp>
#include <app/viewer.hpp>
#include <assets/scenery.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/archive.hpp>
#include <map>
#include <unordered_set>

namespace nfsmw::app {
namespace {}  // namespace

bool CarViewer::init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
                     const std::string& textureSubstring, bool showDamage) {
    car_ = car;
    wheelCorners_ = {};
    std::string geoPath = std::format("CARS/{}/GEOMETRY.BIN", car);
    auto archive = fs::openArchive(fs, geoPath);
    if (!archive) {
        core::logError(std::format("viewer: cannot open {}", geoPath));
        return false;
    }
    model_ = assets::parseCarGeometry(*archive, car);
    if (!model_) {
        core::logError(std::format("viewer: no recognizable geometry in {}", geoPath));
        return false;
    }
    // Hatch spoiler for the Punto: wings live in a separate archive
    // (CARS/SPOILER_HATCH, authored at the origin) and mount on the
    // generic rear-deck pivot node 0xc93b73fd stored in the car's
    // BASE solid 0x13401a records (see docs/FORMATS.md 3.6).
    {
        std::string lowerCar = car;
        std::transform(lowerCar.begin(), lowerCar.end(), lowerCar.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lowerCar == "punto") {
            constexpr std::uint32_t kSpoilerSlotHash = 0xC93B73FDu;
            const core::Mat4* slotMatrix = nullptr;
            for (const assets::GeometryPart& part : model_->parts) {
                for (const assets::PivotRecord& rec : part.pivots) {
                    if (rec.hash == kSpoilerSlotHash) {
                        slotMatrix = &rec.matrix;
                        break;
                    }
                }
                if (slotMatrix) break;
            }
            if (!slotMatrix) {
                core::logWarn("viewer: Punto rear-deck pivot 0xc93b73fd not found, spoiler skipped");
            } else if (auto spArc = fs::openArchive(fs, "CARS/SPOILER_HATCH/GEOMETRY.BIN")) {
                if (auto spModel = assets::parseCarGeometry(*spArc, car)) {
                    const core::Mat4& m = *slotMatrix;
                    auto xform = [&](const core::Vec3& v) {
                        return core::Vec3{m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z + m.m[12],
                                          m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z + m.m[13],
                                          m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z + m.m[14]};
                    };
                    auto xformN = [&](const core::Vec3& v) {
                        return core::Vec3{m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z,
                                          m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z,
                                          m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z}
                            .normalized();
                    };
                    int added = 0;
                    core::Vec3 bMn{1e30f, 1e30f, 1e30f}, bMx{-1e30f, -1e30f, -1e30f};
                    for (assets::GeometryPart& part : spModel->parts) {
                        if (part.name.find("STYLE01") == std::string::npos) continue;
                        if (part.name.size() < 2 || part.name.back() != 'A') continue;
                        for (core::Vec3& v : part.positions) {
                            v = xform(v);
                            bMn.x = std::min(bMn.x, v.x); bMx.x = std::max(bMx.x, v.x);
                            bMn.y = std::min(bMn.y, v.y); bMx.y = std::max(bMx.y, v.y);
                            bMn.z = std::min(bMn.z, v.z); bMx.z = std::max(bMx.z, v.z);
                        }
                        for (core::Vec3& n : part.normals) n = xformN(n);
                        model_->parts.push_back(std::move(part));
                        ++added;
                    }
                    core::logInfo(
                        std::format("viewer: spoiler on pivot 0xc93b73fd bounds x[{:.2f},{:.2f}] z[{:.2f},{:.2f}] ({} parts)",
                                    bMn.x, bMx.x, bMn.z, bMx.z, added));
                }
            }
        }
    }
    // Exhaust tip: the small rear-low tip cluster merged into the
    // bodywork (dozens of verts at the rear bumper, low z, offset
    // to one side). Derived from geometry, not hardcoded offsets.
    {
        float bestArea = 1e30f;
        for (const assets::GeometryPart& part : model_->parts) {
            if (part.positions.size() > 200) continue;
            core::Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
            for (const core::Vec3& v : part.positions) {
                mn.x = std::min(mn.x, v.x); mx.x = std::max(mx.x, v.x);
                mn.y = std::min(mn.y, v.y); mx.y = std::max(mx.y, v.y);
                mn.z = std::min(mn.z, v.z); mx.z = std::max(mx.z, v.z);
            }
            core::Vec3 c = (mn + mx) * 0.5f;
            if (c.x < -1.8f && c.z < 0.12f && std::abs(c.y) > 0.15f && std::abs(c.y) < 0.6f) {
                float area = (mx.x - mn.x) * (mx.y - mn.y);
                if (area < bestArea) {
                    bestArea = area;
                    exhaustTipLocal_ = c;
                }
            }
        }
        if (bestArea < 1e29f)
            core::logInfo(std::format("viewer: exhaust tip derived at ({:.2f}, {:.2f}, {:.2f})",
                                      exhaustTipLocal_.x, exhaustTipLocal_.y, exhaustTipLocal_.z));
    }
    // Upload every decoded car texture once, keyed by trailer hash.
    // --texture NAME forces a single texture; "NONE" disables; empty
    // selects per part by its 0x134012 hashes (auto material binding).
    std::map<std::uint32_t, std::uint64_t> textureByHash;
    std::map<std::uint32_t, std::string> textureNameByHash;
    std::uint64_t forcedTexture = 0;
    bool texturesEnabled = textureSubstring != "NONE";
    if (texturesEnabled)
        forcedTexture = loadCarTextures(fs, renderer, car, model_->parts, textureSubstring,
                                        textureByHash, textureNameByHash);
    auto lightMats = loadLightMaterials(fs);
    auto textureIsMask = [&](const assets::GeometryPart& part) {
        for (std::uint32_t h : part.textureHashes) {
            auto it = textureNameByHash.find(h);
            if (it != textureNameByHash.end() &&
                it->second.find("MASK") != std::string::npos)
                return true;
        }
        return false;
    };
    auto resolveMaterial = [&](const assets::GeometryPart& part, const CarPartTexturePick& pick) {
        const bool isBrake = part.name.find("BRAKELIGHT") != std::string::npos;
        const bool isHead = part.name.find("HEADLIGHT") != std::string::npos;
        const bool isLensGlass = part.name.find("GLASS") != std::string::npos;
        render::MaterialParams params;
        bool resolved = false;
        if (part.lightMaterialHash != 0) {
            if (auto it = lightMats.find(part.lightMaterialHash); it != lightMats.end()) {
                params = it->second;
                resolved = true;
            }
        }
        if (!resolved) {
            if (pick.paint) params = paintMaterialParams(carPaintColor());
            else if (pick.glass && !textureIsMask(part)) params = glassMaterialParams();
            else if (part.effectId == 5) params = glassMaterialParams();
            else if (part.effectId == 4) params = defaultCarMaterialParams();
        } else if (pick.glass && !textureIsMask(part)) {
            // Resolved glass records are brighter through the env
            // term and a raised alpha floor than their authored
            // values suggest against a dark captured cube.
            params.envMin *= 1.8f;
            params.envRange *= 1.8f;
            params.alphaMin = std::max(params.alphaMin, 0.55f);
        }
        if (isBrake || isHead) {
            float k = isLensGlass ? 0.5f : 1.0f;
            params.emissive = isBrake ? core::Vec3{5.0f * k, 0.25f * k, 0.15f * k}
                                      : core::Vec3{3.5f * k, 3.2f * k, 2.4f * k};
            params.hasParams = true;
        }
        return params;
    };
    // Parts come in LOD groups (name suffix _A=highest detail .. _E);
    // render only the best LOD per group or every level z-fights.
    std::map<std::string, char> bestLod;
    for (const assets::GeometryPart& part : model_->parts) {
        if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
            part.name.back() >= 'A' && part.name.back() <= 'Z') {
            std::string group = part.name.substr(0, part.name.size() - 2);
            auto it = bestLod.find(group);
            if (it == bestLod.end() || part.name.back() < it->second)
                bestLod[group] = part.name.back();
        }
    }
    // Measured wheel-arch placement: in each half of the largest body
    // part, the arch midpoint is the largest x gap between low, wide verts.
    float frontArchX = 1.5f;
    float rearArchX = -1.5f;
    float outerY = 0.9f;
    float rearOuterY = 0.9f;
    float groundZ = model_->boundsMin.z;
    if (const assets::GeometryPart* bodyPart = nullptr; true) {
        size_t best = 0;
        for (const auto& p : model_->parts)
            if (p.positions.size() > best) {
                best = p.positions.size();
                bodyPart = &p;
            }
        if (bodyPart) {
            auto measureArch = [](const assets::GeometryPart& body, bool rear, float fallback,
                                  float& outer) {
                std::vector<float> xs;
                for (const core::Vec3& v : body.positions) {
                    if ((rear ? v.x < -0.8f : v.x > 0.8f) && std::abs(v.y) > 0.75f && v.z < 0.45f) {
                        xs.push_back(v.x);
                        outer = std::max(outer, std::abs(v.y));
                    }
                }
                if (xs.size() < 2) return fallback;
                std::sort(xs.begin(), xs.end());
                float bestGap = 0.0f;
                float center = (xs.front() + xs.back()) * 0.5f;
                for (size_t i = 1; i < xs.size(); ++i) {
                    if (xs[i] - xs[i - 1] > bestGap) {
                        bestGap = xs[i] - xs[i - 1];
                        center = (xs[i] + xs[i - 1]) * 0.5f;
                    }
                }
                return bestGap > 0.2f ? center : (xs.front() + xs.back()) * 0.5f;
            };
            frontArchX = measureArch(*bodyPart, false, frontArchX, outerY);
            rearArchX = measureArch(*bodyPart, true, rearArchX, rearOuterY);
            // Physics wheel centres (ecar offsets) are more reliable
            // for axle X than the arch-gap heuristic; Y stays
            // measured (physics Y is a suspension-arm point, quoted
            // outboard of the visual tire centre).
            {
                std::string lowerCar2 = car;
                std::transform(lowerCar2.begin(), lowerCar2.end(), lowerCar2.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (auto attr = fs.read("GLOBAL/attributes.bin")) {
                    if (auto tuning = assets::loadCarTuning(*attr, lowerCar2);
                        tuning && tuning->found) {
                        const auto& offs = tuning->tireOffsets;
                        if (std::abs(offs[0][0]) > 0.1f && std::abs(offs[2][0]) > 0.1f) {
                            frontArchX = offs[0][0];
                            rearArchX = offs[2][0];
                            core::logInfo(std::format(
                                "viewer: wheel axles from physics offsets front={:.2f} rear={:.2f}",
                                frontArchX, rearArchX));
                        }
                    }
                }
            }
        }
    }
    // Wheel solids are local-space around the wheel centre in x/z, with
    // width along +y from the inner face. Align every subpart to that
    // shared centre so rim, disc and caliper keep their local offsets.
    core::Vec3 wheelMn{1e30f, 1e30f, 1e30f};
    core::Vec3 wheelMx{-1e30f, -1e30f, -1e30f};
    bool hasWheelLocal = false;
    auto isWheelName = [](const std::string& name) {
        return name.find("FRONT_TIRE") != std::string::npos ||
               name.find("REAR_TIRE") != std::string::npos ||
               name.find("FRONT_BRAKE") != std::string::npos ||
               name.find("REAR_BRAKE") != std::string::npos;
    };
    for (const assets::GeometryPart& part : model_->parts) {
        if (!isWheelName(part.name)) continue;
        for (const core::Vec3& p : part.positions) {
            hasWheelLocal = true;
            wheelMn.x = std::min(wheelMn.x, p.x);
            wheelMn.y = std::min(wheelMn.y, p.y);
            wheelMn.z = std::min(wheelMn.z, p.z);
            wheelMx.x = std::max(wheelMx.x, p.x);
            wheelMx.y = std::max(wheelMx.y, p.y);
            wheelMx.z = std::max(wheelMx.z, p.z);
        }
    }
    core::Vec3 wheelLocalCenter = hasWheelLocal ? (wheelMn + wheelMx) * 0.5f : core::Vec3{};
    float wheelRadius = hasWheelLocal ? (wheelMx.z - wheelMn.z) * 0.5f : 0.32f;
    float wheelWidth = hasWheelLocal ? (wheelMx.y - wheelMn.y) : 0.22f;
    float wheelCenterZ = groundZ + wheelRadius;
    bool hasBaseSolid = false;
    for (const assets::GeometryPart& part : model_->parts)
        if (part.name.find("_BASE_") != std::string::npos) hasBaseSolid = true;
    for (const assets::GeometryPart& part : model_->parts) {
        if (!showDamage && part.name.find("DAMAGE") != std::string::npos) continue;
        // Stock trim only: KIT00 (or BASE) solids; other kits and
        // STYLE hood variants are aftermarket parts that would
        // otherwise render stacked over the stock bodywork.
        {
            size_t kitPos = part.name.find("_KIT0");
            if (kitPos != std::string::npos && kitPos + 5 < part.name.size() &&
                part.name[kitPos + 5] != '0')
                continue;
            if (hasBaseSolid && part.name.find("_STYLE") != std::string::npos &&
                part.name.find("SPOILER") == std::string::npos)
                continue;
        }
        if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
            part.name.back() >= 'A' && part.name.back() <= 'Z') {
            std::string group = part.name.substr(0, part.name.size() - 2);
            if (bestLod[group] != part.name.back()) continue;
        }
        CarPartTexturePick pick = pickCarPartTexture(part, car, textureByHash, textureNameByHash);
        if (pick.skip) continue;
        std::uint64_t textureId = pick.id;
        std::uint64_t normalId = 0, specId = 0;
        if (part.effectId == 1 || part.effectId == 3) {
            size_t d = static_cast<size_t>(part.diffuseSlot);
            if (d + 2 < part.textureHashes.size()) {
                if (auto it = textureByHash.find(part.textureHashes[d + 2]); it != textureByHash.end())
                    normalId = it->second;
            }
            if (d + 1 < part.textureHashes.size()) {
                if (auto it = textureByHash.find(part.textureHashes[d + 1]); it != textureByHash.end())
                    specId = it->second;
            }
        }
        if (!texturesEnabled)
            textureId = 0;
        else if (forcedTexture != 0)
            textureId = forcedTexture;
        // Glass keeps its resolved diffuse (WINDOW_FRONT); the
        // GlossyWindow family + material ramps shade it.
        bool frontTire = part.name.find("FRONT_TIRE") != std::string::npos;
        bool rearTire = part.name.find("REAR_TIRE") != std::string::npos;
        bool frontBrake = part.name.find("FRONT_BRAKE") != std::string::npos;
        bool rearBrake = part.name.find("REAR_BRAKE") != std::string::npos;
        bool isWheelPart = frontTire || rearTire || frontBrake || rearBrake;
        if (!isWheelPart) {
            ++renderedParts_;
            renderedVerts_ += part.positions.size();
            renderedIndices_ += part.indices.size();
            render::MeshData mesh;
            mesh.positions = part.positions;
            mesh.normals = part.normals;
            mesh.uvs = part.uvs;
            mesh.colors = part.colors;
            mesh.colorAlphas = part.colorAlphas;
            mesh.tangents = part.tangents;
            mesh.uvs1 = part.uvs1;
            mesh.indices = part.indices;
            mesh.effectId = static_cast<int>(part.effectId);
            mesh.material = resolveMaterial(part, pick);
            if (part.effectId == 5) mesh.transparent = true;
            if (pick.glass && !textureIsMask(part)) mesh.transparent = true;
            viewParts_.push_back({renderer.uploadMesh(mesh), textureId, normalId, specId});
            continue;
        }
        // No rear tire solid: FRONT_TIRE serves both axles. Tires stay
        // axle-centred per corner (FL, FR, RL, RR); brakes stay baked.
        const bool isTirePart = frontTire || rearTire;
        for (int axle = 0; axle < 2; ++axle) {
            const bool front = axle == 0;
            if (front ? !(frontBrake || frontTire) : !(rearBrake || rearTire || frontTire))
                continue;
            const float axleX = front ? frontArchX : rearArchX;
            const float axleOuterY = front ? outerY : rearOuterY;
            for (float side : {1.0f, -1.0f}) {
                ++renderedParts_;
                renderedVerts_ += part.positions.size();
                renderedIndices_ += part.indices.size();
                render::MeshData mesh;
                mesh.positions.reserve(part.positions.size());
                mesh.normals.reserve(part.normals.size());
                for (size_t i = 0; i < part.positions.size(); ++i) {
                    const core::Vec3& p = part.positions[i];
                    mesh.positions.push_back({p.x - wheelLocalCenter.x,
                                              side * (p.y - wheelLocalCenter.y),
                                              p.z - wheelLocalCenter.z});
                    const core::Vec3& n = part.normals[i];
                    mesh.normals.push_back({n.x, side * n.y, n.z});
                }
                mesh.uvs = part.uvs;
                mesh.colors = part.colors;
                mesh.colorAlphas = part.colorAlphas;
                mesh.tangents = part.tangents;
                mesh.uvs1 = part.uvs1;
                mesh.indices = part.indices;
                mesh.effectId = static_cast<int>(part.effectId);
                mesh.material = resolveMaterial(part, pick);
                // Wheel solids are effect 4 (excluded from the world
                // cutout rule), but their square sidewall/backing
                // textures use alpha for the round outline: the
                // TIRE_BACK quad especially renders as a black slab
                // past the tire radius without discards.
                mesh.alphaCutout = true;
                if (side < 0)
                    for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
                        std::swap(mesh.indices[t + 1], mesh.indices[t + 2]);
                core::Vec3 arch{axleX, side * (axleOuterY - wheelWidth * 0.5f), wheelCenterZ};
                if (isTirePart) {
                    WheelAssembly& corner = wheelCorners_[(front ? 0 : 2) + (side > 0 ? 0 : 1)];
                    corner.archPosition = arch;
                    corner.radius = wheelRadius;
                    corner.front = front;
                    corner.left = side > 0;
                    corner.parts.push_back(
                        {renderer.uploadMesh(mesh), textureId, normalId, specId});
                } else {
                    for (core::Vec3& p : mesh.positions) p += arch;
                    viewParts_.push_back(
                        {renderer.uploadMesh(mesh), textureId, normalId, specId});
                }
            }
        }
    }
    // Dark studio environment cube (clear colour) for paint/glass reflections.
    renderer.clear(core::Color{0.10f, 0.11f, 0.14f, 1.0f});
    envMapId_ = renderer.captureEnvironmentMap(core::Vec3{0, 0, 0.6f}, 64,
                                               [](const core::Mat4&, const core::Mat4&) {});
    renderer.bindEnvironmentMap(envMapId_);
    renderer.bindPostGainMap(loadGainMapTexture(fs, renderer));
    resetCamera();
    core::logInfo(
        std::format("viewer: {} loaded ({} parts, {} verts)", car, partCount(), vertexCount()));
    return true;
}

void CarViewer::setCameraOverride(float dist, bool hasTarget, float targetX, float targetY,
                                  float pitch) {
    distOverride_ = dist;
    pitchOverride_ = pitch;
    hasTargetOverride_ = hasTarget;
    targetOverrideX_ = targetX;
    targetOverrideY_ = targetY;
    if (model_) resetCamera();
}

bool CarViewer::initTrack(fs::IFileSystem& fs, render::IRenderer& renderer) {
    trackMode_ = true;
    car_ = "L2RA";
    auto archive = fs::openArchive(fs, "TRACKS/STREAML2RA.BUN");
    if (!archive) {
        core::logError("viewer: cannot open TRACKS/STREAML2RA.BUN");
        return false;
    }
    model_ = assets::parseGeometry(*archive, "L2RA");
    if (!model_) {
        core::logError("viewer: no recognizable track geometry");
        return false;
    }
    // Track textures: parseTextures decodes the raw DXT bundles in this
    // archive (hash at record +36), keyed here by that hash.
    std::map<std::uint32_t, std::uint64_t> textureByHash;
    if (auto texArchive = fs::openArchive(fs, "TRACKS/STREAML2RA.BUN")) {
        for (assets::DecodedTexture& tex : assets::parseTextures(*texArchive)) {
            render::TextureData data;
            data.width = tex.width;
            data.height = tex.height;
            data.format = tex.format == assets::TextureFormat::Dxt1   ? render::TextureFormat::Dxt1
                          : tex.format == assets::TextureFormat::Dxt3 ? render::TextureFormat::Dxt3
                                                                      : render::TextureFormat::Dxt5;
            data.hasAlpha = decodedTextureHasAlpha(tex.format, tex.pixels);
            data.pixels = std::move(tex.pixels);
            std::uint64_t id = renderer.uploadTexture(data);
            if (!textureByHash.count(tex.hash)) textureByHash[tex.hash] = id;
        }
    }
    // World placement comes from scenery instances (shared solids are
    // placed per instance; world-baked solids carry identity instances).
    std::vector<assets::SceneryInstance> instances = assets::parseSceneryInstances(*archive);
    // Race/pursuit boundary panels are not free-roam scenery: drop their
    // instances (their collision barriers are already excluded as grouped).
    {
        std::unordered_set<std::uint32_t> barrierSolids;
        for (const assets::GeometryPart& part : model_->parts)
            if (part.name.find("TRACKBARRIER") != std::string::npos)
                barrierSolids.insert(part.solidHash);
        if (!barrierSolids.empty())
            instances.erase(std::remove_if(instances.begin(), instances.end(),
                                           [&](const assets::SceneryInstance& inst) {
                                               return barrierSolids.count(inst.solidHash) != 0;
                                           }),
                            instances.end());
    }
    std::vector<assets::GeometryPart> worldParts = assets::buildWorldParts(*model_, instances);
    core::logInfo(std::format("viewer: track instances {} ({} placed parts)", instances.size(),
                              worldParts.size()));
    if (worldParts.empty()) worldParts = model_->parts;
    // Merge parts by texture to keep draw calls sane (~20k submeshes).
    // Camera framing uses bounds of rendered parts only (excludes sky/ocean scale).
    core::Vec3 camMn{1e30f, 1e30f, 1e30f}, camMx{-1e30f, -1e30f, -1e30f};
    long untexturedParts = 0, shadowOverlayParts = 0;
    auto trackLightMats = loadLightMaterials(fs);
    std::map<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t, int>, render::MeshData> merged;
    for (const assets::GeometryPart& part : worldParts) {
        if (part.name.find("DAMAGE") != std::string::npos) continue;
        // Oil-stain decals carry an opaque black splatter texture whose
        // blend mode is not reproduced; drawing them opaque leaves a
        // black rectangle over the lot. Skip them.
        if (part.name.find("OILSTAIN") != std::string::npos) continue;
        // SHD_* are shadow-overlay copies; drawn opaque they cover roads.
        if (part.name.rfind("SHD_", 0) == 0) {
            ++shadowOverlayParts;
            continue;
        }
        // Skip panorama backdrops (PAN_*/SKYDOME): legit giant silhouette
        // cards that read as debris from orbit views; remain in the model.
        if (part.name.find("PAN_") != std::string::npos ||
            part.name.find("SKYDOME") != std::string::npos ||
            part.name.find("SHADOWTEST") != std::string::npos ||
            part.name.find("OCEAN") != std::string::npos)
            continue;
        ++renderedParts_;
        renderedVerts_ += part.positions.size();
        renderedIndices_ += part.indices.size();
        std::uint64_t textureId = 0;
        if (part.diffuseHash != 0) {
            if (auto it = textureByHash.find(part.diffuseHash); it != textureByHash.end())
                textureId = it->second;
        }
        if (textureId == 0) {
            for (std::uint32_t hash : part.textureHashes) {
                if (auto it = textureByHash.find(hash); it != textureByHash.end()) {
                    textureId = it->second;
                    break;
                }
            }
        }
        if (textureId == 0) ++untexturedParts;
        for (const core::Vec3& p : part.positions) {
            camMn.x = std::min(camMn.x, p.x);
            camMn.y = std::min(camMn.y, p.y);
            camMn.z = std::min(camMn.z, p.z);
            camMx.x = std::max(camMx.x, p.x);
            camMx.y = std::max(camMx.y, p.y);
            camMx.z = std::max(camMx.z, p.z);
        }
        int eff = static_cast<int>(part.effectId);
        // Track effect-5 groups are matte building facades carrying no
        // light-material record; the GlossyWindow ramp (no ambient
        // term) shades them near-black. Render them with the world
        // family instead (eff4 keeps the car-family shading).
        if (eff == 5) eff = 0;
        std::uint64_t nId = 0, sId = 0;
        if (part.effectId == 1 || part.effectId == 3) {
            size_t d = static_cast<size_t>(part.diffuseSlot);
            if (d + 2 < part.textureHashes.size()) {
                if (auto it = textureByHash.find(part.textureHashes[d + 2]); it != textureByHash.end())
                    nId = it->second;
            }
            if (d + 1 < part.textureHashes.size()) {
                if (auto it = textureByHash.find(part.textureHashes[d + 1]); it != textureByHash.end())
                    sId = it->second;
            }
        }
        render::MeshData& out = merged[{textureId, nId, sId, eff}];
        out.effectId = eff;
        bool matResolved = false;
        if (part.lightMaterialHash != 0) {
            if (auto it = trackLightMats.find(part.lightMaterialHash); it != trackLightMats.end()) {
                out.material = it->second;
                matResolved = true;
            }
        }
        // Track effect-4/5 groups carry no light-material hash in the
        // data (0xFF/none): fall back to a bright ramp instead of zero
        // ramps, which shade pure black. (The dark car-glass ramp is
        // wrong here: these are diffuse building facades.)
        if (!matResolved && (part.effectId == 5 || part.effectId == 4))
            out.material = defaultCarMaterialParams();
        std::uint32_t offset = static_cast<std::uint32_t>(out.positions.size());
        out.positions.insert(out.positions.end(), part.positions.begin(), part.positions.end());
        out.normals.insert(out.normals.end(), part.normals.begin(), part.normals.end());
        out.uvs.insert(out.uvs.end(), part.uvs.begin(), part.uvs.end());
        out.colors.insert(out.colors.end(), part.colors.begin(), part.colors.end());
        out.colorAlphas.insert(out.colorAlphas.end(), part.colorAlphas.begin(), part.colorAlphas.end());
        out.tangents.insert(out.tangents.end(), part.tangents.begin(), part.tangents.end());
        out.uvs1.insert(out.uvs1.end(), part.uvs1.begin(), part.uvs1.end());
        for (std::uint32_t i : part.indices) out.indices.push_back(offset + i);
    }
    core::logInfo(
        std::format("viewer: track textures={} untexturedParts={} shadowOverlaysSkipped={}",
                    textureByHash.size(), untexturedParts, shadowOverlayParts));
    for (auto& [key, mesh] : merged)
        viewParts_.push_back(
            {renderer.uploadMesh(mesh), std::get<0>(key), std::get<1>(key), std::get<2>(key)});
    // Sky dome (SKYDOME_XENON): raw model-space parts, drawn
    // camera-relative; the merged track pass skips them.
    skyParts_.clear();
    for (const assets::GeometryPart& part : model_->parts) {
        if (part.name != "SKYDOME_XENON") continue;
        render::MeshData mesh;
        mesh.positions = part.positions;
        mesh.normals = part.normals;
        mesh.uvs = part.uvs;
        mesh.uvs1 = part.uvs1;
        mesh.colors = part.colors;
        mesh.colorAlphas = part.colorAlphas;
        mesh.indices = part.indices;
        mesh.effectId = static_cast<int>(part.effectId);
        std::uint64_t texId = 0;
        if (auto it = textureByHash.find(part.diffuseHash); it != textureByHash.end()) texId = it->second;
        skyParts_.push_back({renderer.uploadMesh(mesh), texId, texId, texId});
    }
    heightGrid_ = assets::buildHeightGrid(worldParts);
    collisionWorld_ = assets::loadCollisionWorld(*archive);
    core::logInfo(std::format("viewer: collision packs={} instances={} tris={} barriers={}",
                              collisionWorld_->packCount, collisionWorld_->instanceCount,
                              collisionWorld_->triangles.size(), collisionWorld_->barriers.size()));
    if (camMn.x < camMx.x) {
        camCenter_ = (camMn + camMx) * 0.5f;
        camRadius_ = std::max((camMx - camMn).length() * 0.5f, 0.5f);
        hasCamBounds_ = true;
    }
    {
        core::Vec3 center{camCenter_.x, camCenter_.y, camMn.z + 1.0f};
        renderer.clear(core::Color{0.37f, 0.60f, 1.0f, 1.0f});
        int envSize = 128;
        if (const char* e = std::getenv("NFSMW_ENV_SIZE")) envSize = std::max(16, std::atoi(e));
        envMapId_ = renderer.captureEnvironmentMap(center, envSize, [&](const core::Mat4& view,
                                                                        const core::Mat4& proj) {
            drawWith(renderer, view, proj, core::Mat4::identity());
        });
        renderer.bindEnvironmentMap(envMapId_);
    }
    resetCamera();
    core::logInfo(std::format("viewer: track {} loaded ({} parts, {} verts, {} draw groups)", car_,
                              partCount(), vertexCount(), viewParts_.size()));
    return true;
}

void CarViewer::resetCamera() {
    center_ = (model_->boundsMin + model_->boundsMax) * 0.5f;
    core::Vec3 size = model_->boundsMax - model_->boundsMin;
    radius_ = std::max(size.length() * 0.5f, 0.5f);
    if (hasCamBounds_) {
        center_ = camCenter_;
        radius_ = camRadius_;
    }
    yaw_ = 0.7f;
    pitch_ = trackMode_ ? 0.85f : 0.32f;
    dist_ = radius_ * (trackMode_ ? 1.15f : 2.4f);
    if (hasTargetOverride_) {
        center_.x = targetOverrideX_;
        center_.y = targetOverrideY_;
        center_.z = model_->boundsMin.z + 2.0f;
        if (heightGrid_) {
            if (auto h = assets::sampleHeight(*heightGrid_, center_.x, center_.y))
                center_.z = *h + 2.0f;
        }
    }
    if (distOverride_ > 0.0f) dist_ = distOverride_;
    if (pitchOverride_ >= 0.0f) pitch_ = pitchOverride_;
}

void CarViewer::update(const platform::IWindow& window) {
    platform::MouseState mouse = window.mouseState();
    if (mouse.left || mouse.right) {
        yaw_ += mouse.dx * 0.006f;
        pitch_ -= mouse.dy * 0.006f;
        pitch_ = std::clamp(pitch_, -1.45f, 1.45f);
    }
    if (mouse.wheel != 0.0f) {
        dist_ = std::clamp(dist_ * std::exp(-mouse.wheel * 0.09f), radius_ * 0.4f, radius_ * 14.0f);
    }
    bool reset = window.isKeyDown(platform::Key::R);
    if (reset && !prevResetKey_) resetCamera();
    prevResetKey_ = reset;
}

void CarViewer::drawWith(render::IRenderer& renderer, const core::Mat4& view,
                         const core::Mat4& proj, const core::Mat4& model) const {
    renderer.setMatrices(view, proj, model);
    for (const ViewPart& part : viewParts_) {
        renderer.bindTexture(part.texture);
        renderer.bindNormalTexture(part.normalTexture);
        renderer.bindSpecularTexture(part.specularTexture);
        renderer.drawMesh(part.mesh);
    }
    renderer.bindTexture(0);
    renderer.bindNormalTexture(0);
    renderer.bindSpecularTexture(0);
    if (trackMode_ && !skyParts_.empty()) {
        const auto& vm = view.m;
        core::Vec3 camPos{-(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]),
                          -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]),
                          -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14])};
        renderer.setMatrices(view, proj, core::Mat4::translation(camPos));
        for (const ViewPart& part : skyParts_) {
            renderer.bindTexture(part.texture);
            renderer.bindNormalTexture(part.normalTexture);
            renderer.bindSpecularTexture(part.specularTexture);
            renderer.drawMesh(part.mesh);
        }
        renderer.bindTexture(0);
        renderer.bindNormalTexture(0);
        renderer.bindSpecularTexture(0);
        renderer.setMatrices(view, proj, model);
    }
}

void CarViewer::drawWheels(render::IRenderer& renderer, const core::Mat4& view,
                           const core::Mat4& proj, const core::Mat4& bodyPose, float steerLeftRad,
                           float steerRightRad, const std::array<float, 4>& spinAngles) const {
    for (size_t i = 0; i < wheelCorners_.size(); ++i) {
        const WheelAssembly& corner = wheelCorners_[i];
        if (corner.parts.empty()) continue;
        float steer = corner.front ? (corner.left ? steerLeftRad : steerRightRad) : 0.0f;
        // Ry(+) moves the top toward +x on both sides (mirror flips only y).
        core::Mat4 model = bodyPose * core::Mat4::translation(corner.archPosition) *
                           core::Mat4::rotationZ(steer) * core::Mat4::rotationY(spinAngles[i]);
        renderer.setMatrices(view, proj, model);
        for (const ViewPart& part : corner.parts) {
            renderer.bindTexture(part.texture);
            renderer.bindNormalTexture(part.normalTexture);
            renderer.bindSpecularTexture(part.specularTexture);
            renderer.drawMesh(part.mesh);
        }
    }
    renderer.bindTexture(0);
}

void CarViewer::draw(render::IRenderer& renderer, float aspect) const {
    renderer.bindEnvironmentMap(envMapId_);
    core::Vec3 eye{center_.x + dist_ * std::cos(pitch_) * std::cos(yaw_),
                   center_.y + dist_ * std::cos(pitch_) * std::sin(yaw_),
                   center_.z + dist_ * std::sin(pitch_)};
    core::Mat4 view = core::Mat4::lookAt(eye, center_, core::Vec3{0, 0, 1});
    core::Mat4 proj =
        core::Mat4::perspective(0.9f, aspect > 0.0f ? aspect : 1.0f,
                                std::max(0.05f, dist_ * 0.002f), dist_ * 10.0f + 1000.0f);
    {
        core::Vec3 sun = frontendLightRig().dir[0];
        core::Vec3 obbCenter, obbHalf;
        modelBounds(obbCenter, obbHalf);
        ShadowCamera sc = shadowCameraFitted(view, proj, sun, core::Mat4::identity(), obbCenter,
                                             obbHalf);
        renderer.renderShadowMap(sc.view, sc.proj, 1024, [&](const core::Mat4& lview,
                                                             const core::Mat4& lproj) {
            drawWith(renderer, lview, lproj, core::Mat4::identity());
        });
        float strength = 0.1f + 0.8f * std::clamp((sun.z - 0.14f) / 0.537f, 0.0f, 1.0f);
        renderer.setShadowStrength(strength);
    }
    drawWith(renderer, view, proj, core::Mat4::identity());
    drawWheels(renderer, view, proj, core::Mat4::identity(), 0.0f, 0.0f, {});
}

}  // namespace nfsmw::app
