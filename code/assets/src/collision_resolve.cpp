// SPDX-License-Identifier: GPL-2.0-only
#include <assets/collision.hpp>
#include <algorithm>
#include <cmath>

namespace nfsmw::assets {
namespace {

long long cellKey(int cx, int cy) {
    return (static_cast<long long>(cx) << 32) | static_cast<unsigned int>(cy);
}

int cellOf(float v, float cellSize) { return static_cast<int>(std::floor(v / cellSize)); }

bool pointInTri(const core::Vec3& p, const CollisionTriangle& tri) {
    // Barycentric test in the dominant projection plane of the face.
    float ax = std::abs(tri.normal.x), ay = std::abs(tri.normal.y), az = std::abs(tri.normal.z);
    float px, py, x0, y0, x1, y1, x2, y2;
    if (az >= ax && az >= ay) {
        px = p.x; py = p.y;
        x0 = tri.v[0].x; y0 = tri.v[0].y;
        x1 = tri.v[1].x; y1 = tri.v[1].y;
        x2 = tri.v[2].x; y2 = tri.v[2].y;
    } else if (ax >= ay) {
        px = p.y; py = p.z;
        x0 = tri.v[0].y; y0 = tri.v[0].z;
        x1 = tri.v[1].y; y1 = tri.v[1].z;
        x2 = tri.v[2].y; y2 = tri.v[2].z;
    } else {
        px = p.x; py = p.z;
        x0 = tri.v[0].x; y0 = tri.v[0].z;
        x1 = tri.v[1].x; y1 = tri.v[1].z;
        x2 = tri.v[2].x; y2 = tri.v[2].z;
    }
    float denom = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2);
    if (std::abs(denom) < 1e-12f) return false;
    float w0 = ((y1 - y2) * (px - x2) + (x2 - x1) * (py - y2)) / denom;
    float w1 = ((y2 - y0) * (px - x2) + (x0 - x2) * (py - y2)) / denom;
    float w2 = 1.0f - w0 - w1;
    return w0 >= -1e-4f && w1 >= -1e-4f && w2 >= -1e-4f;
}

struct PointPenetration {
    float depth = 0;       // horizontal distance `to` is past the wall plane
    core::Vec2 normal{};   // unit x/y normal toward the `from` side
};

// Deepest wall-plane penetration of a swept point that straddled a wall
// plane this step (barriers: from the normal side for one-sided walls,
// either direction for two-sided; steep triangles: either direction).
std::optional<PointPenetration> samplePointWallPenetration(const CollisionWorld& world,
                                                           const core::Vec3& from,
                                                           const core::Vec3& to) {
    core::Vec3 dir = to - from;
    if (dir.length() < 1e-9f) return std::nullopt;
    float minX = std::min(from.x, to.x), maxX = std::max(from.x, to.x);
    float minY = std::min(from.y, to.y), maxY = std::max(from.y, to.y);
    int cx0 = cellOf(minX, world.cellSize), cx1 = cellOf(maxX, world.cellSize);
    int cy0 = cellOf(minY, world.cellSize), cy1 = cellOf(maxY, world.cellSize);
    if (cx1 - cx0 > 64 || cy1 - cy0 > 64) return std::nullopt;
    std::optional<PointPenetration> best;
    auto consider = [&](float depth, const core::Vec2& normal) {
        if (depth > 0.0f && (!best || depth > best->depth)) best = PointPenetration{depth, normal};
    };
    for (int cx = cx0; cx <= cx1; ++cx) {
        for (int cy = cy0; cy <= cy1; ++cy) {
            long long key = cellKey(cx, cy);
            if (auto it = world.barrierCells.find(key); it != world.barrierCells.end()) {
                for (int index : it->second) {
                    const CollisionBarrier& b = world.barriers[static_cast<size_t>(index)];
                    float sFrom = (from.x - b.a.x) * b.normal.x + (from.y - b.a.y) * b.normal.y;
                    float sTo = (to.x - b.a.x) * b.normal.x + (to.y - b.a.y) * b.normal.y;
                    bool twoSided = (b.flags & 0x10) != 0;
                    if (twoSided ? !(sFrom * sTo < 0.0f) : !(sFrom > 0.0f && sTo < 0.0f)) continue;
                    float tc = sFrom / (sFrom - sTo);
                    float ex = b.b.x - b.a.x, ey = b.b.y - b.a.y;
                    float len2 = ex * ex + ey * ey;
                    if (len2 < 1e-12f) continue;
                    float crossX = from.x + dir.x * tc, crossY = from.y + dir.y * tc;
                    float u = ((crossX - b.a.x) * ex + (crossY - b.a.y) * ey) / len2;
                    if (u < 0.0f || u > 1.0f) continue;
                    float zc = from.z + dir.z * tc;
                    if (zc < b.minZ || zc > b.maxZ) continue;
                    float sgn = sFrom > 0.0f ? 1.0f : -1.0f;
                    consider(std::abs(sTo), core::Vec2{sgn * b.normal.x, sgn * b.normal.y});
                }
            }
            if (auto it = world.triCells.find(key); it != world.triCells.end()) {
                for (int index : it->second) {
                    const CollisionTriangle& tri = world.triangles[static_cast<size_t>(index)];
                    if (std::abs(tri.normal.z) >= 0.6f) continue;
                    float sFrom = dot(from - tri.v[0], tri.normal);
                    float sTo = dot(to - tri.v[0], tri.normal);
                    if (!(sFrom * sTo < 0.0f)) continue;
                    float tc = sFrom / (sFrom - sTo);
                    core::Vec3 crossP = from + dir * tc;
                    if (!pointInTri(crossP, tri)) continue;
                    float nxy = std::sqrt(tri.normal.x * tri.normal.x + tri.normal.y * tri.normal.y);
                    if (nxy < 1e-6f) continue;
                    float sgn = sFrom > 0.0f ? 1.0f : -1.0f;
                    consider(std::abs(sTo) / nxy,
                             core::Vec2{sgn * tri.normal.x / nxy, sgn * tri.normal.y / nxy});
                }
            }
        }
    }
    return best;
}

}  // namespace

