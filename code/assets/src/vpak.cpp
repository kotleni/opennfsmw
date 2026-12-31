// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/vpak.hpp>
#include <cstring>
#include <map>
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

float rdf(const std::byte* p) {
    std::uint32_t bits = rd32(p);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

struct FieldDef {
    std::uint32_t key = 0;
    std::uint32_t type = 0;
    std::uint16_t offset = 0;
    std::uint16_t size = 0;
    std::uint16_t maxCount = 0;
    std::uint8_t flags = 0;
};

struct ClassDef {
    std::uint32_t layoutSize = 0;
    std::map<std::uint32_t, FieldDef> fields;
};

struct Collection {
    std::uint32_t classKey = 0;
    std::uint32_t key = 0;
    std::uint32_t parentKey = 0;
    const std::byte* layout = nullptr;
    struct Entry {
        std::uint32_t key = 0;
        std::uint32_t resolvedData = 0;  // after fixups (bin dest or raw value)
        std::uint32_t rawData = 0;
        std::uint16_t typeIndex = 0;
        std::uint8_t nodeFlags = 0;
    };
    std::vector<Entry> entries;
};

struct Vault {
    std::span<const std::byte> bin;
    std::span<const std::byte> vlt;
    std::unordered_map<std::uint32_t, std::uint32_t> fixups[2];
    std::unordered_set<std::uint32_t> nullSlots[2];

    std::uint32_t pointerValue(int dep, std::uint32_t slotOffset, std::uint32_t raw) const {
        if (auto it = fixups[dep].find(slotOffset); it != fixups[dep].end()) return it->second;
        if (nullSlots[dep].count(slotOffset)) return 0;
        return raw;
    }
};

struct ExportRec {
    std::uint32_t id = 0;
    std::uint32_t type = 0;
    const std::byte* record = nullptr;
    std::uint32_t recordVltOffset = 0;
};

bool chunkIs(const std::byte* p, const char* fourcc) { return std::memcmp(p, fourcc, 4) == 0; }

bool parseVaultChunks(Vault& vault, std::vector<ExportRec>& exports) {
    const std::byte* base = vault.vlt.data();
    size_t size = vault.vlt.size();
    std::optional<std::pair<const std::byte*, size_t>> expn;
    std::optional<std::pair<const std::byte*, size_t>> ptrn;
    for (size_t pos = 0; pos + 8 <= size;) {
        const std::byte* hdr = base + pos;
        std::uint32_t chunkSize = rd32(hdr + 4);
        if (chunkSize < 8 || pos + chunkSize > size) return false;
        const std::byte* payload = hdr + 8;
        size_t payloadSize = chunkSize - 8;
        if (chunkIs(hdr, "NpxE")) {
            expn = std::pair{payload, payloadSize};
        } else if (chunkIs(hdr, "NrtP")) {
            ptrn = std::pair{payload, payloadSize};
        }
        pos += chunkSize;
    }
    if (!expn || !ptrn || expn->second < 4) return false;
    std::uint32_t count = rd32(expn->first);
    if (4 + static_cast<size_t>(count) * 20 > expn->second) return false;
    exports.clear();
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::byte* e = expn->first + 4 + static_cast<size_t>(i) * 20;
        std::uint32_t offset = rd32(e + 16);
        // ExpN offset is vlt-blob-relative (verified: first record at 72
        // lands exactly at DatN payload start), not DatN-payload-relative.
        if (offset >= size) continue;
        ExportRec rec;
        rec.id = rd32(e);
        rec.type = rd32(e + 4);
        rec.record = base + offset;
        rec.recordVltOffset = offset;
        exports.push_back(rec);
    }
    int currentDep = 1;
    for (size_t o = 0; o + 12 <= ptrn->second;) {
        const std::byte* r = ptrn->first + o;
        std::uint32_t fixupOffset = rd32(r);
        std::uint16_t kind = rd16(r + 4);
        std::uint16_t index = rd16(r + 6);
        std::uint32_t dest = rd32(r + 8);
        if (kind == 0) break;
        if (kind == 2)
            currentDep = index;
        else if (kind == 3 && currentDep >= 0 && currentDep < 2)
            vault.fixups[currentDep][fixupOffset] = dest;
        else if (kind == 1 && currentDep >= 0 && currentDep < 2)
            vault.nullSlots[currentDep].insert(fixupOffset);
        o += 12;
    }
    return true;
}

