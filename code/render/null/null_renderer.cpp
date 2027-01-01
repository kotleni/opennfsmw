// SPDX-License-Identifier: GPL-2.0-only
#include "null_renderer.hpp"

namespace nfsmw::render {

bool NullRenderer::init(const RendererDesc& desc) {
    width_ = desc.width;
    height_ = desc.height;
    stats_ = {};
    stats_.name = "null";
    return true;
}

void NullRenderer::shutdown() {}

void NullRenderer::beginFrame() { ++stats_.frames; }

void NullRenderer::endFrame() {}

void NullRenderer::resize(int width, int height) {
    width_ = width;
    height_ = height;
}

void NullRenderer::clear(const core::Color&) { ++stats_.clears; }

std::uint64_t NullRenderer::uploadMesh(const MeshData&) {
    ++stats_.meshes;
    return nextId_++;
}

void NullRenderer::drawMesh(std::uint64_t) { ++stats_.drawCalls; }

std::uint64_t NullRenderer::uploadTexture(const TextureData&) {
    ++stats_.textures;
    return nextId_++;
}

void NullRenderer::bindTexture(std::uint64_t textureId) { boundTexture_ = textureId; }

void NullRenderer::setMatrices(const core::Mat4&, const core::Mat4&, const core::Mat4&) {}

void NullRenderer::setWireframe(bool enabled) { wireframe_ = enabled; }

void NullRenderer::setTint(const core::Vec3& tint) { tint_ = tint; }

void NullRenderer::setLightRig(const LightRig&) {}

void NullRenderer::setAtmosphere(const Atmosphere&) {}

void NullRenderer::bindEnvironmentMap(std::uint64_t) {}

void NullRenderer::bindNormalTexture(std::uint64_t) {}

void NullRenderer::bindSpecularTexture(std::uint64_t) {}

void NullRenderer::bindReflectionTexture(std::uint64_t) {}

void NullRenderer::deleteTexture(std::uint64_t) {}

std::uint64_t NullRenderer::renderReflectionMap(
    const core::Mat4&, const core::Mat4&, float, int, int,
    const std::function<void(const core::Mat4&, const core::Mat4&)>&) {
    return 0;
}

void NullRenderer::renderShadowMap(const core::Mat4&, const core::Mat4&, int,
                                   const std::function<void(const core::Mat4&, const core::Mat4&)>&) {}

void NullRenderer::setShadowStrength(float) {}

void NullRenderer::setPostParams(float, float, const core::Vec3&, float, float, const float*, const float*, bool) {}

void NullRenderer::bindPostGainMap(std::uint64_t) {}

std::uint64_t NullRenderer::captureEnvironmentMap(const core::Vec3&, int,
                                                  const std::function<void(const core::Mat4&, const core::Mat4&)>&) {
    return 0;
}

std::optional<FrameCapture> NullRenderer::captureFrame() { return std::nullopt; }

RendererStats NullRenderer::stats() const { return stats_; }

}  // namespace nfsmw::render
