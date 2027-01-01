// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/frontend.hpp>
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
    return static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(p[0]) |
        (static_cast<std::uint16_t>(static_cast<std::uint8_t>(p[1])) << 8));
}

struct Vault {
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

struct ExportRec {
    std::uint32_t type = 0;
    const std::byte* record = nullptr;
    std::uint32_t recordOff = 0;
};

// Single-vault VPAK (vault 0 at +16), lite version of the pack parser in
// frontend_vehicles.cpp: bin/vlt spans, ExpN exports, PtrN fixups.
bool parseVault(std::span<const std::byte> data, Vault& vault, std::vector<ExportRec>& exports) {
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
        exports.push_back({rd32(e + 4), base + offset, offset});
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

std::string binString(const Vault& vault, std::uint32_t off) {
    if (off >= vault.bin.size()) return {};
    const char* start = reinterpret_cast<const char*>(vault.bin.data() + off);
    size_t len = 0;
    while (off + len < vault.bin.size() && start[len] != '\0') ++len;
    return std::string(start, len);
}

struct Collection {
    std::uint32_t key = 0;
    std::uint32_t classKey = 0;
    std::uint32_t parent = 0;
    std::uint32_t layoutBin = 0;
};

// Text values held in one collection layout: the dep-1 (bin-to-bin)
// pointer slots inside [layoutBin, bound), in slot order. A null slot
// resolves to the empty string.
std::vector<std::string> layoutTexts(const Vault& vault, std::uint32_t layoutBin,
                                     std::uint32_t bound) {
    std::vector<std::pair<std::uint32_t, std::string>> slots;
    for (const auto& [slot, dest] : vault.fixups[1])
        if (slot >= layoutBin && slot < bound) slots.push_back({slot, binString(vault, dest)});
    for (std::uint32_t slot : vault.nullSlots[1])
        if (slot >= layoutBin && slot < bound) slots.push_back({slot, {}});
    std::sort(slots.begin(), slots.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> out;
    for (auto& [slot, text] : slots) {
        (void)slot;
        out.push_back(std::move(text));
        if (out.size() >= 4) break;  // Artist, SongName, Song (album), Defplay
    }
    return out;
}

// Fallback: scan the NUL-separated string pool after the field-name
// anchor, grouping tokens by their Defplay marker (IG/FE/AL). Misses
// albums that reuse an earlier string (no pool token of their own).
std::vector<MusicTrack> scanStringBlob(std::span<const std::byte> data) {
    static constexpr char kAnchor[] = "Artist1\0SongName1\0Song1\0Defplay1\0";
    constexpr size_t kAnchorLen = sizeof(kAnchor) - 1;
    size_t pos = 0;
    bool found = false;
    for (size_t i = 0; i + kAnchorLen <= data.size(); ++i) {
        if (std::memcmp(data.data() + i, kAnchor, kAnchorLen) == 0) {
            pos = i + kAnchorLen;
            found = true;
            break;
        }
    }
    if (!found) return {};
    std::vector<MusicTrack> out;
    std::vector<std::string> pending;
    while (pos < data.size()) {
        size_t end = pos;
        while (end < data.size() && data[end] != std::byte{0}) ++end;
        if (end == pos || end - pos > 80) break;
        std::string token;
        bool printable = true;
        for (size_t i = pos; i < end; ++i) {
            auto c = static_cast<unsigned char>(data[i]);
            if (c < 32 || c > 126) printable = false;
            token.push_back(static_cast<char>(c));
        }
        if (!printable) break;
        pos = end + 1;
        if (token == "IG" || token == "FE" || token == "AL") {
            if (pending.size() >= 2)
                out.push_back({pending[1], pending[0], pending.size() > 2 ? pending[2] : ""});
            pending.clear();
        } else {
            pending.push_back(std::move(token));
        }
    }
    return out;
}

}  // namespace

std::vector<MusicTrack> loadMusicTracks(std::span<const std::byte> vpakData) {
    Vault vault;
    std::vector<ExportRec> exports;
    if (!parseVault(vpakData, vault, exports)) return scanStringBlob(vpakData);

    constexpr std::uint32_t kCollectionType = 0x8E112EB7u;
    std::vector<Collection> collections;
    for (const auto& e : exports) {
        if (e.type != kCollectionType) continue;
        Collection coll;
        coll.key = rd32(e.record);
        coll.classKey = rd32(e.record + 4);
        coll.parent = rd32(e.record + 8);
        coll.layoutBin = vault.pointerValue(0, e.recordOff + 28, rd32(e.record + 28));
        if (coll.layoutBin != 0 && coll.layoutBin < vault.bin.size()) collections.push_back(coll);
    }
    std::vector<std::uint32_t> layouts;
    for (const auto& c : collections) layouts.push_back(c.layoutBin);
    std::sort(layouts.begin(), layouts.end());
    layouts.erase(std::unique(layouts.begin(), layouts.end()), layouts.end());
    auto boundFor = [&](std::uint32_t layoutBin) {
        auto it = std::upper_bound(layouts.begin(), layouts.end(), layoutBin);
        return it == layouts.end() ? static_cast<std::uint32_t>(vault.bin.size()) : *it;
    };

    // Root collection: its layout slots carry the field names.
    const Collection* root = nullptr;
    for (const auto& c : collections) {
        auto texts = layoutTexts(vault, c.layoutBin, boundFor(c.layoutBin));
        if (texts.size() >= 4 && texts[0] == "Artist1" && texts[1] == "SongName1" &&
            texts[2] == "Song1" && texts[3] == "Defplay1") {
            root = &c;
            break;
        }
    }
    if (!root) return scanStringBlob(vpakData);

    std::vector<const Collection*> tracks;
    for (const auto& c : collections)
        if (c.classKey == root->classKey && c.parent == root->key && c.key != root->key)
            tracks.push_back(&c);
    std::sort(tracks.begin(), tracks.end(),
              [](const Collection* a, const Collection* b) { return a->layoutBin < b->layoutBin; });

    std::vector<MusicTrack> out;
    for (const Collection* c : tracks) {
        auto texts = layoutTexts(vault, c->layoutBin, boundFor(c->layoutBin));
        if (texts.size() < 2) continue;
        out.push_back({texts[1], texts[0], texts.size() > 2 ? texts[2] : ""});
    }
    return out.empty() ? scanStringBlob(vpakData) : out;
}

}  // namespace nfsmw::assets
