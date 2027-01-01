// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <core/math.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <render/renderer.hpp>
#include <vector>

namespace nfsmw::app {

// Per-step driving feedback inputs for the FX system (smoke, dust,
// exhaust puffs, skid marks), derived by DriveController from vehicle
// state each fixed step.
struct DriveFxInput {
    core::Vec3 carPos{};
    float yaw = 0.0f;
    core::Vec2 velocity{};
    float fwdSpeed = 0.0f;   // m/s along body forward
    float latSpeed = 0.0f;   // m/s along body left
    float speed = 0.0f;      // m/s planar
    float drift = 0.0f;      // 0..1 drift-assist state
    float spinSlip = 0.0f;   // 0..1 rear wheelspin estimate
    bool grounded = false;
    bool looseSurface = false;  // grass/dirt-like surface below the car
    float throttle = 0.0f;
    float brake = 0.0f;
    float rpmNorm = 0.0f;  // 0 idle .. 1 redline
    core::Vec3 exhaustTipLocal{};  // car-space tip (x fwd, y left, z above ground contact)
    float wheelBase = 2.6f;
    float frontAxle = 1.3f;    // CG -> front axle, metres
    float trackWidth = 1.5f;
};

// Billboard particles (tire smoke, off-road dust, exhaust) plus ground
// skid-mark ribbons. Dynamic meshes are updated in place per draw.
class DriveFx {
   public:
    using GroundFn = std::function<std::optional<float>(float x, float y)>;

    bool init(render::IRenderer& renderer);
    void update(float dt, const DriveFxInput& in, const GroundFn& groundAt);
    void draw(render::IRenderer& renderer, const core::Vec3& eye, const core::Vec3& look);
    void clear();

   private:
    struct Particle {
        core::Vec3 pos{};
        core::Vec3 vel{};
        float age = 0.0f;
        float life = 1.0f;
        float size0 = 0.3f;
        float size1 = 1.0f;
        core::Vec3 color{1, 1, 1};
        float alpha = 0.3f;
        bool alive = false;
    };
    struct SkidQuad {
        core::Vec3 p[4]{};  // prevL, prevR, curR, curL (ground height baked in)
        float age = 0.0f;
    };

    void spawn(const core::Vec3& pos, const core::Vec3& vel, float life, float size0, float size1,
               const core::Vec3& color, float alpha);
    float rand01();

    static constexpr int kMaxParticles = 512;
    static constexpr int kMaxSkidQuads = 3000;
    std::array<Particle, kMaxParticles> particles_{};
    size_t nextParticle_ = 0;
    std::vector<SkidQuad> skids_;
    // Last contact point per wheel (FL FR RL RR) for skid ribbons.
    std::array<core::Vec3, 4> lastWheel_{};
    std::array<bool, 4> skidActive_{};
    float smokeAcc_ = 0.0f;
    float dustAcc_ = 0.0f;
    float exhaustAcc_ = 0.0f;
    std::uint32_t rngState_ = 22222u;

    std::uint64_t smokeTexture_ = 0;
    std::uint64_t particleMesh_ = 0;
    std::uint64_t skidMesh_ = 0;
    bool ready_ = false;
};

}  // namespace nfsmw::app
