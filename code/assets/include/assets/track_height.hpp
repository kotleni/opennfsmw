// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <assets/geometry.hpp>
#include <optional>
#include <unordered_map>
#include <vector>

namespace nfsmw::assets {

// Coarse spatial hash over world-space triangles for ground-height queries
// (driving surface sampling). Built from a parsed geometry model.
struct HeightGrid {
    struct Tri {
        core::Vec3 v[3];
    };
    float cellSize = 8.0f;
    std::vector<Tri> tris;
    std::unordered_map<long long, std::vector<int>> cells;  // (cx,cz) packed -> tri indices
};

HeightGrid buildHeightGrid(const std::vector<GeometryPart>& parts, float cellSize = 8.0f);

// Highest triangle surface at (x,y) (world x/y plane, z up), if any.
std::optional<float> sampleHeight(const HeightGrid& grid, float x, float y);

// Highest surface at (x,y) not above ceilingZ (ground following under
// overpasses/roofs: returns the drivable surface below the ceiling).
std::optional<float> sampleHeightBelow(const HeightGrid& grid, float x, float y, float ceilingZ);

}  // namespace nfsmw::assets
