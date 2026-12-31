// SPDX-License-Identifier: GPL-2.0-only
#include <assets/scenery.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>

namespace nfsmw::assets {
namespace {

std::uint32_t readU32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) | (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

std::int16_t readI16(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(d[off]) |
                                     (static_cast<std::uint16_t>(d[off + 1]) << 8));
}

float readF32(const std::vector<std::byte>& d, size_t off) {
    std::uint32_t bits = readU32(d, off);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

size_t alignmentFill(const fs::ArchiveEntry& entry, size_t alignment) {
    return (alignment - (entry.offset % alignment)) % alignment;
}

struct SectionData {
    std::vector<std::vector<std::byte>> infos;     // raw 72-byte records
    std::optional<std::vector<std::byte>> instances;  // raw payload after fill
    size_t instancesFill = 0;
    bool hasInstances = false;
};

}  // namespace

std::vector<SceneryInstance> parseSceneryInstances(const fs::IArchive& archive) {
    // Group leaves by top-level section container (first path segment).
    std::map<std::string, SectionData> sections;
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        const std::string& name = archive.entries()[i].name;
        size_t firstSlash = name.find('/');
        if (firstSlash == std::string::npos) continue;
        std::string section = name.substr(0, firstSlash);
        if (section.rfind("t034100_", 0) != 0) continue;
        SectionData& sd = sections[section];
        if (name.find("/t034102_") != std::string::npos) {
            auto data = archive.read(i);
            if (!data) continue;
            for (size_t o = 0; o + 72 <= data->size(); o += 72)
                sd.infos.emplace_back(data->begin() + static_cast<long>(o),
                                      data->begin() + static_cast<long>(o + 72));
        } else if (name.find("/t034103_") != std::string::npos && !sd.hasInstances) {
            auto data = archive.read(i);
            if (!data) continue;
            sd.instancesFill = alignmentFill(archive.entries()[i], 0x10);
            sd.instances = std::move(*data);
            sd.hasInstances = true;
        }
    }

    std::vector<SceneryInstance> out;
    for (auto& [key, sd] : sections) {
        (void)key;
        if (!sd.hasInstances || !sd.instances) continue;
        const std::vector<std::byte>& data = *sd.instances;
        for (size_t o = sd.instancesFill; o + 64 <= data.size(); o += 64) {
            std::int16_t infoIndex = readI16(data, o + 62);
            if (infoIndex < 0 || static_cast<size_t>(infoIndex) >= sd.infos.size()) continue;
            const std::vector<std::byte>& info = sd.infos[static_cast<size_t>(infoIndex)];
            std::uint32_t solidHash = 0;
            for (int k = 0; k < 4; ++k) {
                solidHash = readU32(info, 24 + static_cast<size_t>(k) * 4);
                if (solidHash != 0) break;
            }
            if (solidHash == 0) continue;
            SceneryInstance inst;
            inst.solidHash = solidHash;
            inst.bboxMin = {readF32(data, o), readF32(data, o + 4), readF32(data, o + 8)};
            inst.bboxMax = {readF32(data, o + 12), readF32(data, o + 16), readF32(data, o + 20)};
            inst.excludeFlags = readU32(data, o + 24);
            inst.position = {readF32(data, o + 32), readF32(data, o + 36), readF32(data, o + 40)};
            for (int k = 0; k < 9; ++k)
                inst.rotation[k] = static_cast<float>(readI16(data, o + 44 + static_cast<size_t>(k) * 2)) / 8192.0f;
            out.push_back(inst);
        }
    }
    return out;
}

std::vector<GeometryPart> buildWorldParts(const GeometryModel& model,
                                          const std::vector<SceneryInstance>& instances) {
    std::vector<GeometryPart> out;
    out.reserve(instances.size());
    for (const SceneryInstance& inst : instances) {
        auto it = model.solidParts.find(inst.solidHash);
        if (it == model.solidParts.end()) continue;
        const float* r = inst.rotation;
        float det = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
                    r[2] * (r[3] * r[7] - r[4] * r[6]);
        bool mirror = det < 0.0f;
        for (size_t partIndex : it->second) {
            const GeometryPart& src = model.parts[partIndex];
            GeometryPart part = src;
            for (size_t v = 0; v < part.positions.size(); ++v) {
                const core::Vec3& p = src.positions[v];
                core::Vec3 w{p.x * r[0] + p.y * r[3] + p.z * r[6] + inst.position.x,
                             p.x * r[1] + p.y * r[4] + p.z * r[7] + inst.position.y,
                             p.x * r[2] + p.y * r[5] + p.z * r[8] + inst.position.z};
                part.positions[v] = w;
                const core::Vec3& n = src.normals[v];
                core::Vec3 rn{n.x * r[0] + n.y * r[3] + n.z * r[6], n.x * r[1] + n.y * r[4] + n.z * r[7],
                              n.x * r[2] + n.y * r[5] + n.z * r[8]};
                part.normals[v] = rn.normalized();
            }
            if (mirror) {
                for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
                    std::swap(part.indices[t + 1], part.indices[t + 2]);
            }
            out.push_back(std::move(part));
        }
    }
    return out;
}

}  // namespace nfsmw::assets
