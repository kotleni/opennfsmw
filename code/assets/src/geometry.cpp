// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/geometry.hpp>
#include <cctype>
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

// Vertex layouts are detected per submesh (see VertexLayout in parseSubmesh).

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

struct SplitEntry {
    std::string submeshKey;  // full parent path incl. t134100 segment
    std::string groupKey;    // parent path up to the t134010 segment
    std::uint32_t type = 0;  // masked chunk type of the last segment
};

// Splits "a/b/t134010_3/t134100_4/t134b01_3" into submesh/group keys + type.
std::optional<SplitEntry> splitEntry(const std::string& name) {
    size_t lastSlash = name.rfind('/');
    if (lastSlash == std::string::npos || name[lastSlash + 1] != 't') return std::nullopt;
    size_t underscore = name.find('_', lastSlash);
    if (underscore == std::string::npos) return std::nullopt;
    SplitEntry out;
    try {
        out.type = static_cast<std::uint32_t>(
            std::stoul(name.substr(lastSlash + 2, underscore - lastSlash - 2), nullptr, 16));
    } catch (...) {
        return std::nullopt;
    }
    std::string parent = name.substr(0, lastSlash);
    if (parent.find("/t134100_") == std::string::npos) return std::nullopt;
    size_t groupStart = parent.rfind("/t134010_");
    if (groupStart == std::string::npos) return std::nullopt;
    size_t groupEnd = parent.find('/', groupStart + 1);
    out.submeshKey = parent;
    out.groupKey = groupEnd == std::string::npos ? parent : parent.substr(0, groupEnd);
    return out;
}

std::string partNameFromHeader(const std::vector<std::byte>& data) {
    // Name is a NUL-terminated string near offset 160 (to end of chunk);
    // track headers may prefix it with binary fields, so take the printable
    // suffix ending at the final NUL.
    if (data.size() > 160) {
        size_t end = data.size();
        while (end > 160 && data[end - 1] == std::byte{0}) --end;
        std::string name;
        while (end > 160) {
            unsigned char c = static_cast<unsigned char>(data[end - 1]);
            if (c < 0x20 || c >= 0x7f) break;
            name.push_back(static_cast<char>(c));
            --end;
        }
        std::reverse(name.begin(), name.end());
        size_t first = 0;
        while (first < name.size() && !std::isalnum(static_cast<unsigned char>(name[first])) && name[first] != '_')
            ++first;
        if (name.size() - first >= 4) return name.substr(first);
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

struct VertexLayout {
    size_t stride;
    bool hasColor;
    bool hasUv;
};

// Car submeshes use 36-byte vertices; track submeshes vary (32/28/24 seen).
struct LayoutScore {
    float unit = 0;   // fraction of sampled unit-length normals
    float uv = 0;     // fraction of sampled finite UVs (track UVs tile past 1.0)
    float color = 0;  // fraction of sampled 0xFF-alpha color words
};

// Unit normals are mandatory (checked by caller); finite UVs break ties.
LayoutScore scoreLayout(const std::vector<std::byte>& b01, size_t start, size_t vertexCount,
                        const VertexLayout& layout) {
    // Full scan (not sampled): wrong layouts can pass sampled unit-normal
    // checks when a normal field exists elsewhere in the stream.
    LayoutScore s;
    size_t n = 0;
    for (size_t v = 0; v < vertexCount; ++v) {
        size_t o = start + v * layout.stride;
        float x = readF32(b01, o + 12), y = readF32(b01, o + 16), z = readF32(b01, o + 20);
        float len = std::sqrt(x * x + y * y + z * z);
        if (len > 0.7f && len < 1.4f) s.unit += 1.0f;
        if (layout.hasUv) {
            float u = readF32(b01, o + layout.stride - 8), vv = readF32(b01, o + layout.stride - 4);
            if (std::isfinite(u) && std::isfinite(vv)) s.uv += 1.0f;
        }
        if (layout.hasColor && (readU32(b01, o + 24) >> 24) == 0xff) s.color += 1.0f;
        ++n;
    }
    if (n == 0) return s;
    float inv = 1.0f / static_cast<float>(n);
    s.unit *= inv;
    s.uv *= inv;
    s.color *= inv;
    return s;
}

std::optional<core::Mat4> tryHeaderTransform(const std::vector<std::byte>& header011, size_t base);

// Column-major rigid transform from the 0x134011 header block (identity
// for car parts; placement for track props). Two header variants exist:
// matrix at +64 or +72 depending on the header layout word at +12.
// Nullopt when neither offset holds a plausible rigid transform.
std::optional<core::Mat4> headerTransform(const std::vector<std::byte>& header011) {
    // Header variant word at +12 selects the matrix offset: low byte 0x16
    // means the +64 layout (cars, track variant A); otherwise +72.
    if (header011.size() < 16) return std::nullopt;
    size_t base = (readU32(header011, 12) & 0xFFu) == 0x16u ? 64 : 72;
    return tryHeaderTransform(header011, base);
}

std::optional<core::Mat4> tryHeaderTransform(const std::vector<std::byte>& header011, size_t base) {
    if (header011.size() < base + 64) return std::nullopt;
    core::Mat4 m;
    for (int i = 0; i < 16; ++i) m.m[i] = readF32(header011, base + static_cast<size_t>(i) * 4);
    core::Vec3 col[3] = {
        {m.m[0], m.m[1], m.m[2]}, {m.m[4], m.m[5], m.m[6]}, {m.m[8], m.m[9], m.m[10]}};
    for (int i = 0; i < 3; ++i) {
        float len = col[i].length();
        if (!(len > 0.9f && len < 1.1f)) return std::nullopt;
        for (int j = i + 1; j < 3; ++j)
            if (std::abs(dot(col[i], col[j])) > 0.05f) return std::nullopt;
    }
    float det = dot(col[0], cross(col[1], col[2]));
    if (!(det > 0.9f && det < 1.1f)) return std::nullopt;
    if (std::abs(m.m[3]) > 0.01f || std::abs(m.m[7]) > 0.01f || std::abs(m.m[11]) > 0.01f ||
        std::abs(m.m[15] - 1.0f) > 0.01f)
        return std::nullopt;
    float tx = m.m[12], ty = m.m[13], tz = m.m[14];
    if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz)) return std::nullopt;
    if (std::abs(tx) > 10000.0f || std::abs(ty) > 10000.0f || std::abs(tz) > 10000.0f)
        return std::nullopt;
    core::Mat4 identity = core::Mat4::identity();
    for (int i = 0; i < 16; ++i)
        if (std::abs(m.m[i] - identity.m[i]) > 1e-6f) return m;
    return std::nullopt;  // identity: nothing to apply
}

