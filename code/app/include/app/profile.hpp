// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace nfsmw::app {

// Local player profile (our own save format v1, plain key=value text).
struct Profile {
    std::string name;
    std::vector<std::string> ownedCars;  // CARS/ directory names
    std::string selectedCar;
    int cash = 0;
};

std::filesystem::path defaultProfilePath();
std::optional<Profile> loadProfile(const std::filesystem::path& path);
bool saveProfile(const std::filesystem::path& path, const Profile& profile);
std::string sanitizeProfileName(std::string name);

}  // namespace nfsmw::app
