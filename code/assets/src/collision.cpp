// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/collision.hpp>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace nfsmw::assets {
namespace {

std::uint32_t rd32(const std::byte* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint16_t rd16(const std::byte* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) |
                                      (static_cast<std::uint16_t>(p[1]) << 8));
}

float rdf(const std::byte* p) {
    std::uint32_t bits = rd32(p);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

float cross2(float ax, float ay, float bx, float by) { return ax * by - ay * bx; }

long long cellKey(int cx, int cy) {
    return (static_cast<long long>(cx) << 32) | static_cast<unsigned int>(cy);
}

int cellOf(float v, float cellSize) { return static_cast<int>(std::floor(v / cellSize)); }

// Physics space (x right, y up, z forward) to render space (x/y plane, z up).
core::Vec3 toRender(const core::Vec3& p) { return {p.z, -p.x, p.y}; }

struct GroupRecord {
    std::uint32_t tag = 0;
    std::uint32_t size = 0;
    std::uint32_t count = 0;
    size_t dataOff = 0;  // offset within the blob span
};

struct Group {
    std::uint32_t tag = 0;
    std::vector<Group> children;
    std::vector<GroupRecord> records;
};

bool parseGroup(const std::byte* blob, size_t blobSize, size_t off, int depth, Group& out) {
    if (depth > 4 || off + 16 > blobSize) return false;
    const std::byte* hdr = blob + off;
    out.tag = rd32(hdr);
    std::uint32_t flags = rd32(hdr + 4);
    std::uint32_t dataCount = rd32(hdr + 8);
    std::uint32_t childOff = rd32(hdr + 12);
    std::uint32_t childCount = flags >> 5;
    size_t arr = off + static_cast<size_t>(childOff) * 16;
    if (arr > blobSize) return false;
    out.children.clear();
    for (std::uint32_t i = 0; i < childCount; ++i) {
        Group child;
        if (!parseGroup(blob, blobSize, arr + static_cast<size_t>(i) * 16, depth + 1, child))
            return false;
        out.children.push_back(std::move(child));
    }
    size_t recBase = arr + static_cast<size_t>(childCount) * 16;
    out.records.clear();
    for (std::uint32_t i = 0; i < dataCount; ++i) {
        size_t ro = recBase + static_cast<size_t>(i) * 16;
        if (ro + 16 > blobSize) return false;
        const std::byte* r = blob + ro;
        GroupRecord rec;
        rec.tag = rd32(r);
        rec.size = rd32(r + 4) >> 8;
        rec.count = rd32(r + 8);
        rec.dataOff = ro + rd32(r + 12);
        out.records.push_back(rec);
    }
    return true;
}

struct Instance {
    core::Vec3 rowX{1, 0, 0};
    core::Vec3 rowY{0, 1, 0};
    core::Vec3 rowZ{0, 0, 1};
    core::Vec3 centre;
    std::uint16_t group = 0;
    std::uint16_t article = 0;
};

core::Vec3 instanceWorld(const Instance& inst, const core::Vec3& localPhysics) {
    core::Vec3 w{inst.centre.x + inst.rowX.x * localPhysics.x + inst.rowY.x * localPhysics.y +
                     inst.rowZ.x * localPhysics.z,
                 inst.centre.y + inst.rowX.y * localPhysics.x + inst.rowY.y * localPhysics.y +
                     inst.rowZ.y * localPhysics.z,
                 inst.centre.z + inst.rowX.z * localPhysics.x + inst.rowY.z * localPhysics.y +
                     inst.rowZ.z * localPhysics.z};
    return toRender(w);
}

void insertTri(CollisionWorld& world, const CollisionTriangle& tri) {
    int index = static_cast<int>(world.triangles.size());
    world.triangles.push_back(tri);
    float minX = std::min({tri.v[0].x, tri.v[1].x, tri.v[2].x});
    float maxX = std::max({tri.v[0].x, tri.v[1].x, tri.v[2].x});
    float minY = std::min({tri.v[0].y, tri.v[1].y, tri.v[2].y});
    float maxY = std::max({tri.v[0].y, tri.v[1].y, tri.v[2].y});
    for (int cx = cellOf(minX, world.cellSize); cx <= cellOf(maxX, world.cellSize); ++cx)
        for (int cy = cellOf(minY, world.cellSize); cy <= cellOf(maxY, world.cellSize); ++cy)
            world.triCells[cellKey(cx, cy)].push_back(index);
}

void insertBarrier(CollisionWorld& world, const CollisionBarrier& barrier) {
    int index = static_cast<int>(world.barriers.size());
    world.barriers.push_back(barrier);
    float minX = std::min(barrier.a.x, barrier.b.x), maxX = std::max(barrier.a.x, barrier.b.x);
    float minY = std::min(barrier.a.y, barrier.b.y), maxY = std::max(barrier.a.y, barrier.b.y);
    for (int cx = cellOf(minX, world.cellSize); cx <= cellOf(maxX, world.cellSize); ++cx)
        for (int cy = cellOf(minY, world.cellSize); cy <= cellOf(maxY, world.cellSize); ++cy)
            world.barrierCells[cellKey(cx, cy)].push_back(index);
}

void parsePack(const std::vector<std::byte>& payload, size_t fill, CollisionWorld& world) {
    if (fill + 16 > payload.size()) return;
    const std::byte* base = payload.data() + fill;
    size_t total = payload.size() - fill;
    std::int32_t blobSize = static_cast<std::int32_t>(rd32(base));
    if (blobSize < 16 || static_cast<size_t>(blobSize) + 16 > total) return;
    const std::byte* blob = base + 16;
    size_t blobLen = static_cast<size_t>(blobSize);
    Group root;
    if (!parseGroup(blob, blobLen, 0, 0, root)) return;
    const Group* arti = nullptr;
    for (const Group& child : root.children)
        if (child.tag == 0x41727469u) arti = &child;  // tag bytes read 'itrA' on disk
    if (!arti) return;

    std::vector<Instance> instances;
    std::unordered_map<std::uint16_t, size_t> articleData;  // article index -> offset in blob
    for (const GroupRecord& rec : arti->records) {
        std::uint32_t kind = rec.tag >> 16;
        if (kind == 0x6369u) {  // 'ci': instance records, 64 bytes each
            instances.reserve(rec.count);
            for (std::uint32_t i = 0; i < rec.count; ++i) {
                size_t o = rec.dataOff + static_cast<size_t>(i) * 64;
                if (o + 64 > blobLen) break;
                const std::byte* p = blob + o;
                Instance inst;
                inst.rowX = {rdf(p), rdf(p + 4), rdf(p + 8)};
                std::uint16_t iflags = rd16(p + 0x12);
                inst.rowZ = {rdf(p + 0x20), rdf(p + 0x24), rdf(p + 0x28)};
                inst.rowY = (iflags & 0x3) != 0 ? cross(inst.rowZ, inst.rowX).normalized()
                                                : core::Vec3{0, 1, 0};
                core::Vec3 t{rdf(p + 0x30), rdf(p + 0x34), rdf(p + 0x38)};
                inst.centre = {-(t.x * inst.rowX.x + t.y * inst.rowY.x + t.z * inst.rowZ.x),
                               -(t.x * inst.rowX.y + t.y * inst.rowY.y + t.z * inst.rowZ.y),
                               -(t.x * inst.rowX.z + t.y * inst.rowY.z + t.z * inst.rowZ.z)};
                inst.group = rd16(p + 0x18);
                inst.article = rd16(p + 0x1A);
                instances.push_back(inst);
            }
        } else if (kind == 0x6361u) {  // 'ca': one article record each
            articleData[static_cast<std::uint16_t>(rec.tag & 0xffffu)] = rec.dataOff;
        }
    }
    world.instanceCount += static_cast<int>(instances.size());
    ++world.packCount;

    for (const Instance& inst : instances) {
        auto ait = articleData.find(inst.article);
        if (ait == articleData.end()) continue;
        const std::byte* art = blob + ait->second;
        size_t artOff = ait->second;
        if (artOff + 16 > blobLen) continue;
        std::uint16_t stripCount = rd16(art);
        std::uint16_t stripsSize = rd16(art + 2);
        std::uint16_t barrierCount = rd16(art + 4);
        std::uint8_t surfaceCount = static_cast<std::uint8_t>(art[9]);
        const std::byte* spheres = art + 16;
        const std::byte* barrierBase = art + 16 + stripsSize;
        const std::byte* surfaces = barrierBase + static_cast<size_t>(barrierCount) * 32;
        auto surfaceHash = [&](std::uint8_t idx) -> std::uint32_t {
            if (idx >= surfaceCount) return 0;
            size_t so = static_cast<size_t>(surfaces - blob) + static_cast<size_t>(idx) * 4;
            return so + 4 <= blobLen ? rd32(blob + so) : 0;
        };
        // Triangle strips: packed 8-byte vertices relative to sphere centres.
        for (std::uint16_t s = 0; s < stripCount; ++s) {
            const std::byte* sph = spheres + static_cast<size_t>(s) * 16;
            if (sph + 16 > blob + blobLen) break;
            core::Vec3 centre{rdf(sph), rdf(sph + 4), rdf(sph + 8)};
            std::uint16_t voff = rd16(sph + 14);
            const std::byte* verts = art + 16 + voff;
            if (verts + 8 > blob + blobLen) continue;
            std::uint16_t vcount = rd16(verts + 6);
            auto vertex = [&](std::uint16_t i, core::Vec3& outPos, std::uint8_t& surf,
                              std::uint8_t& vflags) -> bool {
                const std::byte* v = verts + static_cast<size_t>(i) * 8;
                if (v + 8 > blob + blobLen) return false;
                core::Vec3 lp{
                    centre.x + static_cast<float>(static_cast<std::int16_t>(rd16(v))) / 128.0f,
                    centre.y + static_cast<float>(static_cast<std::int16_t>(rd16(v + 2))) / 128.0f,
                    centre.z + static_cast<float>(static_cast<std::int16_t>(rd16(v + 4))) / 128.0f};
                outPos = instanceWorld(inst, lp);
                surf = static_cast<std::uint8_t>(v[6]);
                vflags = static_cast<std::uint8_t>(v[7]);
                return true;
            };
            for (std::uint16_t i = 2; i < vcount; ++i) {
                CollisionTriangle tri;
                std::uint8_t surf = 0, vflags = 0;
                if (!vertex(i - 2, tri.v[0], surf, vflags) ||
                    !vertex(i - 1, tri.v[1], surf, vflags) || !vertex(i, tri.v[2], surf, vflags))
                    break;
                tri.surfaceHash = surfaceHash(surf);
                tri.flags = vflags;
                tri.normal = cross(tri.v[1] - tri.v[0], tri.v[2] - tri.v[0]).normalized();
                if (tri.normal.length() > 0.5f) insertTri(world, tri);
            }
        }
        // Wall segments. Grouped instances carry race/pursuit gates that
        // must not block free driving, so their barriers are dropped.
        if (inst.group != 0) continue;
        for (std::uint16_t b = 0; b < barrierCount; ++b) {
            const std::byte* bp = barrierBase + static_cast<size_t>(b) * 32;
            if (bp + 32 > blob + blobLen) break;
            CollisionBarrier barrier;
            core::Vec3 pa{rdf(bp), rdf(bp + 4), rdf(bp + 8)};
            core::Vec3 pb{rdf(bp + 16), rdf(bp + 20), rdf(bp + 24)};
            barrier.a = instanceWorld(inst, pa);
            barrier.b = instanceWorld(inst, pb);
            barrier.surfaceHash = surfaceHash(static_cast<std::uint8_t>(bp[12]));
            barrier.flags = static_cast<std::uint8_t>(bp[13]);
            barrier.minZ = std::min(barrier.a.z, barrier.b.z);
            barrier.maxZ = std::max(barrier.a.z, barrier.b.z);
            float dx = barrier.b.x - barrier.a.x, dy = barrier.b.y - barrier.a.y;
            float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-6f) continue;
            barrier.normal = {dy / len, -dx / len, 0};
            insertBarrier(world, barrier);
        }
    }
}

