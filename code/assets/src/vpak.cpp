// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/vpak.hpp>
#include <cstring>
#include <map>
#include <numbers>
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

std::optional<TimeOfDayPreset> readTodPreset(const VpakDb& db, std::uint32_t cls,
                                             const ClassDef& classDef, std::uint32_t key) {
    const Collection* coll = findCollection(db, cls, key);
    if (!coll) return std::nullopt;
    TimeOfDayPreset out;
    auto F3 = [&](const char* n, std::array<float, 3>& dst) {
        auto v = readField(db, *coll, classDef, vltHash(n));
        if (v && v->numbers.size() >= 3) dst = {v->numbers[0], v->numbers[1], v->numbers[2]};
    };
    auto F1 = [&](const char* n, float& dst) {
        auto v = readField(db, *coll, classDef, vltHash(n));
        if (v && !v->numbers.empty()) dst = v->numbers[0];
    };
    F3("AmbientColour", out.ambient);
    F3("DiffuseColour", out.diffuse);
    F3("SpecularColour", out.specular);
    F3("FogSkyColour", out.fogSky);
    F3("FogHazeColour", out.fogHaze);
    F1("FogSkyColourScale", out.fogSkyScale);
    F1("FogHazeColourScale", out.fogHazeScale);
    F1("FogSunFalloff", out.fogSunFalloff);
    F1("FogDistanceScale", out.fogDistanceScale);
    F1("FogInLightScatter", out.fogInScatter);
    F1("CarSpecScale", out.carSpecScale);
    out.found = true;
    return out;
}
}  // namespace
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
    auto F = [&](const Collection& c, const char* n) { return readFloatField(*db, c, vltHash(n)); };
    auto A = [&](const Collection& c, const char* n) {
        auto v = readFloatArrayField(*db, c, vltHash(n));
        return v ? *v : std::vector<float>{};
    };
    auto P = [&](const Collection& c, const char* n, std::array<float, 2>& dst) {
        auto v = A(c, n);
        if (v.size() >= 2) dst = {v[0], v[1]};
    };
    if (auto v = F(*car, "MASS")) out.massKg = *v;

    auto pclassIt = db->classes.find(pvehicleClass);
    if (pclassIt == db->classes.end()) return out;
    std::uint32_t refSpecHash = vltHash("Attrib::RefSpec");
    for (const auto& [fieldKey, def] : pclassIt->second.fields) {
        if (def.type != refSpecHash) continue;
        auto refValue = readField(*db, *car, pclassIt->second, fieldKey);
        if (!refValue) continue;
        for (const auto& [targetClass, targetKey] : refValue->refs) {
            const Collection* t = findCollection(*db, targetClass, targetKey);
            if (!t) continue;
            if (auto v = A(*t, "TORQUE"); !v.empty()) out.torqueCurve = v;
            if (auto v = A(*t, "ENGINE_BRAKING"); !v.empty()) out.engineBraking = v;
            if (auto v = A(*t, "GEAR_RATIO"); !v.empty()) out.gearRatios = v;
            if (auto v = A(*t, "GEAR_EFFICIENCY"); !v.empty()) out.gearEfficiency = v;
            if (auto v = A(*t, "YAW_CONTROL"); !v.empty()) out.yawControl = v;
            if (auto v = A(*t, "DIFFERENTIAL"); v.size() >= 3)
                out.differential = {v[0], v[1], v[2]};
            if (auto v = F(*t, "IDLE")) out.idleRpm = *v;
            if (auto v = F(*t, "RED_LINE")) out.redLineRpm = *v;
            if (auto v = F(*t, "MAX_RPM")) out.maxRpm = *v;
            if (auto v = F(*t, "FLYWHEEL_MASS")) out.flywheelMass = *v;
            if (auto v = F(*t, "FINAL_GEAR")) out.finalGear = *v;
            if (auto v = F(*t, "TORQUE_SPLIT")) out.torqueSplit = *v;
            if (auto v = F(*t, "TORQUE_CONVERTER")) out.torqueConverter = *v;
            if (auto v = F(*t, "CLUTCH_SLIP")) out.clutchSlip = *v;
            if (auto v = F(*t, "SHIFT_SPEED")) out.shiftSpeed = *v;
            if (auto v = F(*t, "WHEEL_BASE")) out.wheelBase = *v;
            if (auto v = F(*t, "FRONT_AXLE")) out.frontAxle = *v;
            if (auto v = F(*t, "FRONT_WEIGHT_BIAS")) out.frontWeightBias = *v;
            if (auto v = F(*t, "DRAG_COEFFICIENT")) out.dragCoefficient = *v;
            if (auto v = F(*t, "AERO_COEFFICIENT")) out.aeroCoefficient = *v;
            if (auto v = F(*t, "AERO_CG")) out.aeroCg = *v;
            if (auto v = F(*t, "STEERING")) out.steeringFactor = *v;
            if (auto v = F(*t, "YAW_SPEED")) out.yawSpeed = *v;
            if (auto v = F(*t, "EBRAKE")) out.ebrake = *v;
            if (auto v = F(*t, "GRAVITY")) out.gravity = *v;
            P(*t, "TRACK_WIDTH", out.trackWidth);
            P(*t, "TRAVEL", out.travel);
            P(*t, "RIDE_HEIGHT", out.rideHeight);
            P(*t, "RIM_SIZE", out.rimSize);
            P(*t, "SECTION_WIDTH", out.sectionWidth);
            P(*t, "ASPECT_RATIO", out.aspectRatio);
            P(*t, "GRIP_SCALE", out.gripScale);
            P(*t, "STATIC_GRIP", out.staticGrip);
            P(*t, "DYNAMIC_GRIP", out.dynamicGrip);
            P(*t, "BRAKES", out.brakes);
            P(*t, "BRAKE_LOCK", out.brakeLock);
            P(*t, "WALL_FRICTION", out.wallFriction);
            P(*t, "GROUND_FRICTION", out.groundFriction);
            if (auto v = A(*t, "OBJ_ELASTICITY"); v.size() >= 3) out.objElasticityZ = v[2];
            P(*t, "SPRING_STIFFNESS", out.springStiffness);
            P(*t, "SPRING_PROGRESSION", out.springProgression);
            P(*t, "SHOCK_STIFFNESS", out.shockStiffness);
            P(*t, "SHOCK_EXT_STIFFNESS", out.shockExtStiffness);
            P(*t, "SHOCK_VALVING", out.shockValving);
            P(*t, "SHOCK_DIGRESSION", out.shockDigression);
            P(*t, "SWAYBAR_STIFFNESS", out.swaybarStiffness);
            if (auto v = F(*t, "SHOCK_BLOWOUT")) out.shockBlowout = *v;
            if (auto v = F(*t, "ROLL_CENTER")) out.rollCenter = *v;
        }
    }
    if (const Collection* ecar = findCollection(*db, vltHash("ecar"), carKey)) {
        // Wheel-centre offsets live in a 16-byte x4 ecar field whose
        // name hash matches no "TireOffsets" lookup (recovered key
        // 0x5e39d209); stored order is FL, FR, RR, RL.
        if (auto classIt2 = db->classes.find(ecar->classKey);
            classIt2 != db->classes.end()) {
            if (auto v = readField(*db, *ecar, classIt2->second, 0x5E39D209u);
                v && v->numbers.size() >= 16) {
                std::array<std::array<float, 4>, 4> raw{};
                for (size_t i = 0; i < 4; ++i)
                    raw[i] = {v->numbers[i * 4], v->numbers[i * 4 + 1], v->numbers[i * 4 + 2],
                              v->numbers[i * 4 + 3]};
                out.tireOffsets[0] = raw[0];
                if (auto sv = readField(*db, *ecar, classIt2->second, 0x79356463u);
                    sv && !sv->numbers.empty())
                    out.steerSpeed = sv->numbers[0];
                out.tireOffsets[1] = raw[1];
                out.tireOffsets[2] = raw[3];
                out.tireOffsets[3] = raw[2];
            }
        }
    }
    return out;
}
VisualTreatment loadVisualTreatment(std::span<const std::byte> vpakData) {
    VisualTreatment out;
    auto db = loadVpak(vpakData);
    if (!db) return out;
    std::uint32_t cls = vltHash("visuallook");
    auto classIt = db->classes.find(cls);
    if (classIt == db->classes.end()) return out;
    // Sunset grade: VLT32("sunset"), paired with the dusk preset.
    constexpr std::uint32_t kSunsetKey = 0xCEDA4E4Fu;
    for (const auto& entry : db->collections) {
        const Collection& coll = entry.second;
        if (coll.classKey != cls) continue;
        auto F1 = [&](const char* n, float& dst) {
            auto v = readField(*db, coll, classIt->second, vltHash(n));
            if (v && !v->numbers.empty()) dst = v->numbers[0];
        };
        VisualTreatment cur;
        auto tint = readField(*db, coll, classIt->second, vltHash("ColourBloomTint"));
        if (tint && tint->numbers.size() >= 3)
            cur.tint = {tint->numbers[0], tint->numbers[1], tint->numbers[2]};
        F1("ColourBloomIntensity", cur.colourIntensity);
        F1("BlackBloomIntensity", cur.blackIntensity);
        F1("Desaturation", cur.desaturation);
        // Spline curves: each matrix field stores four rows of
        // (x, y, 0, 0); only the y ordinates (indices 1, 5, 9, 13)
        // are used, as cubic-Bezier control points over luminance.
        {
            auto bezY = [&](std::uint32_t fieldHash, std::array<float, 4>& dst) {
                auto v = readField(*db, coll, classIt->second, fieldHash);
                if (!v || v->numbers.size() < 14) return false;
                for (int k = 0; k < 4; ++k)
                    dst[static_cast<size_t>(k)] = v->numbers[static_cast<size_t>(4 * k + 1)];
                return true;
            };
            const bool okBlack = bezY(0xAAACCDF3u, cur.blackY);    // BlackBloomCurve -> spline .r
            const bool okColour = bezY(0x1D521C97u, cur.colourY);  // ColourBloomCurve -> spline .g
            cur.splineFound = okBlack && okColour;
        }
        if (coll.key == kSunsetKey) {
            cur.found = true;
            out = cur;
            break;
        }
    }
    return out;
}

