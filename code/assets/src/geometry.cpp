// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/geometry.hpp>
#include <cmath>
#include <core/log.hpp>
#include <cstdint>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>

namespace nfsmw::assets {
namespace {

constexpr size_t kVertexStride = 36;  // pos3f + normal3f + color32 + uv2f

std::uint32_t readU32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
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

bool allOf(const std::vector<std::byte>& d, size_t begin, size_t end, std::byte value) {
    for (size_t i = begin; i < end; ++i)
        if (d[i] != value) return false;
    return true;
}

// Splits "a/b/t134010_3/t134100_4/t134b01_3" into the part key
// ("a/b/t134010_3") and the masked chunk type of the last segment.
std::optional<std::pair<std::string, std::uint32_t>> splitEntry(const std::string& name) {
    size_t lastSlash = name.rfind('/');
    if (lastSlash == std::string::npos || name[lastSlash + 1] != 't') return std::nullopt;
    size_t underscore = name.find('_', lastSlash);
    if (underscore == std::string::npos) return std::nullopt;
    std::uint32_t type = 0;
    try {
        type = static_cast<std::uint32_t>(
            std::stoul(name.substr(lastSlash + 2, underscore - lastSlash - 2), nullptr, 16));
    } catch (...) {
        return std::nullopt;
    }
    size_t submeshSlash = name.rfind("/t134100_");
    if (submeshSlash == std::string::npos) return std::nullopt;
    return std::pair{name.substr(0, submeshSlash), type};
}

std::string partNameFromHeader(const std::vector<std::byte>& data) {
    // Name is a NUL-terminated string at fixed offset 160 (to end of chunk).
    if (data.size() > 160) {
        std::string name;
        for (size_t i = 160; i < data.size() && data[i] != std::byte{0}; ++i)
            name.push_back(static_cast<char>(data[i]));
        if (name.size() >= 4) return name;
    }
    // Fallback: longest printable run (older/odd headers).
    std::string best;
    std::string current;
    for (std::byte b : data) {
        unsigned char c = static_cast<unsigned char>(b);
        if (c >= 0x20 && c < 0x7f) {
            current.push_back(static_cast<char>(c));
        } else {
            if (current.size() >= 6 && current.size() > best.size()) best = current;
            current.clear();
        }
    }
    if (current.size() >= 6 && current.size() > best.size()) best = current;
    return best;
}

bool validateVertices(const std::vector<std::byte>& b01, size_t start, size_t vertexCount) {
    size_t step = vertexCount / 64;
    if (step == 0) step = 1;
    for (size_t v = 0; v < vertexCount; v += step) {
        size_t o = start + v * kVertexStride + 12;
        float x = readF32(b01, o), y = readF32(b01, o + 4), z = readF32(b01, o + 8);
        float len = std::sqrt(x * x + y * y + z * z);
        if (!(len > 0.7f && len < 1.4f)) return false;
    }
    return true;
}

struct ParsedSubmesh {
    GeometryPart part;
};

std::optional<ParsedSubmesh> parseSubmesh(const std::vector<std::byte>& b01,
                                          const std::vector<std::byte>& b03,
                                          const std::vector<std::byte>& header011) {
    // Index data may carry an 8-byte 0x11 prefix; vertex data sits at the
    // end of b01 behind a variable 0x11 prefix. The prefix is chosen
    // deterministically: an all-0x11 first 8 bytes cannot be real indices
    // (they would form degenerate 4369-valued triangles), and trying 0
    // first would silently shift every triangle grouping by 4 indices
    // on large parts. Validation below still guards the result.
    bool hasPrefix = b03.size() >= 8 && allOf(b03, 0, 8, std::byte{0x11});
    const size_t candidates[2] = {hasPrefix ? size_t{8} : size_t{0},
                                  hasPrefix ? size_t{0} : size_t{8}};
    for (size_t header : candidates) {
        if (header > b03.size() || ((b03.size() - header) % 2) != 0) continue;
        if (header > 0 && !allOf(b03, 0, header, std::byte{0x11})) continue;
        size_t indexCount = (b03.size() - header) / 2;
        if (indexCount == 0) continue;
        std::uint32_t maxIndex = 0;
        for (size_t i = 0; i < indexCount; ++i)
            maxIndex = std::max(maxIndex, static_cast<std::uint32_t>(readU16(b03, header + i * 2)));
        size_t vertexCount = static_cast<size_t>(maxIndex) + 1;
        if (vertexCount * kVertexStride > b01.size()) continue;
        size_t vertexStart = b01.size() - vertexCount * kVertexStride;
        if (!allOf(b01, 0, vertexStart, std::byte{0x11})) continue;
        if (!validateVertices(b01, vertexStart, vertexCount)) continue;

        ParsedSubmesh out;
        out.part.name = partNameFromHeader(header011);
        out.part.positions.reserve(vertexCount);
        out.part.normals.reserve(vertexCount);
        out.part.colors.reserve(vertexCount);
        out.part.uvs.reserve(vertexCount);
        for (size_t v = 0; v < vertexCount; ++v) {
            size_t o = vertexStart + v * kVertexStride;
            out.part.positions.push_back(
                {readF32(b01, o), readF32(b01, o + 4), readF32(b01, o + 8)});
            out.part.normals.push_back(
                {readF32(b01, o + 12), readF32(b01, o + 16), readF32(b01, o + 20)});
            std::uint32_t color = readU32(b01, o + 24);
            out.part.colors.push_back({(color & 0xffu) / 255.0f, ((color >> 8) & 0xffu) / 255.0f,
                                       ((color >> 16) & 0xffu) / 255.0f});
            out.part.uvs.push_back({readF32(b01, o + 28), readF32(b01, o + 32)});
        }
        out.part.indices.reserve(indexCount);
        for (size_t i = 0; i < indexCount; ++i)
            out.part.indices.push_back(readU16(b03, header + i * 2));
        return out;
    }
    return std::nullopt;
}

}  // namespace

std::optional<CarModel> parseCarGeometry(const fs::IArchive& archive, std::string carName) {
    // partKey -> (masked chunk type -> archive entry index)
    std::map<std::string, std::map<std::uint32_t, size_t>> parts;
    std::map<std::string, std::vector<std::byte>> headers;    // partKey -> 0x134011 payload
    std::map<std::string, std::vector<std::byte>> texChunks;  // partKey -> 0x134012 payload
    for (size_t i = 0; i < archive.entries().size(); ++i) {
        const std::string& name = archive.entries()[i].name;
        size_t lastSlash = name.rfind('/');
        if (lastSlash != std::string::npos && name.compare(lastSlash + 1, 7, "t134011") == 0) {
            if (auto data = archive.read(i)) headers[name.substr(0, lastSlash)] = *data;
            continue;
        }
        if (lastSlash != std::string::npos && name.compare(lastSlash + 1, 7, "t134012") == 0) {
            if (auto data = archive.read(i)) texChunks[name.substr(0, lastSlash)] = *data;
            continue;
        }
        auto split = splitEntry(name);
        if (!split) continue;
        parts[split->first][split->second] = i;
    }
    if (parts.empty()) return std::nullopt;

    CarModel model;
    model.name = std::move(carName);
    model.boundsMin = {1e30f, 1e30f, 1e30f};
    model.boundsMax = {-1e30f, -1e30f, -1e30f};

    for (auto& [partKey, chunks] : parts) {
        auto b01It = chunks.find(0x134b01);
        auto b03It = chunks.find(0x134b03);
        if (b01It == chunks.end() || b03It == chunks.end()) continue;
        auto b01 = archive.read(b01It->second);
        auto b03 = archive.read(b03It->second);
        std::vector<std::byte> header;
        if (auto it = headers.find(partKey); it != headers.end()) header = it->second;
        if (!b01 || !b03) continue;
        auto parsed = parseSubmesh(*b01, *b03, header);
        if (!parsed) {
            ++model.skippedParts;
            continue;
        }
        GeometryPart& part = parsed->part;
        if (auto it = texChunks.find(partKey); it != texChunks.end())
            for (size_t o = 0; o + 4 <= it->second.size(); o += 4)
                part.textureHashes.push_back(readU32(it->second, o));
        if (part.name.empty()) part.name = partKey.substr(partKey.rfind('/') + 1);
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
        model.parts.push_back(std::move(part));
    }
    if (model.parts.empty()) return std::nullopt;
    core::logInfo(std::format("geometry {}: {} parts ({} skipped), {} verts, {} indices",
                              model.name, model.parts.size(), model.skippedParts,
                              model.totalVertices, model.totalIndices));
    return model;
}

}  // namespace nfsmw::assets