std::optional<float> triHeightAt(const CollisionTriangle& tri, float x, float y) {
    const core::Vec3& a = tri.v[0];
    const core::Vec3& b = tri.v[1];
    const core::Vec3& c = tri.v[2];
    float denom = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
    if (std::abs(denom) < 1e-9f) return std::nullopt;
    float w0 = ((b.y - c.y) * (x - c.x) + (c.x - b.x) * (y - c.y)) / denom;
    float w1 = ((c.y - a.y) * (x - c.x) + (a.x - c.x) * (y - c.y)) / denom;
    float w2 = 1.0f - w0 - w1;
    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) return std::nullopt;
    return w0 * a.z + w1 * b.z + w2 * c.z;
}

bool segmentTriHit(const core::Vec3& from, const core::Vec3& dir, const CollisionTriangle& tri,
                   float& tOut) {
    core::Vec3 e1 = tri.v[1] - tri.v[0];
    core::Vec3 e2 = tri.v[2] - tri.v[0];
    core::Vec3 pv = cross(dir, e2);
    float det = dot(e1, pv);
    if (std::abs(det) < 1e-12f) return false;
    float inv = 1.0f / det;
    core::Vec3 tv = from - tri.v[0];
    float u = dot(tv, pv) * inv;
    if (u < -1e-6f || u > 1.0f + 1e-6f) return false;
    core::Vec3 qv = cross(tv, e1);
    float v = dot(dir, qv) * inv;
    if (v < -1e-6f || u + v > 1.0f + 1e-6f) return false;
    float t = dot(e2, qv) * inv;
    if (t < 0.0f || t > 1.0f) return false;
    tOut = t;
    return true;
}

}  // namespace