struct VpakDb {
    Vault vault;
    std::unordered_map<std::uint32_t, std::string> typeNames;
    std::unordered_map<std::uint32_t, ClassDef> classes;
    std::unordered_map<std::uint64_t, Collection> collections;
};

std::uint64_t collId(std::uint32_t classKey, std::uint32_t key) {
    return (static_cast<std::uint64_t>(classKey) << 32) | key;
}

const Collection* findCollection(const VpakDb& db, std::uint32_t classKey, std::uint32_t key) {
    auto it = db.collections.find(collId(classKey, key));
    return it == db.collections.end() ? nullptr : &it->second;
}

std::string readBinString(const Vault& vault, std::uint32_t binOffset) {
    if (binOffset >= vault.bin.size()) return {};
    const char* start = reinterpret_cast<const char*>(vault.bin.data() + binOffset);
    size_t remaining = vault.bin.size() - binOffset;
    size_t len = 0;
    while (len < remaining && start[len] != '\0') ++len;
    return std::string(start, len);
}

struct RawValue {
    std::vector<std::byte> bytes;
    std::uint32_t count = 0;
};

bool isTextType(const VpakDb& db, std::uint32_t typeHash) {
    auto it = db.typeNames.find(typeHash);
    return it != db.typeNames.end() && it->second == "EA::Reflection::Text";
}

// Reads one field's raw item bytes following storage rules. Text fields
// return the resolved string-offset word instead of string bytes.
std::optional<RawValue> readFieldRaw(const VpakDb& db, const Collection& coll, const FieldDef& def,
                                     int depth);

std::optional<RawValue> readFieldRaw(const VpakDb& db, const Collection& coll, const FieldDef& def,
                                     int depth) {
    const Vault& vault = db.vault;
    const std::byte* binBase = vault.bin.data();
    const std::byte* binEnd = binBase + vault.bin.size();
    bool text = isTextType(db, def.type);
    auto packWord = [](std::uint32_t v) {
        RawValue out;
        out.bytes = {static_cast<std::byte>(v & 0xFF), static_cast<std::byte>((v >> 8) & 0xFF),
                     static_cast<std::byte>((v >> 16) & 0xFF),
                     static_cast<std::byte>((v >> 24) & 0xFF)};
        out.count = 1;
        return out;
    };
    auto fromArrayHeader = [&](const std::byte* hdr) -> std::optional<RawValue> {
        if (hdr + 8 > binEnd) return std::nullopt;
        std::uint16_t count = rd16(hdr + 2);
        std::uint16_t aflags = rd16(hdr + 6);
        const std::byte* items = hdr + ((aflags & 0x8000) != 0 ? 16 : 8);
        size_t need = static_cast<size_t>(count) * def.size;
        if (items + need > binEnd) return std::nullopt;
        RawValue out;
        out.bytes.assign(items, items + need);
        out.count = count;
        return out;
    };
    if ((def.flags & 0x02) != 0) {
        if (!coll.layout) return std::nullopt;
        const std::byte* src = coll.layout + def.offset;
        if (src < binBase || src > binEnd) return std::nullopt;
        if (text) {
            std::uint32_t slot = static_cast<std::uint32_t>(src - binBase);
            return packWord(vault.pointerValue(1, slot, rd32(src)));
        }
        if ((def.flags & 0x01) != 0) return fromArrayHeader(src);
        if (src + def.size > binEnd) return std::nullopt;
        RawValue out;
        out.bytes.assign(src, src + def.size);
        out.count = 1;
        return out;
    }
    for (const auto& e : coll.entries) {
        if (e.key != def.key) continue;
        if (e.nodeFlags == 0x20 && !text) {
            RawValue out;
            out.bytes.resize(def.size);
            std::memcpy(out.bytes.data(), &e.rawData, std::min<size_t>(def.size, 4));
            out.count = 1;
            return out;
        }
        std::uint32_t dest = e.resolvedData;
        if (dest == 0) return std::nullopt;
        if (text) return packWord(dest);
        if ((def.flags & 0x01) != 0) {
            if (dest >= vault.bin.size()) return std::nullopt;
            return fromArrayHeader(binBase + dest);
        }
        if (dest + def.size > vault.bin.size()) return std::nullopt;
        RawValue out;
        out.bytes.assign(binBase + dest, binBase + dest + def.size);
        out.count = 1;
        return out;
    }
    if (depth < 16 && coll.parentKey != 0) {
        if (const Collection* parent = findCollection(db, coll.classKey, coll.parentKey))
            return readFieldRaw(db, *parent, def, depth + 1);
    }
    return std::nullopt;
}

