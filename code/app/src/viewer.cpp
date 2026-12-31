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
    for (const assets::GeometryPart& part : model_->parts) {
        if (!showDamage && part.name.find("DAMAGE") != std::string::npos) continue;
        if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
            part.name.back() >= 'A' && part.name.back() <= 'Z') {
            std::string group = part.name.substr(0, part.name.size() - 2);
            if (bestLod[group] != part.name.back()) continue;
        }
        ++renderedParts_;
        renderedVerts_ += part.positions.size();
        renderedIndices_ += part.indices.size();
        render::MeshData mesh;
        mesh.positions = part.positions;
        mesh.normals = part.normals;
        mesh.uvs = part.uvs;
        mesh.colors = part.colors;
        mesh.indices = part.indices;
        std::uint64_t textureId = forcedTexture;
        if (textureId == 0 && texturesEnabled && textureSubstring.empty()) {
            for (std::uint32_t hash : part.textureHashes) {
                if (auto it = textureByHash.find(hash); it != textureByHash.end()) {
                    textureId = it->second;
                    break;
                }
            }
        }
        viewParts_.push_back({renderer.uploadMesh(mesh), textureId});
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
