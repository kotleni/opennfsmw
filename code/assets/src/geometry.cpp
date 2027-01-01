// SPDX-License-Identifier: GPL-2.0-only
#include <assets/geometry.hpp>

#include <core/log.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <unordered_map>

namespace nfsmw::assets {
namespace {

std::uint32_t readU32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) | (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

std::uint16_t readU16(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(d[off]) |
                                      (static_cast<std::uint16_t>(d[off + 1]) << 8));
}

float readF32(const std::vector<std::byte>& d, size_t off) {
    std::uint32_t bits = readU32(d, off);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// Payloads are left-padded with 0x11 to their alignment; the entry's file
// offset tells us the fill length exactly.
size_t alignmentFill(const fs::ArchiveEntry& entry, size_t alignment) {
    return (alignment - (entry.offset % alignment)) % alignment;
}

struct SolidEntries {
    std::optional<size_t> info;      // 0x134011
    std::optional<size_t> textures;  // 0x134012
    std::optional<size_t> materials;  // 0x134013 (light-material hash list)
    std::optional<size_t> platInfo;  // 0x134900
    std::optional<size_t> pivots;    // 0x13401a (solid-level pivot records)
    std::optional<size_t> groups;    // 0x134b02
    std::optional<size_t> indices;   // 0x134b03
    std::vector<size_t> buffers;     // 0x134b01, in file order
};

struct ShadingGroup {
    core::Vec3 boundsMin, boundsMax;
    std::uint8_t diffuseSlot = 0;
    std::uint8_t lightMaterialNumber = 0xFF;
    std::uint32_t effectId = 0;
    std::uint32_t numVerts = 0;
    std::uint32_t numIndices = 0;
};

// Stride by effect id (community layout tables): the common prefix is
// pos f32x3, normal f32x3, color u32, uv f32x2 (36 bytes); bone/tangent
// effects append blend or tangent data (60), skyshader adds a UV pair (44).
std::optional<size_t> strideForEffect(std::uint32_t effectId) {
    switch (effectId) {
        case 0:  // WorldShader
        case 4:  // CarShader
        case 5:  // GlossyWindow
        case 6:  // billboardshader
            return 36;
        case 1:  // WorldReflectShader
        case 3:  // WorldNormalMap
        case 2:  // WorldBoneShader
            return 60;
        case 19:  // skyshader
            return 44;
        default:
            return std::nullopt;
    }
}

// Parses one solid (0x134010 group) into per-shading-group parts appended
// to the model. Returns false when the solid does not validate.
bool parseSolid(const fs::IArchive& archive, const SolidEntries& entries, GeometryModel& model) {
    if (!entries.info) return false;
    const fs::ArchiveEntry& infoEntry = archive.entries()[*entries.info];
    auto info = archive.read(*entries.info);
    if (!info) return false;
    size_t fill = alignmentFill(infoEntry, 0x10);
    if (info->size() < fill + 160) return false;
    std::uint8_t version = static_cast<std::uint8_t>((*info)[fill + 12]);
    if (version != 0x16 && version != 0x18) return false;
    std::uint32_t solidHash = readU32(*info, fill + 16);
    std::string solidName;
    for (size_t i = fill + 160; i < info->size() && (*info)[i] != std::byte{0}; ++i)
        solidName.push_back(static_cast<char>((*info)[i]));

    std::vector<std::uint32_t> textureHashes;
    if (entries.textures) {
        if (auto data = archive.read(*entries.textures)) {
            for (size_t o = 0; o + 4 <= data->size(); o += 8) textureHashes.push_back(readU32(*data, o));
        }
    }
    std::vector<std::uint32_t> materialHashes;
    if (entries.materials) {
        if (auto data = archive.read(*entries.materials)) {
            for (size_t o = 0; o + 4 <= data->size(); o += 8) materialHashes.push_back(readU32(*data, o));
        }
    }

    std::vector<PivotRecord> solidPivots;
    if (entries.pivots) {
        if (auto pivotData = archive.read(*entries.pivots)) {
            size_t pivotFill = alignmentFill(archive.entries()[*entries.pivots], 0x10);
            if (pivotData->size() >= pivotFill) {
                size_t recordCount = (pivotData->size() - pivotFill) / 80;
                solidPivots.reserve(recordCount);
                for (size_t ri = 0; ri < recordCount; ++ri) {
                    size_t base = pivotFill + ri * 80;
                    PivotRecord rec;
                    rec.hash = readU32(*pivotData, base);
                    for (int k = 0; k < 16; ++k)
                        rec.matrix.m[static_cast<size_t>(k)] = readF32(*pivotData, base + 16 + static_cast<size_t>(k) * 4);
                    solidPivots.push_back(rec);
                }
            }
        }
    }

    if (!entries.groups || !entries.indices || entries.buffers.empty()) return false;
    auto groupsData = archive.read(*entries.groups);
    auto indicesData = archive.read(*entries.indices);
    if (!groupsData || !indicesData) return false;
    size_t groupFill = alignmentFill(archive.entries()[*entries.groups], 0x10);
    if (groupsData->size() < groupFill) return false;
    size_t groupCount = (groupsData->size() - groupFill) / 104;
    if (groupCount == 0) return false;

    std::vector<ShadingGroup> groups(groupCount);
    for (size_t gi = 0; gi < groupCount; ++gi) {
        size_t base = groupFill + gi * 104;
        ShadingGroup& g = groups[gi];
        g.boundsMin = {readF32(*groupsData, base), readF32(*groupsData, base + 4), readF32(*groupsData, base + 8)};
        g.boundsMax = {readF32(*groupsData, base + 12), readF32(*groupsData, base + 16),
                       readF32(*groupsData, base + 20)};
        g.diffuseSlot = static_cast<std::uint8_t>((*groupsData)[base + 24]);
        g.lightMaterialNumber = static_cast<std::uint8_t>((*groupsData)[base + 29]);
        g.effectId = readU32(*groupsData, base + 48);
        g.numVerts = readU32(*groupsData, base + 60);
        g.numIndices = readU32(*groupsData, base + 92);
    }

    size_t indexFill = alignmentFill(archive.entries()[*entries.indices], 0x10);
    if (indicesData->size() < indexFill) return false;
    size_t availableIndices = (indicesData->size() - indexFill) / 2;

    // Split groups into runs of equal effect; run k uses buffers[k].
    struct Run {
        std::uint32_t effectId = 0;
        size_t firstGroup = 0;
        size_t groupCount = 0;
        size_t totalVerts = 0;
    };
    std::vector<Run> runs;
    for (size_t gi = 0; gi < groupCount; ++gi) {
        if (gi == 0 || groups[gi].effectId != groups[gi - 1].effectId) runs.push_back({groups[gi].effectId, gi, 0, 0});
        runs.back().groupCount++;
        runs.back().totalVerts += groups[gi].numVerts;
    }
    if (runs.size() != entries.buffers.size()) return false;

    std::vector<std::vector<std::byte>> bufferData;
    for (size_t bi : entries.buffers) {
        auto data = archive.read(bi);
        if (!data) return false;
        size_t f = alignmentFill(archive.entries()[bi], 0x80);
        if (data->size() < f) return false;
        bufferData.emplace_back(data->begin() + static_cast<long>(f), data->end());
    }
    for (size_t r = 0; r < runs.size(); ++r) {
        auto stride = strideForEffect(runs[r].effectId);
        if (!stride) return false;
        if (bufferData[r].size() != runs[r].totalVerts * *stride) return false;
    }

    bool anyPart = false;
    size_t indexCursor = 0;
    for (size_t r = 0; r < runs.size(); ++r) {
        size_t stride = *strideForEffect(runs[r].effectId);
        size_t runVertBase = 0;
        for (size_t gi0 = 0; gi0 < runs[r].groupCount; ++gi0) {
            const ShadingGroup& g = groups[runs[r].firstGroup + gi0];
            const std::vector<std::byte>& buf = bufferData[r];
            GeometryPart part;
            part.name = solidName;
            part.solidHash = solidHash;
            part.pivots = solidPivots;
            part.textureHashes = textureHashes;
            part.diffuseSlot = g.diffuseSlot;
            if (g.diffuseSlot < textureHashes.size()) part.diffuseHash = textureHashes[g.diffuseSlot];
            if (g.lightMaterialNumber != 0xFF && g.lightMaterialNumber < materialHashes.size())
                part.lightMaterialHash = materialHashes[g.lightMaterialNumber];
            part.effectId = g.effectId;
            part.positions.reserve(g.numVerts);
            part.normals.reserve(g.numVerts);
            part.colors.reserve(g.numVerts);
            part.colorAlphas.reserve(g.numVerts);
            part.uvs.reserve(g.numVerts);
            bool hasUv1 = stride >= 44 && (g.effectId == 1 || g.effectId == 3 || g.effectId == 19);
            bool hasTangent = stride >= 60 && (g.effectId == 1 || g.effectId == 3);
            if (hasUv1) part.uvs1.reserve(g.numVerts);
            if (hasTangent) part.tangents.reserve(g.numVerts);
            core::Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
            for (std::uint32_t v = 0; v < g.numVerts; ++v) {
                size_t o = (runVertBase + v) * stride;
                core::Vec3 p{readF32(buf, o), readF32(buf, o + 4), readF32(buf, o + 8)};
                part.positions.push_back(p);
                part.normals.push_back({readF32(buf, o + 12), readF32(buf, o + 16), readF32(buf, o + 20)});
                std::uint32_t color = readU32(buf, o + 24);
                part.colors.push_back({((color >> 16) & 0xffu) / 255.0f, ((color >> 8) & 0xffu) / 255.0f,
                                       (color & 0xffu) / 255.0f});
                part.colorAlphas.push_back(static_cast<float>((color >> 24) & 0xffu) / 255.0f);
                part.uvs.push_back({readF32(buf, o + 28), readF32(buf, o + 32)});
                if (hasUv1) part.uvs1.push_back({readF32(buf, o + 36), readF32(buf, o + 40)});
                if (hasTangent)
                    part.tangents.push_back({readF32(buf, o + 44), readF32(buf, o + 48),
                                             readF32(buf, o + 52), readF32(buf, o + 56)});
                mn.x = std::min(mn.x, p.x);
                mn.y = std::min(mn.y, p.y);
                mn.z = std::min(mn.z, p.z);
                mx.x = std::max(mx.x, p.x);
                mx.y = std::max(mx.y, p.y);
                mx.z = std::max(mx.z, p.z);
            }
            // Declared group bounds must contain the parsed vertices.
            const float tol = 0.25f;
            if (mn.x < g.boundsMin.x - tol || mn.y < g.boundsMin.y - tol || mn.z < g.boundsMin.z - tol ||
                mx.x > g.boundsMax.x + tol || mx.y > g.boundsMax.y + tol || mx.z > g.boundsMax.z + tol) {
                indexCursor += g.numIndices;
                runVertBase += g.numVerts;
                continue;
            }
            part.indices.reserve(g.numIndices);
            bool indicesOk = true;
            for (std::uint32_t ii = 0; ii < g.numIndices; ++ii) {
                if (indexCursor + ii >= availableIndices) {
                    indicesOk = false;
                    break;
                }
                std::uint32_t value = readU16(*indicesData, indexFill + (indexCursor + ii) * 2);
                if (value < runVertBase || value >= runVertBase + g.numVerts) {
                    indicesOk = false;
                    break;
                }
                part.indices.push_back(value - static_cast<std::uint32_t>(runVertBase));
            }
            indexCursor += g.numIndices;
            runVertBase += g.numVerts;
            if (!indicesOk || part.indices.empty()) continue;

            for (const core::Vec3& p : part.positions) {
                model.boundsMin.x = std::min(model.boundsMin.x, p.x);
                model.boundsMin.y = std::min(model.boundsMin.y, p.y);
                model.boundsMin.z = std::min(model.boundsMin.z, p.z);
                model.boundsMax.x = std::max(model.boundsMax.x, p.x);
                model.boundsMax.y = std::max(model.boundsMax.y, p.y);
                model.boundsMax.z = std::max(model.boundsMax.z, p.z);
            }
            model.totalVertices += part.positions.size();
            model.totalIndices += part.indices.size();
            model.solidParts[solidHash].push_back(model.parts.size());
            model.parts.push_back(std::move(part));
            anyPart = true;
        }
    }
    return anyPart;
}

}  // namespace

std::optional<GeometryModel> parseGeometry(const fs::IArchive& archive, std::string modelName) {
    // Collect solid entries by 0x134010 group path.
    std::map<std::string, SolidEntries> solids;
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        const std::string& name = archive.entries()[i].name;
        size_t gpos = name.find("/t134010_");
        if (gpos == std::string::npos) continue;
        size_t groupEnd = name.find('/', gpos + 1);
        if (groupEnd == std::string::npos) continue;
        std::string groupKey = name.substr(0, groupEnd);
        std::string rest = name.substr(groupEnd + 1);
        SolidEntries& s = solids[groupKey];
        auto leafType = [&]() -> std::optional<std::uint32_t> {
            size_t us = rest.rfind('_');
            if (us == std::string::npos || us < 1 || rest[0] != 't') return std::nullopt;
            try {
                return static_cast<std::uint32_t>(std::stoul(rest.substr(1, us - 1), nullptr, 16));
            } catch (...) {
                return std::nullopt;
            }
        };
        if (rest.rfind("t134100_", 0) == 0) {
            size_t leafSlash = rest.find('/');
            if (leafSlash == std::string::npos) continue;
            std::string leaf = rest.substr(leafSlash + 1);
            size_t us = leaf.rfind('_');
            if (us == std::string::npos) continue;
            std::uint32_t type = 0;
            try {
                type = static_cast<std::uint32_t>(std::stoul(leaf.substr(1, us - 1), nullptr, 16));
            } catch (...) {
                continue;
            }
            if (type == 0x134b01) s.buffers.push_back(i);
            else if (type == 0x134b02) s.groups = i;
            else if (type == 0x134b03) s.indices = i;
            else if (type == 0x134900) s.platInfo = i;
        } else if (auto type = leafType(); type) {
            if (*type == 0x134011) s.info = i;
            else if (*type == 0x134012) s.textures = i;
            else if (*type == 0x134013) s.materials = i;
            else if (*type == 0x13401a) s.pivots = i;
        }
    }
    if (solids.empty()) return std::nullopt;

    GeometryModel model;
    model.name = std::move(modelName);
    model.boundsMin = {1e30f, 1e30f, 1e30f};
    model.boundsMax = {-1e30f, -1e30f, -1e30f};
    for (const auto& [key, entries] : solids) {
        (void)key;
        if (!parseSolid(archive, entries, model)) ++model.skippedParts;
    }
    if (model.parts.empty()) return std::nullopt;
    core::logInfo(std::format("geometry {}: {} parts ({} skipped), {} verts, {} indices", model.name,
                              model.parts.size(), model.skippedParts, model.totalVertices,
                              model.totalIndices));
    return model;
}

std::optional<GeometryModel> parseCarGeometry(const fs::IArchive& archive, std::string carName) {
    return parseGeometry(archive, std::move(carName));
}

}  // namespace nfsmw::assets
