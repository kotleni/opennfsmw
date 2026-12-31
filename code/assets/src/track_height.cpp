// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/track_height.hpp>
#include <cmath>

namespace nfsmw::assets {
namespace {

long long cellKey(int cx, int cz) {
    return (static_cast<long long>(cx) << 32) | static_cast<unsigned int>(cz);
}

int cellOf(float v, float cellSize) { return static_cast<int>(std::floor(v / cellSize)); }

// Barycentric z at (x,y) for a triangle seen from above; nullopt outside.
std::optional<float> triHeightAt(const core::Vec3& a, const core::Vec3& b, const core::Vec3& c,
                                 float x, float y) {
    float denom = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
    if (std::abs(denom) < 1e-9f) return std::nullopt;
    float w0 = ((b.y - c.y) * (x - c.x) + (c.x - b.x) * (y - c.y)) / denom;
    float w1 = ((c.y - a.y) * (x - c.x) + (a.x - c.x) * (y - c.y)) / denom;
    float w2 = 1.0f - w0 - w1;
    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) return std::nullopt;
    return w0 * a.z + w1 * b.z + w2 * c.z;
}

}  // namespace

HeightGrid buildHeightGrid(const std::vector<GeometryPart>& parts, float cellSize) {
    HeightGrid grid;
    grid.cellSize = cellSize;
    for (const GeometryPart& part : parts) {
        size_t triCount = part.indices.size() / 3;
        for (size_t t = 0; t < triCount; ++t) {
            HeightGrid::Tri tri;
            for (int k = 0; k < 3; ++k) tri.v[k] = part.positions[part.indices[t * 3 + k]];
            float minX = std::min({tri.v[0].x, tri.v[1].x, tri.v[2].x});
            float maxX = std::max({tri.v[0].x, tri.v[1].x, tri.v[2].x});
            float minY = std::min({tri.v[0].y, tri.v[1].y, tri.v[2].y});
            float maxY = std::max({tri.v[0].y, tri.v[1].y, tri.v[2].y});
            if (maxX - minX > 512.0f || maxY - minY > 512.0f)
                continue;  // degenerate skybox-scale tris
            int index = static_cast<int>(grid.tris.size());
            grid.tris.push_back(tri);
            int cx0 = cellOf(minX, cellSize), cx1 = cellOf(maxX, cellSize);
            int cy0 = cellOf(minY, cellSize), cy1 = cellOf(maxY, cellSize);
            for (int cx = cx0; cx <= cx1; ++cx)
                for (int cy = cy0; cy <= cy1; ++cy) grid.cells[cellKey(cx, cy)].push_back(index);
        }
    }
    return grid;
}

std::optional<float> sampleHeight(const HeightGrid& grid, float x, float y) {
    auto it = grid.cells.find(cellKey(cellOf(x, grid.cellSize), cellOf(y, grid.cellSize)));
    if (it == grid.cells.end()) return std::nullopt;
    std::optional<float> best;
    for (int index : it->second) {
        const HeightGrid::Tri& tri = grid.tris[static_cast<size_t>(index)];
        if (auto z = triHeightAt(tri.v[0], tri.v[1], tri.v[2], x, y); z && (!best || *z > *best))
            best = z;
    }
    return best;
}

std::optional<float> sampleHeightBelow(const HeightGrid& grid, float x, float y, float ceilingZ) {
    auto it = grid.cells.find(cellKey(cellOf(x, grid.cellSize), cellOf(y, grid.cellSize)));
    if (it == grid.cells.end()) return std::nullopt;
    std::optional<float> best;
    for (int index : it->second) {
        const HeightGrid::Tri& tri = grid.tris[static_cast<size_t>(index)];
        if (auto z = triHeightAt(tri.v[0], tri.v[1], tri.v[2], x, y); z && *z <= ceilingZ && (!best || *z > *best))
            best = z;
    }
    return best;
}

}  // namespace nfsmw::assets
