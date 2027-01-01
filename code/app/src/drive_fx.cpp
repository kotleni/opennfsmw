// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/drive_fx.hpp>
#include <cmath>

namespace nfsmw::app {
namespace {

render::TextureData makeSmokeTexture() {
    constexpr int kSize = 64;
    render::TextureData tex;
    tex.width = kSize;
    tex.height = kSize;
    tex.format = render::TextureFormat::Rgba8;
    tex.hasAlpha = true;
    tex.pixels.resize(static_cast<size_t>(kSize * kSize * 4));
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            float dx = (x + 0.5f) / kSize - 0.5f;
            float dy = (y + 0.5f) / kSize - 0.5f;
            float d = std::sqrt(dx * dx + dy * dy) * 2.0f;  // 0 centre .. 1 edge
            float a = std::clamp(1.0f - d, 0.0f, 1.0f);
            a = a * a * (3.0f - 2.0f * a) * 0.8f;  // soft smoothstep, peak < 1
            size_t at = static_cast<size_t>((y * kSize + x) * 4);
            tex.pixels[at] = std::byte{255};
            tex.pixels[at + 1] = std::byte{255};
            tex.pixels[at + 2] = std::byte{255};
            tex.pixels[at + 3] = std::byte{static_cast<unsigned char>(a * 255.0f)};
        }
    }
    return tex;
}

render::MeshData emptyQuadMesh(int quadCapacity, bool withAlpha) {
    render::MeshData mesh;
    mesh.transparent = true;
    int verts = quadCapacity * 4;
    mesh.positions.assign(static_cast<size_t>(verts), core::Vec3{0, -10000.0f, 0});
    mesh.normals.assign(static_cast<size_t>(verts), core::Vec3{0, 0, 1});
    mesh.uvs.reserve(static_cast<size_t>(verts));
    const core::Vec2 corners[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int i = 0; i < quadCapacity; ++i) {
        for (const core::Vec2& uv : corners) mesh.uvs.push_back(uv);
        std::uint32_t b = static_cast<std::uint32_t>(i * 4);
        mesh.indices.insert(mesh.indices.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
    }
    mesh.colors.assign(static_cast<size_t>(verts), core::Vec3{1, 1, 1});
    if (withAlpha) mesh.colorAlphas.assign(static_cast<size_t>(verts), 0.0f);
    return mesh;
}

}  // namespace

float DriveFx::rand01() {
    rngState_ = rngState_ * 1664525u + 1013904223u;
    return static_cast<float>((rngState_ >> 8) & 0xffffffu) / 16777216.0f;
}

bool DriveFx::init(render::IRenderer& renderer) {
    smokeTexture_ = renderer.uploadTexture(makeSmokeTexture());
    particleMesh_ = renderer.uploadMesh(emptyQuadMesh(kMaxParticles, true));
    skidMesh_ = renderer.uploadMesh(emptyQuadMesh(kMaxSkidQuads, true));
    ready_ = smokeTexture_ != 0 && particleMesh_ != 0 && skidMesh_ != 0;
    return ready_;
}

void DriveFx::spawn(const core::Vec3& pos, const core::Vec3& vel, float life, float size0,
                    float size1, const core::Vec3& color, float alpha) {
    Particle& p = particles_[nextParticle_];
    nextParticle_ = (nextParticle_ + 1) % particles_.size();
    p = Particle{pos, vel, 0.0f, life, size0, size1, color, alpha, true};
}

void DriveFx::clear() {
    for (Particle& p : particles_) p.alive = false;
    skids_.clear();
    skidActive_.fill(false);
}