struct FieldValues {
    std::vector<float> numbers;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> refs;
    std::string text;
};

std::optional<FieldValues> readField(const VpakDb& db, const Collection& coll,
                                     const ClassDef& classDef, std::uint32_t fieldKey) {
    auto defIt = classDef.fields.find(fieldKey);
    if (defIt == classDef.fields.end()) return std::nullopt;
    const FieldDef& def = defIt->second;
    auto raw = readFieldRaw(db, coll, def, 0);
    if (!raw) return std::nullopt;
    FieldValues out;
    std::string typeName;
    if (auto it = db.typeNames.find(def.type); it != db.typeNames.end()) typeName = it->second;
    if (typeName == "Attrib::RefSpec") {
        for (std::uint32_t i = 0; i < raw->count; ++i) {
            const std::byte* p = raw->bytes.data() + static_cast<size_t>(i) * def.size;
            if (def.size >= 8) out.refs.push_back({rd32(p), rd32(p + 4)});
        }
        return out;
    }
    if (typeName == "EA::Reflection::Text") {
        std::uint32_t dest = raw->bytes.size() >= 4 ? rd32(raw->bytes.data()) : 0;
        out.text = readBinString(db.vault, dest);
        return out;
    }
    bool pairOfFloats = typeName.find("Vector2") != std::string::npos ||
                        typeName.find("AxlePair") != std::string::npos;
    for (std::uint32_t i = 0; i < raw->count; ++i) {
        const std::byte* item = raw->bytes.data() + static_cast<size_t>(i) * def.size;
        if (def.size == 8 && !pairOfFloats) {
            double d;
            std::memcpy(&d, item, 8);
            out.numbers.push_back(static_cast<float>(d));
        } else if (def.size >= 4 && (def.size % 4) == 0) {
            for (std::uint32_t w = 0; w < def.size / 4; ++w)
                out.numbers.push_back(rdf(item + w * 4));
        } else if (def.size == 2) {
            out.numbers.push_back(static_cast<float>(static_cast<std::int16_t>(rd16(item))));
        } else if (def.size == 1) {
            out.numbers.push_back(static_cast<float>(static_cast<std::int8_t>(item[0])));
        } else {
            for (std::uint32_t w = 0; w + 4 <= def.size; w += 4)
                out.numbers.push_back(rdf(item + w));
        }
    }
    return out;
}