struct ParsedSubmesh {
    GeometryPart part;
};

// Mean |dot(faceNormal, avg vertex normal)| over triangles; ~1 for
// coherent pairings, lower for mismatched vertex/index streams.
float normalCoherence(const GeometryPart& part) {
    double sum = 0.0;
    size_t triCount = part.indices.size() / 3;
    size_t counted = 0;
    for (size_t t = 0; t < triCount; ++t) {
        const core::Vec3& a = part.positions[part.indices[t * 3]];
        const core::Vec3& b = part.positions[part.indices[t * 3 + 1]];
        const core::Vec3& c = part.positions[part.indices[t * 3 + 2]];
        core::Vec3 face = cross(b - a, c - a);
        float len = face.length();
        if (len < 1e-9f) continue;
        core::Vec3 avg = (part.normals[part.indices[t * 3]] + part.normals[part.indices[t * 3 + 1]] +
                          part.normals[part.indices[t * 3 + 2]]) *
                         (1.0f / 3.0f);
        float alen = avg.length();
        if (alen < 1e-9f) continue;
        sum += std::abs(dot(face * (1.0f / len), avg * (1.0f / alen)));
        ++counted;
    }
    return counted > 0 ? static_cast<float>(sum / static_cast<double>(counted)) : 0.0f;
}

