// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/viewer.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>
#include <map>

namespace nfsmw::app {

bool CarViewer::init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
                     const std::string& textureSubstring, bool showDamage) {
    car_ = car;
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
        if (auto texArchive = fs::openArchive(fs, std::format("CARS/{}/TEXTURES.BIN", car))) {
            for (assets::DecodedTexture& tex : assets::parseTextures(*texArchive)) {
                render::TextureData data;
                data.width = tex.width;
                data.height = tex.height;
                data.format =
                    tex.format == assets::TextureFormat::Dxt1   ? render::TextureFormat::Dxt1
                    : tex.format == assets::TextureFormat::Dxt3 ? render::TextureFormat::Dxt3
                                                                : render::TextureFormat::Dxt5;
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
    // Measured front-wheel placement (pivot hierarchy not yet decoded):
    // arch centroid + outer width from the largest body part's geometry.
    float frontArchX = 1.5f;
    float outerY = 0.9f;
    float groundZ = model_->boundsMin.z;
    if (const assets::GeometryPart* bodyPart = nullptr; true) {
        size_t best = 0;
        for (const auto& p : model_->parts)
            if (p.positions.size() > best) {
                best = p.positions.size();
                bodyPart = &p;
            }
        if (bodyPart) {
            float minX = 1e30f, maxX = -1e30f;
            for (const core::Vec3& v : bodyPart->positions) {
                if (v.x > 0.8f && std::abs(v.y) > 0.75f && v.z < 0.45f) {
                    minX = std::min(minX, v.x);
                    maxX = std::max(maxX, v.x);
                    outerY = std::max(outerY, std::abs(v.y));
                }
            }
            if (maxX > minX) frontArchX = (minX + maxX) * 0.5f;
        }
    }
    auto localCenter = [](const assets::GeometryPart& part, core::Vec3& center, core::Vec3& size) {
        center = part.positions.empty() ? core::Vec3{} : part.positions.front();
        core::Vec3 mn = center, mx = center;
        for (const core::Vec3& p : part.positions) {
            mn.x = std::min(mn.x, p.x);
            mn.y = std::min(mn.y, p.y);
            mn.z = std::min(mn.z, p.z);
            mx.x = std::max(mx.x, p.x);
            mx.y = std::max(mx.y, p.y);
            mx.z = std::max(mx.z, p.z);
        }
        center = (mn + mx) * 0.5f;
        size = mx - mn;
    };
    for (const assets::GeometryPart& part : model_->parts) {
        if (!showDamage && part.name.find("DAMAGE") != std::string::npos) continue;
        if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
            part.name.back() >= 'A' && part.name.back() <= 'Z') {
            std::string group = part.name.substr(0, part.name.size() - 2);
            if (bestLod[group] != part.name.back()) continue;
        }
        std::uint64_t textureId = forcedTexture;
        if (textureId == 0 && texturesEnabled && textureSubstring.empty()) {
            for (std::uint32_t hash : part.textureHashes) {
                if (auto it = textureByHash.find(hash); it != textureByHash.end()) {
                    textureId = it->second;
                    break;
                }
            }
        }
        bool isWheelPart = part.name.find("FRONT_TIRE") != std::string::npos ||
                           part.name.find("FRONT_BRAKE") != std::string::npos;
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
            if (textureId == 0 && part.name.find("WINDOW") != std::string::npos) {
                // Glass is a shader material (no texture entry): shade it dark.
                for (core::Vec3& c : mesh.colors) c = {c.x * 0.10f, c.y * 0.12f, c.z * 0.17f};
            }
            viewParts_.push_back({renderer.uploadMesh(mesh), textureId});
            continue;
        }
        // Front tire/brake: local-space parts placed at both front arches.
        core::Vec3 lc, lsize;
        localCenter(part, lc, lsize);
        float radius = lsize.z * 0.5f;
        float trackCenterY = outerY - lsize.y * 0.5f;
        for (float side : {1.0f, -1.0f}) {
            ++renderedParts_;
            renderedVerts_ += part.positions.size();
            renderedIndices_ += part.indices.size();
            render::MeshData mesh;
            mesh.positions.reserve(part.positions.size());
            mesh.normals.reserve(part.normals.size());
            for (size_t i = 0; i < part.positions.size(); ++i) {
                const core::Vec3& p = part.positions[i];
                mesh.positions.push_back({frontArchX + (p.x - lc.x),
                                          side * trackCenterY + side * (p.y - lc.y),
                                          groundZ + radius + (p.z - lc.z)});
                const core::Vec3& n = part.normals[i];
                mesh.normals.push_back({n.x, side * n.y, n.z});
            }
            mesh.uvs = part.uvs;
            mesh.colors = part.colors;
            mesh.indices = part.indices;
            if (side < 0) {
                for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
                    std::swap(mesh.indices[t + 1], mesh.indices[t + 2]);
            }
            viewParts_.push_back({renderer.uploadMesh(mesh), textureId});
        }
    }
    resetCamera();
    core::logInfo(
        std::format("viewer: {} loaded ({} parts, {} verts)", car, partCount(), vertexCount()));
    return true;
}

void CarViewer::resetCamera() {
    center_ = (model_->boundsMin + model_->boundsMax) * 0.5f;
    core::Vec3 size = model_->boundsMax - model_->boundsMin;
    radius_ = std::max(size.length() * 0.5f, 0.5f);
    yaw_ = 0.7f;
    pitch_ = 0.32f;
    dist_ = radius_ * 2.4f;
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

void CarViewer::draw(render::IRenderer& renderer, float aspect) const {
    core::Vec3 eye{center_.x + dist_ * std::cos(pitch_) * std::cos(yaw_),
                   center_.y + dist_ * std::cos(pitch_) * std::sin(yaw_),
                   center_.z + dist_ * std::sin(pitch_)};
    core::Mat4 view = core::Mat4::lookAt(eye, center_, core::Vec3{0, 0, 1});
    core::Mat4 proj = core::Mat4::perspective(0.9f, aspect > 0.0f ? aspect : 1.0f, 0.05f, 1000.0f);
    renderer.setMatrices(view, proj, core::Mat4::identity());
    for (const ViewPart& part : viewParts_) {
        renderer.bindTexture(part.texture);
        renderer.drawMesh(part.mesh);
    }
    renderer.bindTexture(0);
}

}  // namespace nfsmw::app