std::optional<VpakDb> loadVpak(std::span<const std::byte> data) {
    if (data.size() < 16 || std::memcmp(data.data(), "VPAK", 4) != 0) return std::nullopt;
    std::uint32_t numEntries = rd32(data.data() + 4);
    std::uint32_t stringOff = rd32(data.data() + 8);
    if (numEntries == 0 || stringOff >= data.size()) return std::nullopt;
    VpakDb db;
    Vault& vault = db.vault;
    const std::byte* meta = data.data() + 16;
    std::uint32_t binSize = rd32(meta + 4);
    std::uint32_t vltSize = rd32(meta + 8);
    std::uint32_t binOff = rd32(meta + 12);
    std::uint32_t vltOff = rd32(meta + 16);
    if (binOff + binSize > data.size() || vltOff + vltSize > data.size()) return std::nullopt;
    vault.bin = data.subspan(binOff, binSize);
    vault.vlt = data.subspan(vltOff, vltSize);
    std::vector<ExportRec> exports;
    if (!parseVaultChunks(vault, exports)) return std::nullopt;

    constexpr std::uint32_t kDatabaseType = 0xCBBC628Fu;
    constexpr std::uint32_t kClassType = 0x5E970CBCu;
    constexpr std::uint32_t kCollectionType = 0x8E112EB7u;

    for (const auto& rec : exports) {
        if (rec.type != kDatabaseType) continue;
        std::uint32_t numTypes = rd32(rec.record + 8);
        std::uint32_t slot = rec.recordVltOffset + 12;
        std::uint32_t namesBin = vault.pointerValue(0, slot, rd32(rec.record + 12));
        size_t pos = namesBin;
        for (std::uint32_t i = 0; i < numTypes && pos < vault.bin.size(); ++i) {
            std::string name = readBinString(vault, static_cast<std::uint32_t>(pos));
            if (name.empty()) break;
            db.typeNames[vltHash(name)] = name;
            pos += name.size() + 1;
        }
        break;
    }
    for (const auto& rec : exports) {
        if (rec.type != kClassType) continue;
        ClassDef def;
        def.layoutSize = rd32(rec.record + 16);
        std::uint32_t numDefs = rd32(rec.record + 8);
        std::uint32_t slot = rec.recordVltOffset + 12;
        std::uint32_t defsBin = vault.pointerValue(0, slot, rd32(rec.record + 12));
        for (std::uint32_t i = 0; i < numDefs; ++i) {
            const std::byte* f = vault.bin.data() + defsBin + static_cast<size_t>(i) * 16;
            if (f + 16 > vault.bin.data() + vault.bin.size()) break;
            FieldDef fd;
            fd.key = rd32(f);
            fd.type = rd32(f + 4);
            fd.offset = rd16(f + 8);
            fd.size = rd16(f + 10);
            fd.maxCount = rd16(f + 12);
            fd.flags = static_cast<std::uint8_t>(f[14]);
            def.fields[fd.key] = fd;
        }
        db.classes[rd32(rec.record)] = std::move(def);
    }
    for (const auto& rec : exports) {
        if (rec.type != kCollectionType) continue;
        Collection coll;
        coll.key = rd32(rec.record);
        coll.classKey = rd32(rec.record + 4);
        coll.parentKey = rd32(rec.record + 8);
        std::uint32_t numEntries = rd32(rec.record + 20);
        std::uint32_t numTypes = rd32(rec.record + 24);
        std::uint32_t layoutSlot = rec.recordVltOffset + 28;
        std::uint32_t layoutDest = vault.pointerValue(0, layoutSlot, rd32(rec.record + 28));
        if (layoutDest != 0 && layoutDest < vault.bin.size())
            coll.layout = vault.bin.data() + layoutDest;
        const std::byte* entriesBase = rec.record + 32 + static_cast<size_t>(numTypes) * 4;
        for (std::uint32_t i = 0; i < numEntries; ++i) {
            const std::byte* e = entriesBase + static_cast<size_t>(i) * 12;
            if (e + 12 > vault.vlt.data() + vault.vlt.size()) break;
            Collection::Entry entry;
            entry.key = rd32(e);
            entry.rawData = rd32(e + 4);
            entry.typeIndex = rd16(e + 8);
            entry.nodeFlags = static_cast<std::uint8_t>(e[10]);
            std::uint32_t slot = static_cast<std::uint32_t>(e + 4 - vault.vlt.data());
            entry.resolvedData = vault.pointerValue(0, slot, entry.rawData);
            coll.entries.push_back(entry);
        }
        db.collections[collId(coll.classKey, coll.key)] = std::move(coll);
    }
    return db;
}

std::optional<float> readFloatField(const VpakDb& db, const Collection& coll,
                                    std::uint32_t fieldKey) {
    auto classIt = db.classes.find(coll.classKey);
    if (classIt == db.classes.end()) return std::nullopt;
    auto v = readField(db, coll, classIt->second, fieldKey);
    if (!v || v->numbers.empty()) return std::nullopt;
    return v->numbers[0];
}

std::optional<std::vector<float>> readFloatArrayField(const VpakDb& db, const Collection& coll,
                                                      std::uint32_t fieldKey) {
    auto classIt = db.classes.find(coll.classKey);
    if (classIt == db.classes.end()) return std::nullopt;
    auto v = readField(db, coll, classIt->second, fieldKey);
    if (!v) return std::nullopt;
    return v->numbers;
}

}  // namespace