void DriveFx::update(float dt, const DriveFxInput& in, const GroundFn& groundAt) {
    // Age particles and skid marks.
    for (Particle& p : particles_) {
        if (!p.alive) continue;
        p.age += dt;
        if (p.age >= p.life) {
            p.alive = false;
            continue;
        }
        p.pos += p.vel * dt;
        p.vel.z += 0.7f * dt;  // gentle buoyancy keeps puffs off the ground
        p.vel = p.vel * std::exp(-dt * 1.6f);
    }
    for (size_t i = skids_.size(); i-- > 0;) {
        skids_[i].age += dt;
        if (skids_[i].age > 25.0f) skids_.erase(skids_.begin() + static_cast<long>(i));
    }

    const float cy = std::cos(in.yaw), sy = std::sin(in.yaw);
    const core::Vec3 fwd{cy, sy, 0};
    const core::Vec3 left{-sy, cy, 0};
    const float rearOff = -(in.wheelBase - in.frontAxle);
    const float fwdOff[4] = {in.frontAxle, in.frontAxle, rearOff, rearOff};
    const float latOff[4] = {in.trackWidth * 0.5f, -in.trackWidth * 0.5f, in.trackWidth * 0.5f,
                             -in.trackWidth * 0.5f};
    core::Vec3 wheelPos[4];
    for (int i = 0; i < 4; ++i) {
        wheelPos[i] = in.carPos + fwd * fwdOff[i] + left * latOff[i];
        if (auto g = groundAt(wheelPos[i].x, wheelPos[i].y)) wheelPos[i].z = *g;
        else wheelPos[i].z = in.carPos.z;
    }
    const core::Vec3 carVel{in.velocity.x, in.velocity.y, 0};
    const float latSlip = std::clamp((std::abs(in.latSpeed) - 1.5f) / 6.0f, 0.0f, 1.0f);
    const bool lockup = in.brake > 0.3f && in.speed > 8.0f;
    const float smoke = in.grounded ? std::max({latSlip, in.drift, in.spinSlip}) : 0.0f;

    if (ready_) {
        // Tire smoke from the slipping wheels (rear-biased, like the
        // skid audio estimate).
        smokeAcc_ += dt * 46.0f * smoke;
        while (smokeAcc_ >= 1.0f) {
            smokeAcc_ -= 1.0f;
            int wheel = rand01() < 0.7f ? (rand01() < 0.5f ? 2 : 3) : static_cast<int>(rand01() * 4.0f) % 4;
            core::Vec3 vel = carVel * 0.35f + core::Vec3{0, 0, 0.8f};
            vel.x += (rand01() - 0.5f) * 1.2f;
            vel.y += (rand01() - 0.5f) * 1.2f;
            spawn(wheelPos[wheel] + core::Vec3{0, 0, 0.15f}, vel, 1.0f + rand01() * 1.0f, 0.5f,
                  2.4f, {0.78f, 0.80f, 0.84f}, 0.20f * (0.5f + smoke * 0.5f));
        }
        // Dust kicked up off loose surfaces at speed.
        if (in.grounded && in.looseSurface && in.speed > 4.0f) {
            dustAcc_ += dt * in.speed * 1.6f;
            while (dustAcc_ >= 1.0f) {
                dustAcc_ -= 1.0f;
                int wheel = static_cast<int>(rand01() * 4.0f) % 4;
                core::Vec3 vel = carVel * 0.3f + core::Vec3{0, 0, 0.9f};
                vel.x += (rand01() - 0.5f) * 2.0f;
                vel.y += (rand01() - 0.5f) * 2.0f;
                spawn(wheelPos[wheel] + core::Vec3{0, 0, 0.2f}, vel, 0.9f + rand01() * 0.9f, 0.5f,
                      2.6f, {0.66f, 0.56f, 0.42f}, 0.22f);
            }
        }
        // Exhaust puffs, rate and size follow throttle/RPM.
        if (in.throttle > 0.05f) {
            exhaustAcc_ += dt * (6.0f + 34.0f * in.rpmNorm) * (0.4f + in.throttle);
            while (exhaustAcc_ >= 1.0f) {
                exhaustAcc_ -= 1.0f;
                // Emitter at the geometry-derived exhaust tip when
                // available; otherwise the rear-bumper fallback.
                core::Vec3 tip;
                if (std::abs(in.exhaustTipLocal.x) > 0.1f) {
                    tip = in.carPos + fwd * in.exhaustTipLocal.x + left * in.exhaustTipLocal.y;
                    tip.z = in.carPos.z + in.exhaustTipLocal.z;
                } else {
                    tip = in.carPos + fwd * (rearOff - 0.85f) + left * -0.35f;
                    tip.z = in.carPos.z + 0.25f;
                }
                core::Vec3 vel = fwd * -3.0f + core::Vec3{0, 0, 0.4f};
                spawn(tip, vel, 0.5f + rand01() * 0.4f, 0.20f, 1.1f, {0.48f, 0.49f, 0.53f},
                      0.10f + 0.08f * in.throttle);
            }
        }
    }

    // Skid ribbons: while a wheel is marking (smoke-level slip or a
    // brake lockup) connect successive contact points above ground.
    const bool marking = in.grounded && in.speed > 2.0f && (smoke > 0.25f || lockup);
    for (int i = 0; i < 4; ++i) {
        if (!marking) {
            skidActive_[i] = false;
            continue;
        }
        core::Vec3 at = wheelPos[i];
        at.z += 0.03f;
        // Ribbon width spans the tire across its rolling direction.
        const core::Vec3 side = left * 0.16f;
        if (skidActive_[i]) {
            const core::Vec3& prev = lastWheel_[i];
            float dist = (at - prev).length();
            if (dist > 0.25f) {
                SkidQuad q;
                q.p[0] = prev - side;
                q.p[1] = prev + side;
                q.p[2] = at + side;
                q.p[3] = at - side;
                skids_.push_back(q);
                if (static_cast<int>(skids_.size()) > kMaxSkidQuads)
                    skids_.erase(skids_.begin());
                lastWheel_[i] = at;
            }
        } else {
            lastWheel_[i] = at;
            skidActive_[i] = true;
        }
    }
}

