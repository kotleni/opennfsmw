// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/viewer.hpp>
#include <map>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <format>
#include <fs/archive.hpp>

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
    render::MeshData merged;
    merged.positions.reserve(static_cast<size_t>(model_->totalVertices));
    merged.normals.reserve(static_cast<size_t>(model_->totalVertices));
    merged.uvs.reserve(static_cast<size_t>(model_->totalVertices));
    merged.colors.reserve(static_cast<size_t>(model_->totalVertices));
    merged.indices.reserve(static_cast<size_t>(model_->totalIndices));
    // Parts come in LOD groups (name suffix _A=highest detail .. _E);
    // render only the best LOD per group or every level z-fights.
    std::map<std::string, char> bestLod;
    for (const assets::GeometryPart& part : model_->parts) {
        if (part.name.size() > 2 && part.name[part.name.size() - 2] == '_' &&
            part.name.back() >= 'A' && part.name.back() <= 'Z') {
            std::string group = part.name.substr(0, part.name.size() - 2);
            auto it = bestLod.find(group);
            if (it == bestLod.end() || part.name.back() < it->second) bestLod[group] = part.name.back();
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
        std::uint32_t offset = static_cast<std::uint32_t>(merged.positions.size());
        merged.positions.insert(merged.positions.end(), part.positions.begin(),
                                part.positions.end());
        merged.normals.insert(merged.normals.end(), part.normals.begin(), part.normals.end());
        merged.uvs.insert(merged.uvs.end(), part.uvs.begin(), part.uvs.end());
        merged.colors.insert(merged.colors.end(), part.colors.begin(), part.colors.end());
        for (std::uint32_t i : part.indices) merged.indices.push_back(offset + i);
    }
    meshId_ = renderer.uploadMesh(merged);
    if (!textureSubstring.empty()) {
        if (auto texArchive = fs::openArchive(fs, std::format("CARS/{}/TEXTURES.BIN", car))) {
            for (assets::DecodedTexture& tex : assets::parseTextures(*texArchive)) {
                if (tex.name.find(textureSubstring) == std::string::npos) continue;
                render::TextureData data;
                data.width = tex.width;
                data.height = tex.height;
                data.format =
                    tex.format == assets::TextureFormat::Dxt1   ? render::TextureFormat::Dxt1
                    : tex.format == assets::TextureFormat::Dxt3 ? render::TextureFormat::Dxt3
                                                                : render::TextureFormat::Dxt5;
                data.pixels = std::move(tex.pixels);
                renderer.bindTexture(renderer.uploadTexture(data));
                core::logInfo(
                    std::format("viewer: texture {} ({}x{})", tex.name, tex.width, tex.height));
                break;
            }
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
    renderer.drawMesh(meshId_);
}

}  // namespace nfsmw::app
