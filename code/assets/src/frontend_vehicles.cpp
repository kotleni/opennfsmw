// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/frontend.hpp>
#include <assets/vpak.hpp>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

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

struct PackVault {
    std::span<const std::byte> bin;
    std::span<const std::byte> vlt;
    std::unordered_map<std::uint32_t, std::uint32_t> fixups[2];
    std::unordered_set<std::uint32_t> nullSlots[2];

    std::uint32_t pointerValue(int dep, std::uint32_t slot, std::uint32_t raw) const {
        if (auto it = fixups[dep].find(slot); it != fixups[dep].end()) return it->second;
        if (nullSlots[dep].count(slot)) return 0;
        return raw;
    }
};

struct PackExport {
    std::uint32_t id = 0;
    std::uint32_t type = 0;
    const std::byte* record = nullptr;
    std::uint32_t recordOff = 0;
};

bool parsePack(std::span<const std::byte> data, PackVault& vault,
               std::vector<PackExport>& exports) {
    if (data.size() < 36 || std::memcmp(data.data(), "VPAK", 4) != 0) return false;
    const std::byte* meta = data.data() + 16;
    std::uint32_t binSize = rd32(meta + 4), vltSize = rd32(meta + 8);
    std::uint32_t binOff = rd32(meta + 12), vltOff = rd32(meta + 16);
    if (binOff + binSize > data.size() || vltOff + vltSize > data.size()) return false;
    vault.bin = data.subspan(binOff, binSize);
    vault.vlt = data.subspan(vltOff, vltSize);
    const std::byte* base = vault.vlt.data();
    size_t size = vault.vlt.size();
    const std::byte* expn = nullptr;
    size_t expnSize = 0;
    const std::byte* ptrn = nullptr;
    size_t ptrnSize = 0;
    for (size_t pos = 0; pos + 8 <= size;) {
        const std::byte* hdr = base + pos;
        std::uint32_t chunkSize = rd32(hdr + 4);
        if (chunkSize < 8 || pos + chunkSize > size) return false;
        if (std::memcmp(hdr, "NpxE", 4) == 0) {
            expn = hdr + 8;
            expnSize = chunkSize - 8;
        } else if (std::memcmp(hdr, "NrtP", 4) == 0) {
            ptrn = hdr + 8;
            ptrnSize = chunkSize - 8;
        }
        pos += chunkSize;
    }
    if (!expn || !ptrn || expnSize < 4) return false;
    std::uint32_t count = rd32(expn);
    if (4 + static_cast<size_t>(count) * 20 > expnSize) return false;
    exports.clear();
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::byte* e = expn + 4 + static_cast<size_t>(i) * 20;
        std::uint32_t offset = rd32(e + 16);
        if (offset >= size) continue;
        exports.push_back({rd32(e), rd32(e + 4), base + offset, offset});
    }
    int dep = 1;
    for (size_t o = 0; o + 12 <= ptrnSize;) {
        const std::byte* r = ptrn + o;
        std::uint32_t off = rd32(r);
        std::uint16_t kind = rd16(r + 4);
        std::uint16_t index = rd16(r + 6);
        std::uint32_t dest = rd32(r + 8);
        if (kind == 0) break;
        if (kind == 2)
            dep = index;
        else if (kind == 3 && dep >= 0 && dep < 2)
            vault.fixups[dep][off] = dest;
        else if (kind == 1 && dep >= 0 && dep < 2)
            vault.nullSlots[dep].insert(off);
        o += 12;
    }
    return true;
}

struct FieldDefLite {
    std::uint32_t type = 0;
    std::uint16_t offset = 0;
    std::uint16_t size = 0;
    std::uint8_t flags = 0;
};

struct CollLite {
    std::uint32_t key = 0;
    std::uint32_t parent = 0;
    std::uint32_t layoutBin = 0;  // 0 = null layout
};

std::string binString(const PackVault& vault, std::uint32_t off) {
    if (off >= vault.bin.size()) return {};
    const char* start = reinterpret_cast<const char*>(vault.bin.data() + off);
    size_t len = 0;
    while (off + len < vault.bin.size() && start[len] != '\0') ++len;
    return std::string(start, len);
}

}  // namespace