void DriveFx::draw(render::IRenderer& renderer, const core::Vec3& eye, const core::Vec3& look) {
    if (!ready_) return;
    // Billboard basis from the camera eye/look pair.
    core::Vec3 dir = (look - eye).normalized();
    if (dir.length() < 0.5f) dir = {1, 0, 0};
    core::Vec3 right = core::cross(dir, core::Vec3{0, 0, 1});
    if (right.length() < 0.1f) right = {1, 0, 0};
    right = right.normalized();
    const core::Vec3 up = core::cross(right, dir).normalized();

    renderer.setTint({1, 1, 1});
    renderer.setWireframe(false);

    // Particles.
    {
        render::MeshData mesh;
        mesh.transparent = true;
        size_t alive = 0;
        for (const Particle& p : particles_)
            if (p.alive) ++alive;
        mesh.positions.reserve(alive * 4);
        mesh.normals.reserve(alive * 4);
        mesh.uvs.reserve(alive * 4);
        mesh.colors.reserve(alive * 4);
        mesh.colorAlphas.reserve(alive * 4);
        const core::Vec2 corners[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (const Particle& p : particles_) {
            if (!p.alive) continue;
            float t = p.age / std::max(p.life, 0.001f);
            float size = (p.size0 + (p.size1 - p.size0) * t) * 0.5f;
            float alpha = p.alpha * (1.0f - t) * std::min(1.0f, t * 6.0f + 0.15f);
            core::Vec3 off[4] = {right * -size + up * -size, right * size + up * -size,
                                 right * size + up * size, right * -size + up * size};
            std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size());
            for (int k = 0; k < 4; ++k) {
                mesh.positions.push_back(p.pos + off[k]);
                mesh.normals.push_back(up);
                mesh.uvs.push_back(corners[k]);
                mesh.colors.push_back(p.color);
                mesh.colorAlphas.push_back(alpha);
            }
            mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        renderer.updateMesh(particleMesh_, mesh);
        renderer.bindTexture(smokeTexture_);
        renderer.drawMesh(particleMesh_);
    }

    // Skid marks flat on the ground.
    if (!skids_.empty()) {
        render::MeshData mesh;
        mesh.transparent = true;
        mesh.positions.reserve(skids_.size() * 4);
        mesh.normals.reserve(skids_.size() * 4);
        mesh.uvs.reserve(skids_.size() * 4);
        mesh.colors.reserve(skids_.size() * 4);
        mesh.colorAlphas.reserve(skids_.size() * 4);
        for (const SkidQuad& q : skids_) {
            float fade = std::clamp(1.0f - q.age / 25.0f, 0.0f, 1.0f);
            std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size());
            for (int k = 0; k < 4; ++k) {
                mesh.positions.push_back(q.p[k]);
                mesh.normals.push_back({0, 0, 1});
                mesh.uvs.push_back({0, 0});
                mesh.colors.push_back({0.04f, 0.04f, 0.045f});
                mesh.colorAlphas.push_back(0.55f * fade);
            }
            mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        renderer.updateMesh(skidMesh_, mesh);
        renderer.bindTexture(0);
        renderer.drawMesh(skidMesh_);
    }
}

}  // namespace nfsmw::app
