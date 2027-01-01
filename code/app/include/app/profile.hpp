// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace nfsmw::app {

// Local player profile (our own save format, plain key=value text).
// v1: name/cash/selected/owned. v2 (current write version) adds the
// career keys defeated/wins/entries/milestones; v1 files still load,
// with those fields at their defaults.
struct Profile {
    std::string name;
    std::vector<std::string> ownedCars;  // CARS/ directory names
    std::string selectedCar;
    int cash = 0;
    std::vector<std::string> blacklistDefeated;  // rival keys, in defeat order
    int raceWins = 0;
    int raceEntries = 0;
    std::uint64_t milestones = 0;  // bitmask, bit i = milestone i achieved
};

std::filesystem::path defaultProfilePath();
std::optional<Profile> loadProfile(const std::filesystem::path& path);
bool saveProfile(const std::filesystem::path& path, const Profile& profile);
std::string sanitizeProfileName(std::string name);

}  // namespace nfsmw::app
