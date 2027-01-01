// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/race.hpp>
#include <cmath>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/archive.hpp>

namespace nfsmw::app {
namespace {

float readF32(const std::byte* p) {
    float f = 0.0f;
    std::memcpy(&f, p, 4);
    return f;
}

float planarDist(const core::Vec3& a, const core::Vec3& b) {
    float dx = b.x - a.x, dy = b.y - a.y;
    return std::sqrt(dx * dx + dy * dy);
}

int trailingNumber(const std::string& name) {
    size_t i = name.size();
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') --i;
    if (i == name.size()) return -1;
    try {
        return std::stoi(name.substr(i));
    } catch (...) {
        return -1;
    }
}

}  // namespace

std::optional<RaceRoute> loadRaceRoute(fs::IFileSystem& fs) {
    // TRACKS/L2RA.BUN chunk 0x34250: 24-byte header, then 164-byte
    // named-object records ([11,11] tag, 16-byte name at +8, Vec3
    // position at +88, object id at +132). Checkpoint records carry
    // "_CP_" in the name (BLOOM_CP_01..37 on L2RA); CT/TC records are
    // other gameplay markers and are ignored here.
    constexpr size_t kHeader = 24;
    constexpr size_t kRecord = 164;
    constexpr size_t kNameOff = 8;
    constexpr size_t kPosOff = 88;
    auto archive = fs::openArchive(fs, "TRACKS/L2RA.BUN");
    if (!archive) {
        core::logError("race: cannot open TRACKS/L2RA.BUN");
        return std::nullopt;
    }
    std::optional<std::vector<std::byte>> payload;
    for (size_t i = 0; i < archive->entries().size(); ++i) {
        const fs::ArchiveEntry& e = archive->entries()[i];
        if ((e.typeId & 0x7fffffffu) != 0x34250u) continue;
        auto data = archive->read(i);
        if (!data || data->size() < kHeader + kRecord) continue;
        payload = std::move(*data);
        break;
    }
    if (!payload) {
        core::logError("race: no 0x34250 checkpoint chunk in TRACKS/L2RA.BUN");
        return std::nullopt;
    }
    RaceRoute route;
    size_t count = (payload->size() - kHeader) / kRecord;
    for (size_t i = 0; i < count; ++i) {
        const std::byte* rec = payload->data() + kHeader + i * kRecord;
        std::string name(reinterpret_cast<const char*>(rec + kNameOff), 16);
        name = name.substr(0, name.find('\0'));
        if (name.find("_CP_") == std::string::npos) continue;
        int number = trailingNumber(name);
        core::Vec3 pos{readF32(rec + kPosOff), readF32(rec + kPosOff + 4),
                       readF32(rec + kPosOff + 8)};
        if (number < 0 || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
            std::abs(pos.x) > 20000.0f || std::abs(pos.y) > 20000.0f || pos.z < -500.0f ||
            pos.z > 1000.0f) {
            core::logWarn(std::format("race: skipping implausible checkpoint record {}", name));
            continue;
        }
        route.checkpoints.push_back({name, number, pos});
    }
    if (route.checkpoints.size() < 3) {
        core::logError(
            std::format("race: only {} checkpoints in 0x34250 chunk", route.checkpoints.size()));
        return std::nullopt;
    }
    std::sort(route.checkpoints.begin(), route.checkpoints.end(),
              [](const RaceCheckpoint& a, const RaceCheckpoint& b) { return a.number < b.number; });
    // Start line: wall-segment probes from each CP (20 m, 8 directions)
    // show CP01/CP02 enclosed on all sides (covered cutting) and CP03
    // facing a parking-garage gate, while CP06 has only the two roadside
    // barriers. The loop is therefore rotated to start at CP06; the
    // cyclic order itself is unchanged.
    auto startIt = std::find_if(route.checkpoints.begin(), route.checkpoints.end(),
                                [](const RaceCheckpoint& c) { return c.number == 6; });
    if (startIt != route.checkpoints.end() && startIt != route.checkpoints.begin())
        std::rotate(route.checkpoints.begin(), startIt, route.checkpoints.end());
    route.cumulative.assign(route.checkpoints.size(), 0.0f);
    for (size_t i = 1; i < route.checkpoints.size(); ++i)
        route.cumulative[i] =
            route.cumulative[i - 1] +
            planarDist(route.checkpoints[i - 1].position, route.checkpoints[i].position);
    route.loopLength = route.cumulative.back() + planarDist(route.checkpoints.back().position,
                                                            route.checkpoints.front().position);
    core::logInfo(std::format("race: {} checkpoints ({}..{}), loop {:.0f} m",
                              route.checkpoints.size(), route.checkpoints.front().name,
                              route.checkpoints.back().name, route.loopLength));
    return route;
}

core::Vec3 routePoint(const RaceRoute& route, float s, float lateral, float& yawOut) {
    const size_t n = route.checkpoints.size();
    if (n == 0 || route.loopLength <= 0.0f) {
        yawOut = 0.0f;
        return {};
    }
    float wrapped = std::fmod(s, route.loopLength);
    if (wrapped < 0.0f) wrapped += route.loopLength;
    size_t seg = n - 1;
    for (size_t i = 0; i < n; ++i) {
        float segEnd = (i + 1 < n) ? route.cumulative[i + 1] : route.loopLength;
        if (wrapped < segEnd || i == n - 1) {
            seg = i;
            break;
        }
    }
    const core::Vec3& a = route.checkpoints[seg].position;
    const core::Vec3& b = route.checkpoints[(seg + 1) % n].position;
    float segStart = route.cumulative[seg];
    float segLen = ((seg + 1 < n) ? route.cumulative[seg + 1] : route.loopLength) - segStart;
    float t = segLen > 0.0f ? std::clamp((wrapped - segStart) / segLen, 0.0f, 1.0f) : 0.0f;
    float dx = b.x - a.x, dy = b.y - a.y;
    float len = std::sqrt(dx * dx + dy * dy);
    float ux = len > 0.0f ? dx / len : 1.0f, uy = len > 0.0f ? dy / len : 0.0f;
    yawOut = std::atan2(uy, ux);
    return {a.x + dx * t - uy * lateral, a.y + dy * t + ux * lateral, a.z + (b.z - a.z) * t};
}

}  // namespace nfsmw::app
