// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <assets/collision.hpp>
#include <assets/geometry.hpp>
#include <assets/texture.hpp>
#include <assets/track_height.hpp>
#include <cstdint>
#include <fs/file_system.hpp>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <platform/window.hpp>
#include <render/renderer.hpp>
#include <string>
#include <vector>

namespace nfsmw::app {

// Paint tint factors (pre-sqrt in the untextured shader path) for the
// generated paint texture. The original tints it with the car's chosen
// colour; default is a stock red, override with NFSMW_PAINT=r,g,b (0..1).
inline core::Vec3 carPaintTint() {
    static const core::Vec3 tint = [] {
        if (const char* env = std::getenv("NFSMW_PAINT")) {
            float r = 0, g = 0, b = 0;
            if (std::sscanf(env, "%f,%f,%f", &r, &g, &b) == 3)
                return core::Vec3{r * r * 0.46f + 0.004f, g * g * 0.46f + 0.004f,
                                  b * b * 0.46f + 0.004f};
        }
        return core::Vec3{0.40f, 0.006f, 0.005f};
    }();
    return tint;
}

// Paint colour (0..1 RGB) implied by carPaintTint's factors.
inline core::Vec3 carPaintColor() {
    core::Vec3 f = carPaintTint();
    auto inv = [](float v) {
        float t = (v - 0.004f) / 0.46f;
        return t > 0.0f ? std::sqrt(t) : 0.0f;
    };
    return {inv(f.x), inv(f.y), inv(f.z)};
}

struct CarPartTexturePick {
    std::uint64_t id = 0;  // renderer texture; 0 = untextured fallback
    bool glass = false;    // dark transparent glass material
    bool paint = false;    // procedural paint tint over vertex colours
    bool skip = false;     // placeholder decal with nothing applied
};

// Resolves a car part's texture from hashes loaded into byHash/nameByHash.
// Paint and some window/lens materials are generated at runtime by the
// original engine (no texture record exists); those hashes are shared
// across cars and classified here so callers apply paint/glass shading.
bool decodedTextureHasAlpha(assets::TextureFormat format, const std::vector<std::byte>& pixels);

// Loads per-car plus shared global textures referenced by parts (or the
// forced --texture substring), uploading first-wins by hash. Returns the
// forced texture id (0 when no substring match / auto mode).
std::uint64_t loadCarTextures(fs::IFileSystem& fs, render::IRenderer& renderer,
                              const std::string& car,
                              const std::vector<assets::GeometryPart>& parts,
                              const std::string& textureSubstring,
                              std::map<std::uint32_t, std::uint64_t>& byHash,
                              std::map<std::uint32_t, std::string>& nameByHash);

CarPartTexturePick pickCarPartTexture(const assets::GeometryPart& part, const std::string& car,
                                      const std::map<std::uint32_t, std::uint64_t>& byHash,
                                      const std::map<std::uint32_t, std::string>& nameByHash);

// Static car viewer: per-part meshes + orbit camera.
// Car axes in the source data: +X length, +Y width, +Z up.
class CarViewer {
   public:
    bool init(fs::IFileSystem& fs, render::IRenderer& renderer, const std::string& car,
              const std::string& textureSubstring, bool showDamage);
    bool initTrack(fs::IFileSystem& fs, render::IRenderer& renderer);
    // dist <= 0 keeps the mode default; target overrides center x/y.
    void setCameraOverride(float dist, bool hasTarget, float targetX, float targetY,
                           float pitch = -1.0f);
    void update(const platform::IWindow& window);
    void draw(render::IRenderer& renderer, float aspect) const;
    // Draws with caller-supplied matrices (drive mode chase camera).
    void drawWith(render::IRenderer& renderer, const core::Mat4& view, const core::Mat4& proj,
                  const core::Mat4& model) const;
    // Draws the per-corner tire assemblies (FL, FR, RL, RR) under
    // bodyPose; spinAngles are in the same corner order.
    void drawWheels(render::IRenderer& renderer, const core::Mat4& view, const core::Mat4& proj,
                    const core::Mat4& bodyPose, float steerLeftRad, float steerRightRad,
                    const std::array<float, 4>& spinAngles) const;
    const assets::HeightGrid* heightGrid() const { return heightGrid_ ? &*heightGrid_ : nullptr; }
    const assets::CollisionWorld* collisionWorld() const {
        return collisionWorld_ ? &*collisionWorld_ : nullptr;
    }
    float modelBoundsMinZ() const { return model_ ? model_->boundsMin.z : 0.0f; }
    // Exhaust tip centre in model-local space, derived from the
    // small rear-low tip cluster in the bodywork (zero if absent).
    const core::Vec3& exhaustTipLocal() const { return exhaustTipLocal_; }
    void modelBounds(core::Vec3& center, core::Vec3& half) const {
        if (model_) {
            center = (model_->boundsMin + model_->boundsMax) * 0.5f;
            half = (model_->boundsMax - model_->boundsMin) * 0.5f;
        } else {
            center = core::Vec3{};
            half = core::Vec3{1, 1, 1};
        }
    }

    const std::string& carName() const { return car_; }
    std::uint64_t partCount() const { return renderedParts_; }
    std::uint64_t vertexCount() const { return renderedVerts_; }
    std::uint64_t triangleCount() const { return renderedIndices_ / 3; }
    float yaw() const { return yaw_; }
    float pitch() const { return pitch_; }
    float dist() const { return dist_; }

   private:
    void resetCamera();

    std::string car_;
    std::optional<assets::CarModel> model_;
    struct ViewPart {
        std::uint64_t mesh = 0;
        std::uint64_t texture = 0;  // 0 = untextured
        std::uint64_t normalTexture = 0;
        std::uint64_t specularTexture = 0;
    };
    std::vector<ViewPart> viewParts_;
    std::vector<ViewPart> skyParts_;  // SKYDOME_XENON, drawn camera-relative
    // Tire solids centred on their axle centre (FL, FR, RL, RR), held
    // apart from viewParts_ so drive mode can steer and spin them.
    struct WheelAssembly {
        std::vector<ViewPart> parts;
        core::Vec3 archPosition{};
        float radius = 0.0f;
        bool front = false;
        bool left = false;
    };
    std::array<WheelAssembly, 4> wheelCorners_;
    core::Vec3 exhaustTipLocal_{};
    bool trackMode_ = false;
    bool hasCamBounds_ = false;
    core::Vec3 camCenter_{};
    float camRadius_ = 0.0f;
    std::optional<assets::HeightGrid> heightGrid_;
    std::optional<assets::CollisionWorld> collisionWorld_;
    float distOverride_ = 0.0f;
    float pitchOverride_ = -1.0f;
    bool hasTargetOverride_ = false;
    float targetOverrideX_ = 0.0f;
    float targetOverrideY_ = 0.0f;
    std::uint64_t envMapId_ = 0;
    std::uint64_t renderedParts_ = 0;
    std::uint64_t renderedVerts_ = 0;
    std::uint64_t renderedIndices_ = 0;
    core::Vec3 center_{};
    float radius_ = 2.0f;
    float yaw_ = 0.7f;
    float pitch_ = 0.32f;
    float dist_ = 5.0f;
    bool prevResetKey_ = false;
};

}  // namespace nfsmw::app