CollisionWorld loadCollisionWorld(const fs::IArchive& archive) {
    CollisionWorld world;
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        const fs::ArchiveEntry& entry = archive.entries()[i];
        if ((entry.typeId & 0x7fffffffu) != 0x0003B801u) continue;
        auto payload = archive.read(i);
        if (!payload) continue;
        size_t fill = (16 - (entry.offset % 16)) % 16;
        parsePack(*payload, fill, world);
    }
    return world;
}

std::optional<GroundSample> sampleGround(const CollisionWorld& world, float x, float y,
                                         float ceilingZ) {
    auto it = world.triCells.find(cellKey(cellOf(x, world.cellSize), cellOf(y, world.cellSize)));
    if (it == world.triCells.end()) return std::nullopt;
    std::optional<GroundSample> best;
    for (int index : it->second) {
        const CollisionTriangle& tri = world.triangles[static_cast<size_t>(index)];
        if (tri.flags & 0x08) continue;
        if (std::abs(tri.normal.z) < 0.2f) continue;  // wall faces are not ground
        auto h = triHeightAt(tri, x, y);
        if (!h || *h > ceilingZ) continue;
        if (!best || *h > best->height) {
            core::Vec3 n = tri.normal;
            if (n.z < 0) n = n * -1.0f;
            best = GroundSample{*h, n, tri.surfaceHash};
        }
    }
    return best;
}

