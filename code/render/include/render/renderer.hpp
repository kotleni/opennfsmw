// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <render/mesh.hpp>

namespace nfsmw::render {

// Vulkan is not implemented yet; it would join behind this interface.
enum class RenderAPI { Null, OpenGL, Vulkan };

struct RendererDesc {
    RenderAPI api = RenderAPI::OpenGL;
    int width = 0;
    int height = 0;
};

struct RendererStats {
    std::uint64_t frames = 0;
    std::uint64_t clears = 0;
    std::uint64_t meshes = 0;
    std::uint64_t textures = 0;
    std::uint64_t drawCalls = 0;
    const char* name = "";
};

// Three-light rig: directions point TOWARDS each light (world space).
struct LightRig {
    core::Vec3 dir[3]{core::Vec3{0, 0, 1}, core::Vec3{0, 0, 1}, core::Vec3{0, 0, 1}};
    core::Vec3 color[3]{core::Vec3{1, 1, 1}, core::Vec3{0, 0, 0}, core::Vec3{0, 0, 0}};
};

// Time-of-day atmosphere: ambient/diffuse/specular colours (ambient
// already carries the x4 alpha factor), sun direction, and fog
// (per-channel extinction coefficient scaled by view distance in the
// shader, plus in-scatter colour added after extinction).
struct Atmosphere {
    core::Vec3 ambient{0, 0, 0};
    core::Vec3 diffuse{1, 1, 1};
    core::Vec3 specular{0, 0, 0};
    core::Vec3 sunDir{0, 0, 1};  // towards the sun
    core::Vec3 fogColor{0, 0, 0};       // in-scatter colour S
    core::Vec3 fogExtinction{0, 0, 0};  // Br+Bm per channel (per unit distance)
    float fogDistanceScale = 0.0f;      // FogValue: dist = clamp(len*this, 0, 2500)
    float fogSunFalloff = 0.0f;         // Mie angular parameter g
    core::Vec3 fogRayleigh{0, 0, 0};    // Br per channel
    core::Vec3 fogMie{0, 0, 0};         // Bm per channel
    float fogInScatter = 0.0f;
    core::Vec3 cloudIntensity{0.1f, 0.0f, 0.0f};
    float carSpecScale = 1.0f;
    float roadDampness = 0.0f;  // planar-reflection strength (0 = dry)
};

class IRenderer {
   public:
    virtual ~IRenderer() = default;
    virtual bool init(const RendererDesc& desc) = 0;
    virtual void shutdown() = 0;
    virtual void beginFrame() = 0;
    virtual void endFrame() = 0;
    virtual void resize(int width, int height) = 0;
    virtual void clear(const core::Color& color) = 0;
    virtual std::uint64_t uploadMesh(const MeshData& mesh) = 0;
    // Replaces a mesh's vertex/index data in place (dynamic geometry:
    // particles, skid marks). No-op by default; drivers override.
    virtual void updateMesh(std::uint64_t /*meshId*/, const MeshData& /*mesh*/) {}
    virtual void drawMesh(std::uint64_t meshId) = 0;
    virtual std::uint64_t uploadTexture(const TextureData& texture) = 0;
    virtual void bindTexture(std::uint64_t textureId) = 0;  // 0 = unbind
    virtual void setMatrices(const core::Mat4& view, const core::Mat4& projection,
                             const core::Mat4& model) = 0;
    virtual void setWireframe(bool enabled) = 0;
    // Depth test toggle for screen-space overlays (HUD). No-op default.
    virtual void setDepthTestEnabled(bool /*enabled*/) {}
    virtual void setTint(const core::Vec3& tint) = 0;  // multiplies sampled texture color
    virtual void setLightRig(const LightRig& rig) = 0;
    virtual void setAtmosphere(const Atmosphere& atmosphere) = 0;
    virtual void bindEnvironmentMap(std::uint64_t textureId) = 0;  // cube texture, 0 = none
    virtual void bindNormalTexture(std::uint64_t textureId) = 0;      // sampled on unit 3
    virtual void bindSpecularTexture(std::uint64_t textureId) = 0;    // sampled on unit 4
    virtual void bindReflectionTexture(std::uint64_t textureId) = 0;  // planar RT, 0 = none
    virtual void deleteTexture(std::uint64_t textureId) = 0;
    // Renders the scene from a mirrored camera into a planar reflection
    // target (320x240 class), discarding fragments below `planeZ`.
    virtual std::uint64_t renderReflectionMap(
        const core::Mat4& view, const core::Mat4& proj, float planeZ, int width, int height,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) = 0;
    // Renders drawScene into six faces of a new cube texture centred at
    // `center` (90-degree faces, near 0.5, far 100). Returns its handle
    // for bindEnvironmentMap, or 0 on failure.
    // Renders casters (depth only) into the shadow map for this frame.
    virtual void renderShadowMap(
        const core::Mat4& view, const core::Mat4& proj, int size,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawCasters) = 0;
    virtual void setShadowStrength(float strength) = 0;  // 0 = shadows off
    // Post grade (VisualTreatment): source-colour coefficient,
    // colour-bloom intensity/tint, black-bloom intensity, and
    // radial speed-blur amount (0..1), all defaults = identity.
    virtual void setPostParams(float desaturation, float bloomIntensity, const core::Vec3& bloomTint,
                               float blackBloomIntensity, float speedBlur,
                               const float* splineX = nullptr, const float* splineY = nullptr,
                               bool splineOn = false) = 0;
    virtual void bindPostGainMap(std::uint64_t textureId) = 0;  // vignette/gain texture, 0 = none
    virtual std::uint64_t captureEnvironmentMap(
        const core::Vec3& center, int size,
        const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) = 0;
    virtual std::optional<FrameCapture> captureFrame() = 0;
    virtual RendererStats stats() const = 0;
    virtual RenderAPI api() const = 0;
};

std::unique_ptr<IRenderer> createRenderer(RenderAPI api);

}  // namespace nfsmw::render