std::optional<WallSlideResult> resolveWallSlide(const CollisionWorld& world,
                                                const core::Vec3& prevPos, float prevYaw,
                                                const core::Vec3& targetPos, float targetYaw,
                                                std::span<const std::array<float, 2>> offsets) {
    if (offsets.empty()) return std::nullopt;
    auto pointAt = [](const core::Vec3& origin, float heading, float fOff, float rOff, float z) {
        float c = std::cos(heading), s = std::sin(heading);
        return core::Vec3{origin.x + c * fOff + s * rOff, origin.y + s * fOff - c * rOff, z};
    };
    static constexpr float kMargin = 0.03f;
    static constexpr float kHeights[2] = {0.35f, 0.95f};

    // Earliest swept contact, as before, but the push-out now uses the
    // hit footprint point's own penetration depth at the target pose.
    // (Pushing only by the centre-motion remainder under-clears points
    // that reached the wall through yaw rotation rather than centre
    // translation, leaving them past the plane where the next sweep --
    // one-sided barriers in particular -- can no longer see them.)
    std::optional<SegmentSample> best;
    core::Vec3 bestTo{};
    for (float h : kHeights) {
        for (const auto& off : offsets) {
            core::Vec3 from = pointAt(prevPos, prevYaw, off[0], off[1], prevPos.z + h);
            core::Vec3 to = pointAt(targetPos, targetYaw, off[0], off[1], prevPos.z + h);
            if (auto hit = sampleWallSegment(world, from, to);
                hit && (!best || hit->t < best->t)) {
                best = hit;
                bestTo = to;
            }
        }
    }
    core::Vec2 resolvedXY{targetPos.x, targetPos.y};
    float resolvedZ = targetPos.z;
    std::optional<core::Vec2> impact;
    if (best) {
        core::Vec2 nrm{best->normal.x, best->normal.y};
        float len = std::sqrt(nrm.x * nrm.x + nrm.y * nrm.y);
        if (len >= 0.1f) {
            nrm.x /= len;
            nrm.y /= len;
            float t = std::clamp(best->t, 0.0f, 1.0f);
            resolvedZ = prevPos.z + (targetPos.z - prevPos.z) * t;
            float pen = std::max(0.0f, (best->point.x - bestTo.x) * nrm.x +
                                           (best->point.y - bestTo.y) * nrm.y);
            resolvedXY.x += nrm.x * (pen + kMargin);
            resolvedXY.y += nrm.y * (pen + kMargin);
            impact = nrm;
        }
    }

    // Depenetration pass: any footprint point still past a wall plane
    // it straddled this step (a later corner than the earliest contact,
    // an endpoint graze the segment sweep missed, ...) is pushed back
    // to margin-clear along that wall's normal. Re-check after each
    // push so a point pushed into a second wall is caught too.
    for (int iter = 0; iter < 3; ++iter) {
        std::optional<PointPenetration> deepest;
        for (float h : kHeights) {
            for (const auto& off : offsets) {
                core::Vec3 from = pointAt(prevPos, prevYaw, off[0], off[1], prevPos.z + h);
                core::Vec3 to = pointAt(core::Vec3{resolvedXY.x, resolvedXY.y, prevPos.z + h},
                                        targetYaw, off[0], off[1], prevPos.z + h);
                if (auto pen = samplePointWallPenetration(world, from, to);
                    pen && (!deepest || pen->depth > deepest->depth))
                    deepest = pen;
            }
        }
        if (!deepest) break;
        resolvedXY.x += deepest->normal.x * (deepest->depth + kMargin);
        resolvedXY.y += deepest->normal.y * (deepest->depth + kMargin);
        if (!impact) impact = deepest->normal;
    }

    if (!impact) return std::nullopt;
    return WallSlideResult{{resolvedXY.x, resolvedXY.y, resolvedZ}, *impact};
}

}  // namespace nfsmw::assets