std::optional<ParsedSubmesh> parseSubmesh(const std::vector<std::byte>& b01,
                                          const std::vector<std::byte>& b03,
                                          const std::vector<std::byte>& header011,
                                          const std::vector<std::byte>* i900) {
    // Index data may carry an 8-byte 0x11 prefix; vertex data sits at the
    // end of b01 behind a variable 0x11 prefix. The prefix is chosen
    // deterministically: an all-0x11 first 8 bytes cannot be real indices
    // (they would form degenerate 4369-valued triangles), and trying 0
    // first would silently shift every triangle grouping by 4 indices
    // on large parts. Vertex stride varies by submesh (cars: 36) and is
    // scored against the same invariants.
    bool hasPrefix = b03.size() >= 8 && allOf(b03, 0, 8, std::byte{0x11});
    size_t candidates[2] = {hasPrefix ? size_t{8} : size_t{0}, hasPrefix ? size_t{0} : size_t{8}};
    // The 0x134900 header's last word is the authoritative index count;
    // derive the index header length from it when it is consistent.
    if (i900 && i900->size() >= 48) {
        std::uint32_t declared = readU32(*i900, i900->size() - 4);
        if (declared > 0 && static_cast<size_t>(declared) * 2 <= b03.size()) {
            size_t derived = b03.size() - static_cast<size_t>(declared) * 2;
            if (derived == 0 || derived == 8) candidates[0] = derived;
        }
    }
    const VertexLayout layouts[4] = {
        {36, true, true}, {32, false, true}, {28, true, false}, {24, false, false}};
    for (size_t header : candidates) {
        if (header > b03.size() || ((b03.size() - header) % 2) != 0) continue;
        if (header > 0 && !allOf(b03, 0, header, std::byte{0x11})) continue;
        size_t indexCount = (b03.size() - header) / 2;
        if (indexCount == 0) continue;
        std::uint32_t maxIndex = 0;
        for (size_t i = 0; i < indexCount; ++i)
            maxIndex = std::max(maxIndex, static_cast<std::uint32_t>(readU16(b03, header + i * 2)));
        size_t vertexCount = static_cast<size_t>(maxIndex) + 1;

        const VertexLayout* bestLayout = nullptr;
        size_t bestStart = 0;
        float bestScore = -1.0f;
        for (const VertexLayout& layout : layouts) {
            if (vertexCount * layout.stride > b01.size()) continue;
            size_t start = b01.size() - vertexCount * layout.stride;
            if (!allOf(b01, 0, start, std::byte{0x11})) continue;
            LayoutScore s = scoreLayout(b01, start, vertexCount, layout);
            if (s.unit < 0.999f) continue;  // every sampled normal must be unit
            float score = s.uv + s.color;
            if (score > bestScore) {
                bestScore = score;
                bestLayout = &layout;
                bestStart = start;
            }
        }
        if (!bestLayout) continue;

        ParsedSubmesh out;
        out.part.name = partNameFromHeader(header011);
        out.part.positions.reserve(vertexCount);
        out.part.normals.reserve(vertexCount);
        out.part.colors.reserve(vertexCount);
        out.part.uvs.reserve(vertexCount);
        for (size_t v = 0; v < vertexCount; ++v) {
            size_t o = bestStart + v * bestLayout->stride;
            out.part.positions.push_back(
                {readF32(b01, o), readF32(b01, o + 4), readF32(b01, o + 8)});
            out.part.normals.push_back(
                {readF32(b01, o + 12), readF32(b01, o + 16), readF32(b01, o + 20)});
            if (bestLayout->hasColor) {
                std::uint32_t color = readU32(b01, o + 24);
                out.part.colors.push_back({(color & 0xffu) / 255.0f,
                                           ((color >> 8) & 0xffu) / 255.0f,
                                           ((color >> 16) & 0xffu) / 255.0f});
            } else {
                out.part.colors.push_back({1.0f, 1.0f, 1.0f});
            }
            if (bestLayout->hasUv) {
                out.part.uvs.push_back({readF32(b01, o + bestLayout->stride - 8),
                                        readF32(b01, o + bestLayout->stride - 4)});
            } else {
                out.part.uvs.push_back({0.0f, 0.0f});
            }
        }
        out.part.indices.reserve(indexCount);
        for (size_t i = 0; i < indexCount; ++i)
            out.part.indices.push_back(readU16(b03, header + i * 2));

        // Header-declared local bounds (variant A at +32/+48, variant B
        // shifted +8 with a leading zero) must contain the parsed bounds.
        // Garbage layouts from packed formats fail this even when their
        // sampled normals look unit.
        if (header011.size() >= 72 && !out.part.positions.empty()) {
            core::Vec3 mn = out.part.positions.front(), mx = mn;
            for (const core::Vec3& p : out.part.positions) {
                mn.x = std::min(mn.x, p.x);
                mn.y = std::min(mn.y, p.y);
                mn.z = std::min(mn.z, p.z);
                mx.x = std::max(mx.x, p.x);
                mx.y = std::max(mx.y, p.y);
                mx.z = std::max(mx.z, p.z);
            }
            auto fits = [&](float hMinX, float hMinY, float hMinZ, float hMaxX, float hMaxY, float hMaxZ) {
                float tol = 0.5f;
                return mn.x >= hMinX - tol && mn.y >= hMinY - tol && mn.z >= hMinZ - tol &&
                       mx.x <= hMaxX + tol && mx.y <= hMaxY + tol && mx.z <= hMaxZ + tol;
            };
            bool variantA = fits(readF32(header011, 32), readF32(header011, 36), readF32(header011, 40),
                                 readF32(header011, 48), readF32(header011, 52), readF32(header011, 56));
            bool variantB = header011.size() >= 80 &&
                            fits(readF32(header011, 44), readF32(header011, 48), readF32(header011, 52),
                                 readF32(header011, 60), readF32(header011, 64), readF32(header011, 68));
            if (!variantA && !variantB) return std::nullopt;
        }

        // Vertex normals must agree with face normals (garbage layouts
        // that pass unit checks have essentially random normals).
        {
            double dotSum = 0.0;
            size_t triCount = out.part.indices.size() / 3;
            for (size_t t = 0; t < triCount; ++t) {
                const core::Vec3& a = out.part.positions[out.part.indices[t * 3]];
                const core::Vec3& b = out.part.positions[out.part.indices[t * 3 + 1]];
                const core::Vec3& c = out.part.positions[out.part.indices[t * 3 + 2]];
                core::Vec3 face = cross(b - a, c - a);
                float len = face.length();
                if (len < 1e-9f) continue;
                face = face * (1.0f / len);
                core::Vec3 avg = (out.part.normals[out.part.indices[t * 3]] +
                                  out.part.normals[out.part.indices[t * 3 + 1]] +
                                  out.part.normals[out.part.indices[t * 3 + 2]]) *
                                 (1.0f / 3.0f);
                float alen = avg.length();
                if (alen < 1e-9f) continue;
                dotSum += std::abs(dot(face, avg * (1.0f / alen)));
            }
            if (triCount > 0 && dotSum / static_cast<double>(triCount) < 0.65) return std::nullopt;
        }

        // Wrong-stream pairings (indices from one 0x134b01 stream applied
        // to another) connect distant vertices: reject when most local
        // triangles span >50 m (legit roads/cables stay mostly below).
        {
            size_t longTris = 0;
            size_t triCount = out.part.indices.size() / 3;
            auto dist2 = [](const core::Vec3& u, const core::Vec3& v) {
                float dx = u.x - v.x, dy = u.y - v.y, dz = u.z - v.z;
                return dx * dx + dy * dy + dz * dz;
            };
            for (size_t t = 0; t < triCount; ++t) {
                const core::Vec3& a = out.part.positions[out.part.indices[t * 3]];
                const core::Vec3& b = out.part.positions[out.part.indices[t * 3 + 1]];
                const core::Vec3& c = out.part.positions[out.part.indices[t * 3 + 2]];
                if (dist2(a, b) > 2500.0f || dist2(b, c) > 2500.0f || dist2(c, a) > 2500.0f) ++longTris;
            }
            if (triCount > 0 && longTris * 2 > triCount) return std::nullopt;
        }

        if (auto transform = headerTransform(header011); transform) {
            const core::Mat4& m = *transform;
            auto xform = [&m](const core::Vec3& p) {
                return core::Vec3{m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
                                  m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
                                  m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]};
            };
            for (core::Vec3& p : out.part.positions) p = xform(p);
            for (core::Vec3& n : out.part.normals) {
                n = xform(n) - xform(core::Vec3{});
                n = n.normalized();
            }
        }
        return out;
    }
    return std::nullopt;
}

}  // namespace

