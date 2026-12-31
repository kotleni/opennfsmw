// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <assets/geometry.hpp>
#include <fs/archive.hpp>

#include <cstdint>
#include <vector>

namespace nfsmw::assets {

struct SceneryInstance {
    std::uint32_t solidHash = 0;
    core::Vec3 position{};
    float rotation[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // row-major rows, object axes in world space
    core::Vec3 bboxMin{};
    core::Vec3 bboxMax{};
    std::uint32_t excludeFlags = 0;
};

// Parses ScenerySection containers (0x34100) from a chunk archive:
// 0x34102 SceneryInfo records (72 B: name, 4 LOD solid hashes) and
// 0x34103 SceneryInstance records (64 B: world bbox, position, packed
// i16 rotation /8192, info index). Instances resolve to the first
// non-zero LOD solid hash of their info.
std::vector<SceneryInstance> parseSceneryInstances(const fs::IArchive& archive);

// Expands instances against a parsed model into world-space parts.
// Instances whose solid cannot be resolved are skipped. World-space
// instances carry identity transforms in their data, so one code path
// serves both.
std::vector<GeometryPart> buildWorldParts(const GeometryModel& model,
                                          const std::vector<SceneryInstance>& instances);

}  // namespace nfsmw::assets