std::unordered_map<std::uint32_t, SimSurface> loadSimSurfaces(std::span<const std::byte> vpakData) {
    std::unordered_map<std::uint32_t, SimSurface> out;
    auto db = loadVpak(vpakData);
    if (!db) return out;
    std::uint32_t simClass = vltHash("simsurface");
    for (const auto& entry : db->collections) {
        const Collection& coll = entry.second;
        if (coll.classKey != simClass) continue;
        SimSurface surf;
        if (auto v = readFloatField(*db, coll, vltHash("LATERAL_GRIP"))) surf.lateralGrip = *v;
        if (auto v = readFloatField(*db, coll, vltHash("DRIVE_GRIP"))) surf.driveGrip = *v;
        if (auto v = readFloatField(*db, coll, vltHash("ROLLING_RESISTANCE")))
            surf.rollingResistance = *v;
        if (auto v = readFloatField(*db, coll, vltHash("GROUND_FRICTION")))
            surf.groundFriction = *v;
        if (auto v = readFloatField(*db, coll, vltHash("WORLD_FRICTION")))
            surf.worldFriction = *v;
        // GROUND_FRICTION is the rigid-body ground-contact coefficient;
        // the tire ellipse uses the car's STATIC_GRIP instead. The
        // Vector4 field (0x740d3125) is particle colour, not friction.
        surf.muTotal = surf.groundFriction;
        out[coll.key] = surf;
    }
    return out;
}

