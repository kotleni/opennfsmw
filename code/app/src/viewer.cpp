// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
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
namespace {

// True when the mip0 alpha channel encodes real transparency:
// bimodal cutout alpha (leaf cards, fences, barriers — texels near 0 or
// opaque, few in between) or mostly-opaque alpha with variation below it.
// Uniform alpha (an unused channel) and smooth gradient alpha (blend-mask
// textures rendered as opaque colour detail) do not count. DXT1 uses its
// 1-bit alpha: texels are transparent only in 3-colour blocks.
bool decodedTextureHasAlpha(assets::TextureFormat format, const std::vector<std::byte>& pixels) {
    float minA = 1.0f, maxA = 0.0f;
    double sum = 0.0;
    long long count = 0, mid = 0, zero = 0;
    size_t blocks = pixels.size() / 16;
    auto add = [&](float a) {
        minA = std::min(minA, a);
        maxA = std::max(maxA, a);
        sum += a;
        ++count;
        if (a > 0.05f && a < 0.95f) ++mid;
        if (a <= 0.05f) ++zero;
    };
    for (size_t b = 0; b < blocks; ++b) {
        const std::byte* blk = pixels.data() + b * 16;
        if (format == assets::TextureFormat::Dxt1) {
            unsigned c0 =
                static_cast<unsigned char>(blk[0]) | (static_cast<unsigned char>(blk[1]) << 8);
            unsigned c1 =
                static_cast<unsigned char>(blk[2]) | (static_cast<unsigned char>(blk[3]) << 8);
            std::uint32_t bits = 0;
            std::memcpy(&bits, blk + 4, 4);
            for (int i = 0; i < 16; ++i) {
                unsigned idx = (bits >> (2 * i)) & 3u;
                add(c0 <= c1 && idx == 3 ? 0.0f : 1.0f);
            }
        } else if (format == assets::TextureFormat::Dxt3) {
            for (int i = 0; i < 8; ++i) {
                unsigned v = static_cast<unsigned char>(blk[i]);
                add(static_cast<float>(v & 0x0Fu) / 15.0f);
                add(static_cast<float>(v >> 4) / 15.0f);
            }
        } else {  // DXT5: interpolated alpha, 16 texels via 3-bit indices
            unsigned a0 = static_cast<unsigned char>(blk[0]);
            unsigned a1 = static_cast<unsigned char>(blk[1]);
            unsigned table[8];
            table[0] = a0;
            table[1] = a1;
            if (a0 > a1) {
                for (int i = 1; i <= 6; ++i) table[i + 1] = ((7 - i) * a0 + i * a1) / 7;
            } else {
                for (int i = 1; i <= 4; ++i) table[i + 1] = ((5 - i) * a0 + i * a1) / 5;
                table[6] = 0;
                table[7] = 255;
            }
            std::uint64_t bits = 0;
            std::memcpy(&bits, blk + 2, 6);
            for (int i = 0; i < 16; ++i)
                add(static_cast<float>(table[(bits >> (3 * i)) & 7]) / 255.0f);
        }
    }
    if (blocks == 0 || count == 0 || maxA <= minA) return false;
    double mean = sum / static_cast<double>(count);
    double midFrac = static_cast<double>(mid) / static_cast<double>(count);
    double zeroFrac = static_cast<double>(zero) / static_cast<double>(count);
    if (midFrac >= 0.6) return false;  // smooth gradient blend mask: opaque
    if (format == assets::TextureFormat::Dxt1) return zeroFrac >= 0.02;
    return mean >= 0.5 || midFrac < 0.5;
}

}  // namespace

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
    // Upload every decoded car texture once, keyed by trailer hash.
    // --texture NAME forces a single texture; "NONE" disables; empty
    // selects per part by its 0x134012 hashes (auto material binding).
    std::map<std::uint32_t, std::uint64_t> textureByHash;
    std::uint64_t forcedTexture = 0;
    bool texturesEnabled = textureSubstring != "NONE";
    if (texturesEnabled) {
        for (const char* texFile : {"TEXTURES.BIN", "VINYLS.BIN", "PREVINVAL.BIN"}) {
            if (auto texArchive = fs::openArchive(fs, std::format("CARS/{}/{}", car, texFile))) {
                for (assets::DecodedTexture& tex : assets::parseTextures(*texArchive)) {
                    render::TextureData data;
                    data.width = tex.width;
                    data.height = tex.height;
                    data.format =
                        tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                        : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                        : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                     : render::TextureFormat::Dxt5;
                    data.hasAlpha = decodedTextureHasAlpha(tex.format, tex.pixels);
                    data.pixels = std::move(tex.pixels);
                    std::uint64_t id = renderer.uploadTexture(data);
                    if (!textureByHash.count(tex.hash)) textureByHash[tex.hash] = id;
                    if (!textureSubstring.empty() && forcedTexture == 0 &&
                        tex.name.find(textureSubstring) != std::string::npos) {
                        forcedTexture = id;
                        core::logInfo(std::format("viewer: forced texture {} ({}x{})", tex.name,
                                                  tex.width, tex.height));
                    }
                }
            }
        }
    }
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
    for (const assets::GeometryPart& part : model_->parts) {
        if (!showDamage && part.name.find("DAMAGE") != std::string::npos) continue;
        if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
            part.name.back() >= 'A' && part.name.back() <= 'Z') {
            std::string group = part.name.substr(0, part.name.size() - 2);
            if (bestLod[group] != part.name.back()) continue;
        }
        std::uint64_t textureId = forcedTexture;
        if (textureId == 0 && texturesEnabled && textureSubstring.empty()) {
            if (part.diffuseHash != 0) {
                if (auto it = textureByHash.find(part.diffuseHash); it != textureByHash.end())
                    textureId = it->second;
            }
        }
        // No textureHashes fallback: those are atlas/material entries;
        // binding them paints random atlas fragments on body panels.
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
            mesh.indices = part.indices;
            if (textureId == 0 && part.name.find("BODY") != std::string::npos) {
                // Procedural paint (no texture record): tint greyscale AO colours.
                for (core::Vec3& c : mesh.colors) c = {c.x * 0.50f, c.y * 0.52f, c.z * 0.58f};
            }
            if (part.name.find("WINDOW") != std::string::npos) mesh.transparent = true;
            if (textureId == 0 && part.name.find("WINDOW") != std::string::npos) {
                // Glass is a shader material (no texture entry): shade it dark.
                for (core::Vec3& c : mesh.colors) c = {c.x * 0.10f, c.y * 0.12f, c.z * 0.17f};
            }
            viewParts_.push_back({renderer.uploadMesh(mesh), textureId});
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
                mesh.indices = part.indices;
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
                    corner.parts.push_back({renderer.uploadMesh(mesh), textureId});
                } else {
                    for (core::Vec3& p : mesh.positions) p += arch;
                    viewParts_.push_back({renderer.uploadMesh(mesh), textureId});
                }
            }
        }
    }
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
    std::map<std::uint64_t, render::MeshData> merged;
    for (const assets::GeometryPart& part : worldParts) {
        if (part.name.find("DAMAGE") != std::string::npos) continue;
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
        render::MeshData& out = merged[textureId];
        std::uint32_t offset = static_cast<std::uint32_t>(out.positions.size());
        out.positions.insert(out.positions.end(), part.positions.begin(), part.positions.end());
        out.normals.insert(out.normals.end(), part.normals.begin(), part.normals.end());
        out.uvs.insert(out.uvs.end(), part.uvs.begin(), part.uvs.end());
        out.colors.insert(out.colors.end(), part.colors.begin(), part.colors.end());
        for (std::uint32_t i : part.indices) out.indices.push_back(offset + i);
    }
    core::logInfo(
        std::format("viewer: track textures={} untexturedParts={} shadowOverlaysSkipped={}",
                    textureByHash.size(), untexturedParts, shadowOverlayParts));
    for (auto& [textureId, mesh] : merged)
        viewParts_.push_back({renderer.uploadMesh(mesh), textureId});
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
        renderer.drawMesh(part.mesh);
    }
    renderer.bindTexture(0);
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
            renderer.drawMesh(part.mesh);
        }
    }
    renderer.bindTexture(0);
}

void CarViewer::draw(render::IRenderer& renderer, float aspect) const {
    core::Vec3 eye{center_.x + dist_ * std::cos(pitch_) * std::cos(yaw_),
                   center_.y + dist_ * std::cos(pitch_) * std::sin(yaw_),
                   center_.z + dist_ * std::sin(pitch_)};
    core::Mat4 view = core::Mat4::lookAt(eye, center_, core::Vec3{0, 0, 1});
    core::Mat4 proj =
        core::Mat4::perspective(0.9f, aspect > 0.0f ? aspect : 1.0f,
                                std::max(0.05f, dist_ * 0.002f), dist_ * 10.0f + 1000.0f);
    drawWith(renderer, view, proj, core::Mat4::identity());
    drawWheels(renderer, view, proj, core::Mat4::identity(), 0.0f, 0.0f, {});
}

}  // namespace nfsmw::app
