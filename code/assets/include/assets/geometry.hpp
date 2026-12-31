// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <fs/archive.hpp>
#include <string>
#include <vector>

namespace nfsmw::assets {

struct GeometryPart {
    std::string name;
    std::vector<std::uint32_t> textureHashes;  // u32s from the 0x134012 chunk (trailer hashes)
    std::vector<core::Vec3> positions;
    std::vector<core::Vec3> normals;
    std::vector<core::Vec2> uvs;
    std::vector<core::Vec3> colors;
    std::vector<std::uint32_t> indices;
};

struct CarModel {
    std::string name;
    std::vector<GeometryPart> parts;
    core::Vec3 boundsMin;
    core::Vec3 boundsMax;
    std::uint64_t totalVertices = 0;
    std::uint64_t totalIndices = 0;
    int skippedParts = 0;  // submeshes that failed validation (see docs/FORMATS.md)
};

// Parses a car GEOMETRY.BIN chunk archive (opened via fs::openArchive).
// Returns nullopt if the archive has no recognizable car submeshes.
std::optional<CarModel> parseCarGeometry(const fs::IArchive& archive, std::string carName);

}  // namespace nfsmw::assets