std::vector<FrontendVehicle> loadFrontendVehicles(const fs::IFileSystem& fileSystem) {
    std::vector<FrontendVehicle> out;
    auto attrBytes = fileSystem.read("GLOBAL/attributes.bin");
    auto feBytes = fileSystem.read("GLOBAL/FE_ATTRIB.bin");
    if (!attrBytes || !feBytes) return out;
    PackVault attrVault, feVault;
    std::vector<PackExport> attrExports, feExports;
    if (!parsePack(*attrBytes, attrVault, attrExports) || !parsePack(*feBytes, feVault, feExports))
        return out;

    constexpr std::uint32_t kClassType = 0x5E970CBCu;
    constexpr std::uint32_t kCollectionType = 0x8E112EB7u;
    std::unordered_map<std::uint32_t, FieldDefLite> frontendFields;
    std::uint32_t frontendClass = vltHash("frontend");
    for (const auto& e : attrExports) {
        if (e.type != kClassType || rd32(e.record) != frontendClass) continue;
        std::uint32_t numDefs = rd32(e.record + 8);
        std::uint32_t defsBin = attrVault.pointerValue(0, e.recordOff + 12, rd32(e.record + 12));
        for (std::uint32_t i = 0; i < numDefs; ++i) {
            const std::byte* f = attrVault.bin.data() + defsBin + static_cast<size_t>(i) * 16;
            if (f + 16 > attrVault.bin.data() + attrVault.bin.size()) break;
            FieldDefLite fd;
            fd.type = rd32(f + 4);
            fd.offset = rd16(f + 8);
            fd.size = rd16(f + 10);
            fd.flags = static_cast<std::uint8_t>(f[14]);
            frontendFields[rd32(f)] = fd;
        }
        break;
    }
    if (frontendFields.empty()) return out;

    std::unordered_map<std::uint32_t, CollLite> colls;
    for (const auto& e : feExports) {
        if (e.type != kCollectionType) continue;
        CollLite c;
        c.key = rd32(e.record);
        c.parent = rd32(e.record + 8);
        c.layoutBin = feVault.pointerValue(0, e.recordOff + 28, rd32(e.record + 28));
        colls[c.key] = c;
    }
    auto fieldAt = [&](const CollLite& c, std::uint32_t fieldHash) -> const FieldDefLite* {
        auto it = frontendFields.find(fieldHash);
        return it == frontendFields.end() ? nullptr : &it->second;
    };
    auto readText = [&](const CollLite& c, std::uint32_t fieldHash) -> std::string {
        const FieldDefLite* fd = fieldAt(c, fieldHash);
        if (!fd || (fd->flags & 0x02) == 0 || c.layoutBin == 0) return {};
        size_t off = static_cast<size_t>(c.layoutBin) + fd->offset;
        if (off + 4 > feVault.bin.size()) return {};
        std::uint32_t dest = feVault.pointerValue(1, static_cast<std::uint32_t>(off),
                                                  rd32(feVault.bin.data() + off));
        return binString(feVault, dest);
    };
    auto readInt = [&](const CollLite& c, std::uint32_t fieldHash) -> std::int32_t {
        const FieldDefLite* fd = fieldAt(c, fieldHash);
        if (!fd || (fd->flags & 0x02) == 0 || c.layoutBin == 0) return 0;
        size_t off = static_cast<size_t>(c.layoutBin) + fd->offset;
        if (off + 4 > feVault.bin.size()) return 0;
        return static_cast<std::int32_t>(rd32(feVault.bin.data() + off));
    };
    std::uint32_t nameField = vltHash("CollectionName");
    std::uint32_t costField = vltHash("Cost");
    std::unordered_map<std::uint32_t, std::string> names;
    for (const auto& [key, c] : colls) names[key] = readText(c, nameField);
    for (const auto& [key, c] : colls) {
        if (c.parent == 0) continue;
        auto mit = colls.find(c.parent);  // manufacturer
        if (mit == colls.end()) continue;
        auto rit = colls.find(mit->second.parent);  // region
        if (rit == colls.end()) continue;
        auto rootIt = colls.find(rit->second.parent);  // vehicles root
        if (rootIt == colls.end() || rootIt->second.parent != 0 ||
            names[rootIt->first] != "vehicles")
            continue;
        FrontendVehicle v;
        v.name = names[key];
        v.manufacturer = names[c.parent];
        v.region = names[rit->first];
        v.cost = readInt(c, costField);
        if (!v.name.empty()) out.push_back(std::move(v));
    }
    std::sort(out.begin(), out.end(),
              [](const FrontendVehicle& a, const FrontendVehicle& b) { return a.name < b.name; });
    return out;
}

}  // namespace nfsmw::assets
