// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <map>
#include <render/renderer.hpp>

#include "gl_loader.hpp"

namespace nfsmw::render {

// OpenGL driver: textured triangle meshes, original-family materials.
// A Vulkan driver can replace this behind the same IRenderer interface.
class GlRenderer final : public IRenderer {
   public:
    bool init(const RendererDesc& desc) override;
    void shutdown() override;
    void beginFrame() override;
    void endFrame() override;
    void resize(int width, int height) override;
    void clear(const core::Color& color) override;
    std::uint64_t uploadMesh(const MeshData& mesh) override;
    void updateMesh(std::uint64_t meshId, const MeshData& mesh) override;
    void drawMesh(std::uint64_t meshId) override;
    std::uint64_t uploadTexture(const TextureData& texture) override;
    void bindTexture(std::uint64_t textureId) override;
    void setMatrices(const core::Mat4& view, const core::Mat4& projection,
                     const core::Mat4& model) override;
    void setWireframe(bool enabled) override;
    void setDepthTestEnabled(bool enabled) override;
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
                       float blackBloomIntensity, float speedBlur, const float* blackY = nullptr,
                       const float* colourY = nullptr, bool splineOn = false) override;
    void bindPostGainMap(std::uint64_t textureId) override;
    std::uint64_t captureEnvironmentMap(
        const core::Vec3& center, int size,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) override;
    std::optional<FrameCapture> captureFrame() override;
    RendererStats stats() const override;
    RenderAPI api() const override { return RenderAPI::OpenGL; }

   private:
    struct GlMesh {
        GLuint vao = 0;
        GLuint position = 0, normal = 0, uv = 0, color = 0, indices = 0, tangent = 0, uv1 = 0;
        std::uint32_t indexCount = 0;
        std::uint32_t vertexCount = 0;
        bool transparent = false;
        bool alphaCutout = false;
        float opacity = 1.0f;
        int effectId = -1;
        MaterialParams material{};
    };

    bool compileProgram();
    bool compilePostProgram();
    void createSceneTargets();
    void deleteSceneTargets();
    void presentPost();
    void deleteMesh(GlMesh& mesh);

    GlFunctions gl_;
    GLuint program_ = 0;
    std::map<std::uint64_t, GlMesh> meshes_;
    std::map<std::uint64_t, GLuint> textures_;
    std::map<std::uint64_t, bool> textureHasAlpha_;
    std::uint64_t nextId_ = 1;
    std::uint64_t boundTexture_ = 0;
    core::Mat4 view_ = core::Mat4::identity();
    core::Mat4 projection_ = core::Mat4::identity();
    core::Mat4 model_ = core::Mat4::identity();
    core::Vec3 tint_{1, 1, 1};
    LightRig rig_{};
    Atmosphere atmosphere_{};
    std::uint64_t boundEnvironment_ = 0;
    std::uint64_t boundNormal_ = 0;
    std::uint64_t boundSpecular_ = 0;
    std::uint64_t boundReflection_ = 0;
    core::Color lastClear_{0, 0, 0, 1};
    bool capturing_ = false;
    bool debugShadow_ = false;
    GLuint sceneFbo_ = 0;
    GLuint sceneColor_ = 0;
    GLuint sceneDepth_ = 0;
    GLuint postProgram_ = 0;
    GLuint postVao_ = 0;
    std::map<std::string, GLint> postUniforms_;
    std::uint64_t boundGainMap_ = 0;
    bool presented_ = false;
    float postDesat_ = 1.0f;
    float postBlackY_[4]{};
    float postColourY_[4]{};
    bool postSplineOn_ = false;
    float postBloom_ = 0.0f;
    core::Vec3 postTint_{1, 1, 1};
    float postBlack_ = 0.0f;
    float postSpeedBlur_ = 0.0f;
    GLuint shadowTexture_ = 0;
    GLuint shadowFbo_ = 0;
    int shadowSize_ = 0;
    core::Mat4 shadowViewProj_ = core::Mat4::identity();
    float shadowStrength_ = 0.0f;
    bool depthPass_ = false;
    float shadowTexelWorld_ = 0.0f;
    bool reflectPass_ = false;
    std::uint64_t reflectionId_ = 0;
    std::map<std::uint64_t, GLuint> reflectionTextures_;
    GLuint reflectionFbo_ = 0;
    GLuint reflectionDepth_ = 0;
    int reflectionW_ = 0, reflectionH_ = 0;
    float reflectClipZ_ = 0.0f;
    std::map<std::uint64_t, GLuint> cubeTextures_;
    std::map<std::string, GLint> uniformLocations_;
    RendererStats stats_{};
    int width_ = 0;
    int height_ = 0;
};

}  // namespace nfsmw::render
