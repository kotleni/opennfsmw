// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <render/renderer.hpp>

namespace nfsmw::render {

// Headless renderer: validates the frame protocol, draws nothing.
class NullRenderer final : public IRenderer {
   public:
    bool init(const RendererDesc& desc) override;
    void shutdown() override;
    void beginFrame() override;
    void endFrame() override;
    void resize(int width, int height) override;
    void clear(const core::Color& color) override;
    std::uint64_t uploadMesh(const MeshData& mesh) override;
    void drawMesh(std::uint64_t meshId) override;
    std::uint64_t uploadTexture(const TextureData& texture) override;
    void bindTexture(std::uint64_t textureId) override;
    void setMatrices(const core::Mat4& view, const core::Mat4& projection,
                     const core::Mat4& model) override;
    void setWireframe(bool enabled) override;
    void setTint(const core::Vec3& tint) override;
    void setLightRig(const LightRig& rig) override;
    void setAtmosphere(const Atmosphere& atmosphere) override;
    void bindEnvironmentMap(std::uint64_t textureId) override;
    void bindNormalTexture(std::uint64_t textureId) override;
    void bindSpecularTexture(std::uint64_t textureId) override;
    void bindReflectionTexture(std::uint64_t textureId) override;
    void deleteTexture(std::uint64_t textureId) override;
    std::uint64_t renderReflectionMap(
        const core::Mat4& view, const core::Mat4& proj, float planeZ, int width, int height,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) override;
    void renderShadowMap(
        const core::Mat4& view, const core::Mat4& proj, int size,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawCasters) override;
    void setShadowStrength(float strength) override;
    void setPostParams(float desaturation, float bloomIntensity, const core::Vec3& bloomTint,
                       float blackBloomIntensity, float speedBlur, const float* splineX = nullptr,
                       const float* splineY = nullptr, bool splineOn = false) override;
    void bindPostGainMap(std::uint64_t textureId) override;
    std::uint64_t captureEnvironmentMap(
        const core::Vec3& center, int size,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) override;
    std::optional<FrameCapture> captureFrame() override;
    RendererStats stats() const override;
    RenderAPI api() const override { return RenderAPI::Null; }

   private:
    RendererStats stats_{};
    int width_ = 0;
    int height_ = 0;
    std::uint64_t nextId_ = 1;
    std::uint64_t boundTexture_ = 0;
    bool wireframe_ = false;
    core::Vec3 tint_{1, 1, 1};
};

}  // namespace nfsmw::render