std::uint32_t vltHash(const std::string& name) {
    if (name.empty()) return 0;
    auto mix = [](std::uint32_t& a, std::uint32_t& b, std::uint32_t& c) {
        // Jenkins lookup2 mix rounds: (a>> , b<< , c>> ) shift triples.
        constexpr std::uint32_t kShifts[9] = {13, 8, 13, 12, 16, 5, 3, 10, 15};
        for (int r = 0; r < 3; ++r) {
            a -= b;
            a -= c;
            a ^= c >> kShifts[r * 3];
            b -= c;
            b -= a;
            b ^= a << kShifts[r * 3 + 1];
            c -= a;
            c -= b;
            c ^= b >> kShifts[r * 3 + 2];
        }
    };
    std::uint32_t a = 0x9E3779B9, b = 0x9E3779B9, c = 0xABCDEF00;
    const auto* s = reinterpret_cast<const std::uint8_t*>(name.data());
    size_t len = name.size();
    size_t i = 0;
    auto le32 = [](const std::uint8_t* p) {
        return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
    };
    while (len - i >= 12) {
        a += le32(s + i);
        b += le32(s + i + 4);
        c += le32(s + i + 8);
        mix(a, b, c);
        i += 12;
    }
    c += static_cast<std::uint32_t>(len);
    std::uint8_t t[12] = {};
    for (size_t k = 0; i + k < len && k < 12; ++k) t[k] = s[i + k];
    a += static_cast<std::uint32_t>(t[0]) | (static_cast<std::uint32_t>(t[1]) << 8) |
         (static_cast<std::uint32_t>(t[2]) << 16) | (static_cast<std::uint32_t>(t[3]) << 24);
    b += static_cast<std::uint32_t>(t[4]) | (static_cast<std::uint32_t>(t[5]) << 8) |
         (static_cast<std::uint32_t>(t[6]) << 16) | (static_cast<std::uint32_t>(t[7]) << 24);
    c += (static_cast<std::uint32_t>(t[8]) << 8) | (static_cast<std::uint32_t>(t[9]) << 16) |
         (static_cast<std::uint32_t>(t[10]) << 24);
    mix(a, b, c);
    return c;
}

std::optional<CarTuning> loadCarTuning(std::span<const std::byte> vpakData,
                                       const std::string& carLowercase) {
    auto db = loadVpak(vpakData);
    if (!db) return std::nullopt;
    std::uint32_t pvehicleClass = vltHash("pvehicle");
    std::uint32_t carKey = vltHash(carLowercase);
    const Collection* car = findCollection(*db, pvehicleClass, carKey);
    if (!car) return std::nullopt;
    CarTuning out;
    out.found = true;
    if (auto mass = readFloatField(*db, *car, vltHash("MASS"))) out.massKg = *mass;

    auto pclassIt = db->classes.find(pvehicleClass);
    if (pclassIt == db->classes.end()) return out;
    std::uint32_t refSpecHash = vltHash("Attrib::RefSpec");
    for (const auto& [fieldKey, def] : pclassIt->second.fields) {
        if (def.type != refSpecHash) continue;
        auto refValue = readField(*db, *car, pclassIt->second, fieldKey);
        if (!refValue) continue;
        const auto& refs = refValue->refs;
        for (const auto& [targetClass, targetKey] : refs) {
            const Collection* target = findCollection(*db, targetClass, targetKey);
            if (!target) continue;
            if (auto torque = readFloatArrayField(*db, *target, vltHash("TORQUE"))) {
                out.torqueCurve = *torque;
                if (auto v = readFloatField(*db, *target, vltHash("MAX_RPM"))) out.maxRpm = *v;
                if (auto v = readFloatField(*db, *target, vltHash("RED_LINE"))) out.redLineRpm = *v;
            }
            if (auto v = readFloatField(*db, *target, vltHash("WHEEL_BASE"))) out.wheelBase = *v;
            if (auto v = readFloatField(*db, *target, vltHash("FRONT_WEIGHT_BIAS")))
                out.frontWeightBias = *v;
            if (auto ratios = readFloatArrayField(*db, *target, vltHash("GEAR_RATIO")))
                out.gearRatios = *ratios;
            if (auto v = readFloatField(*db, *target, vltHash("FINAL_GEAR"))) out.finalGear = *v;
            if (auto rim = readFloatArrayField(*db, *target, vltHash("RIM_SIZE"))) {
                if (rim->size() >= 2) {
                    out.rimFrontInches = (*rim)[0];
                    out.rimRearInches = (*rim)[1];
                }
            }
        }
    }
    return out;
}

}  // namespace nfsmw::assets