std::optional<SegmentSample> sampleWallSegment(const CollisionWorld& world, const core::Vec3& from,
                                               const core::Vec3& to) {
    core::Vec3 dir = to - from;
    if (dir.length() < 1e-9f) return std::nullopt;
    float minX = std::min(from.x, to.x), maxX = std::max(from.x, to.x);
    float minY = std::min(from.y, to.y), maxY = std::max(from.y, to.y);
    int cx0 = cellOf(minX, world.cellSize), cx1 = cellOf(maxX, world.cellSize);
    int cy0 = cellOf(minY, world.cellSize), cy1 = cellOf(maxY, world.cellSize);
    if (cx1 - cx0 > 64 || cy1 - cy0 > 64) return std::nullopt;
    std::optional<SegmentSample> best;
    auto consider = [&](const SegmentSample& hit) {
        if (!best || hit.t < best->t) best = hit;
    };
    for (int cx = cx0; cx <= cx1; ++cx) {
        for (int cy = cy0; cy <= cy1; ++cy) {
            long long key = cellKey(cx, cy);
            if (auto it = world.triCells.find(key); it != world.triCells.end()) {
                for (int index : it->second) {
                    const CollisionTriangle& tri = world.triangles[static_cast<size_t>(index)];
                    if (std::abs(tri.normal.z) >= 0.6f) continue;
                    float t = 0;
                    if (!segmentTriHit(from, dir, tri, t)) continue;
                    core::Vec3 n = tri.normal;
                    if (dot(n, dir) > 0) n = n * -1.0f;
                    consider(SegmentSample{t, from + dir * t, n, tri.surfaceHash, false});
                }
            }
            if (auto it = world.barrierCells.find(key); it != world.barrierCells.end()) {
                for (int index : it->second) {
                    const CollisionBarrier& b = world.barriers[static_cast<size_t>(index)];
                    float ex = b.b.x - b.a.x, ey = b.b.y - b.a.y;
                    float denom = cross2(dir.x, dir.y, ex, ey);
                    if (std::abs(denom) < 1e-12f) continue;
                    float wx = b.a.x - from.x, wy = b.a.y - from.y;
                    float t = cross2(wx, wy, ex, ey) / denom;
                    float u = cross2(wx, wy, dir.x, dir.y) / denom;
                    if (t < 0.0f || t > 1.0f || u < 0.0f || u > 1.0f) continue;
                    float z = from.z + dir.z * t;
                    if (z <= b.minZ || z >= b.maxZ) continue;
                    if ((b.flags & 0x10) == 0 && dot(from - b.a, b.normal) <= 0) continue;
                    core::Vec3 n = b.normal;
                    if (dot(n, dir) > 0) n = n * -1.0f;
                    consider(SegmentSample{t, from + dir * t, n, b.surfaceHash, true});
                }
            }
        }
    }
    return best;
}

}  // namespace nfsmw::assets