namespace {

// Scans gameplay.bin multipack vaults for the wanted respawn-marker
// collection keys, decoding Position/Rotation with the gameplay
// class schema from attributes.bin.
std::unordered_map<std::uint32_t, GarageSpawn> scanRespawnMarkers(
    std::span<const std::byte> gameplayData, const VpakDb& attrDb, const ClassDef& gameplayClass,
    const std::unordered_set<std::uint32_t>& wanted) {
    std::unordered_map<std::uint32_t, GarageSpawn> out;
    if (gameplayData.size() < 16 || std::memcmp(gameplayData.data(), "VPAK", 4) != 0)
        return out;
    const std::uint32_t numEntries = rd32(gameplayData.data() + 4);
    constexpr std::uint32_t kCollectionType = 0x8E112EB7u;
    // gameplay.bin is a multipack: 20-byte vault entries from +16
    // (binSize/vltSize/binOff/vltOff at +4/+8/+12/+16).
    for (std::uint32_t vi = 0; vi < numEntries && out.size() < wanted.size(); ++vi) {
        const std::byte* meta = gameplayData.data() + 16 + static_cast<size_t>(vi) * 20;
        if (meta + 20 > gameplayData.data() + gameplayData.size()) break;
        std::uint32_t binSize = rd32(meta + 4), vltSize = rd32(meta + 8);
        std::uint32_t binOff = rd32(meta + 12), vltOff = rd32(meta + 16);
        if (binOff + binSize > gameplayData.size() || vltOff + vltSize > gameplayData.size())
            continue;
        Vault vault;
        vault.bin = gameplayData.subspan(binOff, binSize);
        vault.vlt = gameplayData.subspan(vltOff, vltSize);
        std::vector<ExportRec> exports;
        if (!parseVaultChunks(vault, exports)) continue;
        for (const auto& rec : exports) {
            if (rec.type != kCollectionType) continue;
            std::uint32_t key = rd32(rec.record);
            if (!wanted.count(key) || out.count(key)) continue;
            Collection coll;
            coll.key = key;
            coll.classKey = rd32(rec.record + 4);
            coll.parentKey = rd32(rec.record + 8);
            std::uint32_t numCollEntries = rd32(rec.record + 20);
            std::uint32_t numTypes = rd32(rec.record + 24);
            std::uint32_t layoutSlot = rec.recordVltOffset + 28;
            std::uint32_t layoutDest = vault.pointerValue(0, layoutSlot, rd32(rec.record + 28));
            if (layoutDest != 0 && layoutDest < vault.bin.size())
                coll.layout = vault.bin.data() + layoutDest;
            const std::byte* entriesBase = rec.record + 32 + static_cast<size_t>(numTypes) * 4;
            for (std::uint32_t i = 0; i < numCollEntries; ++i) {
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
            VpakDb db;
            db.vault = vault;
            db.classes = attrDb.classes;
            db.typeNames = attrDb.typeNames;
            if (db.classes.find(coll.classKey) == db.classes.end())
                db.classes[coll.classKey] = gameplayClass;
            auto pos = readFloatArrayField(db, coll, vltHash("Position"));
            if (!pos || pos->size() < 3) continue;
            GarageSpawn spawn;
            spawn.position = {(*pos)[0], (*pos)[1], (*pos)[2]};
            if (auto rot = readFloatField(db, coll, vltHash("Rotation")))
                spawn.yawRad = *rot * std::numbers::pi_v<float> / 180.0f;
            out[key] = spawn;
            if (out.size() >= wanted.size()) break;
        }
    }
    return out;
}

}  // namespace

std::optional<GarageSpawn> loadFirstGarageSpawn(std::span<const std::byte> gameplayData,
                                                std::span<const std::byte> attributesData) {
    auto attrDb = loadVpak(attributesData);
    if (!attrDb) return std::nullopt;
    auto classIt = attrDb->classes.find(vltHash("gameplay"));
    if (classIt == attrDb->classes.end()) return std::nullopt;
    constexpr std::uint32_t kObservedKey = 0xED80F668u;
    std::unordered_set<std::uint32_t> wanted = {vltHash("menu_gate_safehouse/zone_safehouse_1/respawn"),
                                                kObservedKey};
    auto found = scanRespawnMarkers(gameplayData, *attrDb, classIt->second, wanted);
    for (std::uint32_t key : wanted)
        if (auto it = found.find(key); it != found.end()) return it->second;
    return std::nullopt;
}

std::vector<MinimapPoiPos> loadMinimapPois(std::span<const std::byte> gameplayData,
                                           std::span<const std::byte> attributesData) {
    std::vector<MinimapPoiPos> out;
    auto attrDb = loadVpak(attributesData);
    if (!attrDb) return out;
    auto classIt = attrDb->classes.find(vltHash("gameplay"));
    if (classIt == attrDb->classes.end()) return out;
    struct Candidate {
        std::string path;
        std::uint32_t observedKey;
        int kind;  // 0 safehouse, 1 car lot, 2 chop shop
    };
    std::vector<Candidate> candidates;
    for (int n : {1, 2, 4, 5})
        candidates.push_back({"menu_gate_safehouse/zone_safehouse_" + std::to_string(n) + "/respawn",
                              n == 1 ? 0xED80F668u : 0u, 0});
    for (int n = 1; n <= 3; ++n)
        candidates.push_back(
            {"menu_gate_carlot/zone_carlot_" + std::to_string(n) + "/respawn", 0u, 1});
    for (int n = 1; n <= 8; ++n)
        candidates.push_back({"menu_gate_customshop/zone_customshop_" + std::to_string(n) + "/respawn",
                              0u, 2});
    std::unordered_set<std::uint32_t> wanted;
    for (const Candidate& c : candidates) {
        wanted.insert(vltHash(c.path));
        if (c.observedKey != 0) wanted.insert(c.observedKey);
    }
    auto found = scanRespawnMarkers(gameplayData, *attrDb, classIt->second, wanted);
    for (const Candidate& c : candidates) {
        auto it = found.find(vltHash(c.path));
        if (it == found.end() && c.observedKey != 0) it = found.find(c.observedKey);
        if (it != found.end()) out.push_back({it->second.position, c.kind});
    }
    return out;
}

TimeOfDayQuad loadTimeOfDayQuad(std::span<const std::byte> vpakData) {
    TimeOfDayQuad out;
    auto db = loadVpak(vpakData);
    if (!db) return out;
    std::uint32_t cls = vltHash("timeofdaylighting");
    auto classIt = db->classes.find(cls);
    if (classIt == db->classes.end()) return out;
    constexpr std::uint32_t kSunnyKey = 0x3DCFA673u;
    constexpr std::uint32_t kDuskSunnyKey = 0xB902CFADu;
    constexpr std::uint32_t kOvercastKey = 0x59C373C3u;
    constexpr std::uint32_t kDuskOvercastKey = 0xD835D0C8u;
    auto sunny = readTodPreset(*db, cls, classIt->second, kSunnyKey);
    auto duskSunny = readTodPreset(*db, cls, classIt->second, kDuskSunnyKey);
    auto overcast = readTodPreset(*db, cls, classIt->second, kOvercastKey);
    auto duskOvercast = readTodPreset(*db, cls, classIt->second, kDuskOvercastKey);
    if (sunny && duskSunny && overcast && duskOvercast) {
        out.sunny = *sunny;
        out.duskSunny = *duskSunny;
        out.overcast = *overcast;
        out.duskOvercast = *duskOvercast;
        out.found = true;
    }
    return out;
}

TimeOfDayPreset loadTimeOfDayPreset(std::span<const std::byte> vpakData) {
    TimeOfDayPreset out;
    auto db = loadVpak(vpakData);
    if (!db) return out;
    std::uint32_t cls = vltHash("timeofdaylighting");
    auto classIt = db->classes.find(cls);
    if (classIt == db->classes.end()) return out;
    // Sunset phase of the dry (sunny) family: VLT32("dusk_sunny").
    constexpr std::uint32_t kDuskSunnyKey = 0xB902CFADu;
    if (auto preset = readTodPreset(*db, cls, classIt->second, kDuskSunnyKey)) out = *preset;
    return out;
}

TimeOfDayPair loadTimeOfDayPair(std::span<const std::byte> vpakData) {
    TimeOfDayPair out;
    auto db = loadVpak(vpakData);
    if (!db) return out;
    std::uint32_t cls = vltHash("timeofdaylighting");
    auto classIt = db->classes.find(cls);
    if (classIt == db->classes.end()) return out;
    constexpr std::uint32_t kSunnyKey = 0x3DCFA673u;      // VLT32("sunny"), high-sun root
    constexpr std::uint32_t kDuskSunnyKey = 0xB902CFADu;  // VLT32("dusk_sunny"), low-sun child
    auto high = readTodPreset(*db, cls, classIt->second, kSunnyKey);
    auto low = readTodPreset(*db, cls, classIt->second, kDuskSunnyKey);
    if (high && low) {
        out.high = *high;
        out.low = *low;
        out.found = true;
    }
    return out;
}

}  // namespace nfsmw::assets