std::optional<GeometryModel> parseGeometry(const fs::IArchive& archive, std::string modelName) {
    // submeshKey -> (masked chunk type -> archive entry indices; some
    // submeshes carry two 0x134b01 streams sharing one index buffer)
    std::map<std::string, std::map<std::uint32_t, std::vector<size_t>>> parts;
    std::map<std::string, std::string> submeshGroup;          // submeshKey -> groupKey
    std::map<std::string, std::vector<std::byte>> headers;    // groupKey -> 0x134011 payload
    std::map<std::string, std::vector<std::byte>> texChunks;  // groupKey -> 0x134012 payload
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
        parts[split->submeshKey][split->type].push_back(i);
        submeshGroup[split->submeshKey] = split->groupKey;
    }
    if (parts.empty()) return std::nullopt;

    GeometryModel model;
    model.name = std::move(modelName);
    model.boundsMin = {1e30f, 1e30f, 1e30f};
    model.boundsMax = {-1e30f, -1e30f, -1e30f};

    for (auto& [partKey, chunks] : parts) {
        const std::string& groupKey = submeshGroup[partKey];
        // Vertex-declaration gate: the 0x134900 flags word (after skipping
        // 0x11 prefix words and the 0x12 stride field) selects the vertex
        // layout. Only classes validated against geometry coherence are
        // accepted; packed-track formats are skipped pending decode.
        {
            auto fit = chunks.find(0x134900);
            std::optional<std::vector<std::byte>> i900;
            if (fit != chunks.end() && !fit->second.empty()) i900 = archive.read(fit->second.front());
            bool known = false;
            if (i900 && i900->size() >= 16) {
                size_t words = i900->size() / 4;
                size_t at = 0;
                while (at < words && readU32(*i900, at * 4) == 0x11111111u) ++at;
                if (at + 3 < words && readU32(*i900, (at + 2) * 4) == 0x12u) {
                    std::uint32_t flags = readU32(*i900, (at + 3) * 4);
                    // Only the standard 36-byte float layout is decoded:
                    // car-family declarations (low byte 0x80) and track
                    // 0x4000. Packed layouts (other flags, or no readable
                    // i900 declaration) are skipped.
                    known = (flags & 0xFFu) == 0x80u || flags == 0x4000u;
                }
            }
            if (!known) {
                ++model.skippedParts;
                continue;
            }
        }
        auto b01It = chunks.find(0x134b01);
        auto b03It = chunks.find(0x134b03);
        if (b01It == chunks.end() || b03It == chunks.end()) continue;
        std::vector<std::byte> header;
        if (auto it = headers.find(groupKey); it != headers.end()) header = it->second;
        std::vector<std::byte> i900data;
        const std::vector<std::byte>* i900ptr = nullptr;
        if (auto it = chunks.find(0x134900); it != chunks.end() && !it->second.empty()) {
            if (auto data = archive.read(it->second.front())) {
                i900data = std::move(*data);
                i900ptr = &i900data;
            }
        }
        // Try each vertex stream against the index buffer(s) and keep
        // the pairing with the best normal coherence: wrong pairings
        // (e.g. LOD/shadow stream with another stream's indices) can
        // pass hard gates yet produce spike triangles.
        std::optional<ParsedSubmesh> parsed;
        float bestCoherence = -1.0f;
        for (size_t b01Idx : b01It->second) {
            auto b01 = archive.read(b01Idx);
            if (!b01) continue;
            for (size_t b03Idx : b03It->second) {
                auto b03 = archive.read(b03Idx);
                if (!b03) continue;
                auto cand = parseSubmesh(*b01, *b03, header, i900ptr);
                if (!cand) continue;
                float coherence = normalCoherence(cand->part);
                if (coherence > bestCoherence) {
                    bestCoherence = coherence;
                    parsed = std::move(cand);
                }
            }
        }
        if (!parsed) {
            ++model.skippedParts;
            continue;
        }
        bool sane = true;
        for (const core::Vec3& p : parsed->part.positions) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
                std::abs(p.x) > 100000.0f || std::abs(p.y) > 100000.0f ||
                std::abs(p.z) > 100000.0f) {
                sane = false;
                break;
            }
        }
        if (!sane) {
            ++model.skippedParts;
            continue;
        }
        GeometryPart& part = parsed->part;
        if (auto it = texChunks.find(groupKey); it != texChunks.end())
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

std::optional<GeometryModel> parseCarGeometry(const fs::IArchive& archive, std::string carName) {
    return parseGeometry(archive, std::move(carName));
}

}  // namespace nfsmw::assets
