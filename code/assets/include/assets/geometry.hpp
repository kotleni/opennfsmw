// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <fs/archive.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfsmw::assets {

// One 0x13401a pivot record of a solid: node hash + row-major file
// matrix (stored flat; copying the 16 floats into the column-major
// Mat4 in order yields the correct transform, translation at
// m[12..14]).
struct PivotRecord {
    std::uint32_t hash = 0;
    core::Mat4 matrix{};
};

struct GeometryPart {
    std::string name;  // solid name (shared by all shading groups of the solid)
    std::uint32_t solidHash = 0;
    std::uint32_t diffuseHash = 0;  // resolved diffuse texture hash for this group, 0 = none
    int diffuseSlot = 0;            // index of the diffuse hash in textureHashes
    std::uint32_t lightMaterialHash = 0;  // resolved light-material record hash, 0 = none
    std::uint32_t effectId = 0;           // shading-group effect index (material family)
    std::vector<std::uint32_t> textureHashes;  // u32s from the 0x134012 chunk (trailer hashes)
    std::vector<core::Vec3> positions;
    std::vector<core::Vec3> normals;
    std::vector<core::Vec2> uvs;
    std::vector<core::Vec2> uvs1;       // second UV set (sky/normal/reflect layouts)
    std::vector<core::Vec4> tangents;   // xyz tangent, w handedness (effects 1/3)
    std::vector<core::Vec3> colors;       // D3DCOLOR RGB (normalized bytes)
    std::vector<float> colorAlphas;       // D3DCOLOR alpha per vertex
    std::vector<PivotRecord> pivots;      // 0x13401a records of this solid (usually empty)
    std::vector<std::uint32_t> indices;
};

struct GeometryModel {
    std::string name;
    std::vector<GeometryPart> parts;  // one per shading group, local space
    std::unordered_map<std::uint32_t, std::vector<size_t>> solidParts;  // solid hash -> part indices
    core::Vec3 boundsMin;
    core::Vec3 boundsMax;
    std::uint64_t totalVertices = 0;
    std::uint64_t totalIndices = 0;
    int skippedParts = 0;  // submeshes that failed validation (see docs/FORMATS.md)
};

using CarModel = GeometryModel;

// Parses any chunk-stream geometry archive (car GEOMETRY.BIN, track
// STREAM bundles) opened via fs::openArchive, producing one part per
// shading group in solid-local space. Returns nullopt if no solid parses.
std::optional<GeometryModel> parseGeometry(const fs::IArchive& archive, std::string modelName);
std::optional<GeometryModel> parseCarGeometry(const fs::IArchive& archive, std::string carName);

}  // namespace nfsmw::assets
