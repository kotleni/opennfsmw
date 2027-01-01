// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <assets/geometry.hpp>
#include <core/math.hpp>
#include <cstdint>
#include <fs/archive.hpp>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace nfsmw::assets {

// World collision geometry converted into render space (x/y plane, z up).
// Built from the collision packs inside the track chunk archive: packed
// triangle strips and vertical wall segments. Surface hashes reference
// the simsurface class in the tuning database.
struct CollisionTriangle {
    core::Vec3 v[3];
    core::Vec3 normal;
    std::uint32_t surfaceHash = 0;
    std::uint8_t flags = 0;  // bit 3 (0x08): ignored by ground queries
};

struct CollisionBarrier {
    core::Vec3 a;
    core::Vec3 b;
    core::Vec3 normal;  // horizontal, points at the drivable side
    float minZ = 0;
    float maxZ = 0;
    std::uint32_t surfaceHash = 0;
    std::uint8_t flags = 0;  // bit 4 (0x10): blocks from both sides
};

struct CollisionWorld {
    float cellSize = 16.0f;
    std::vector<CollisionTriangle> triangles;
    std::vector<CollisionBarrier> barriers;
    std::unordered_map<long long, std::vector<int>> triCells;
    std::unordered_map<long long, std::vector<int>> barrierCells;
    int packCount = 0;
    int instanceCount = 0;
};

CollisionWorld loadCollisionWorld(const fs::IArchive& archive);

struct GroundSample {
    float height = 0;
    core::Vec3 normal;  // unit, z >= 0
    std::uint32_t surfaceHash = 0;
};

// Highest collision surface at (x, y) not above ceilingZ.
std::optional<GroundSample> sampleGround(const CollisionWorld& world, float x, float y,
                                         float ceilingZ);

struct SegmentSample {
    float t = 0;  // 0 at segment start, 1 at end
    core::Vec3 point;
    core::Vec3 normal;  // flipped to face the segment start
    std::uint32_t surfaceHash = 0;
    bool barrier = false;
};

// Nearest wall-style hit along a segment: barriers plus steep triangles.
std::optional<SegmentSample> sampleWallSegment(const CollisionWorld& world, const core::Vec3& from,
                                               const core::Vec3& to);

struct WallSlideResult {
    core::Vec3 position;   // resolved body centre
    core::Vec2 normal;     // unit outward wall normal (x/y), for impact response
};

// Sweeps the footprint points at heights prevPos.z+0.35 / +0.95 from the
// previous pose to the current pose against walls/barriers, slides the
// body along the first contact, and depenetrates every footprint point
// that crossed a wall plane this step (push out along the wall normal by
// the penetration depth plus a small margin, so no point is left past
// the plane for the next step's sweep to miss). Returns nullopt when
// nothing was touched. `offsets` are (forward, right) footprint points.
std::optional<WallSlideResult> resolveWallSlide(const CollisionWorld& world,
                                                const core::Vec3& prevPos, float prevYaw,
                                                const core::Vec3& targetPos, float targetYaw,
                                                std::span<const std::array<float, 2>> offsets);

}  // namespace nfsmw::assets
