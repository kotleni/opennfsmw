// SPDX-License-Identifier: GPL-2.0-only
#include <app/profile.hpp>
#include <core/log.hpp>
#include <format>
#include <fstream>
#include <sstream>

namespace nfsmw::app {
namespace {

std::vector<std::string> splitCommaList(const std::string& value) {
    std::vector<std::string> out;
    std::stringstream ss(value);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

std::string joinCommaList(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += ",";
        out += items[i];
    }
    return out;
}

}  // namespace

std::filesystem::path defaultProfilePath() {
    return std::filesystem::current_path() / "save" / "profile.txt";
}

std::string sanitizeProfileName(std::string name) {
    std::string out;
    for (char ch : name) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F) continue;
        out += ch;
        if (out.size() >= 24) break;
    }
    return out;
}

std::optional<Profile> loadProfile(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return std::nullopt;
    Profile profile;
    std::string line;
    bool versionOk = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        if (key == "NFSMW_PROFILE") {
            versionOk = value == "1" || value == "2";
        } else if (key == "name") {
            profile.name = sanitizeProfileName(value);
        } else if (key == "cash") {
            try {
                profile.cash = std::stoi(value);
            } catch (...) {
            }
        } else if (key == "selected") {
            profile.selectedCar = value;
        } else if (key == "owned") {
            profile.ownedCars = splitCommaList(value);
        } else if (key == "defeated") {
            profile.blacklistDefeated = splitCommaList(value);
        } else if (key == "wins") {
            try {
                profile.raceWins = std::stoi(value);
            } catch (...) {
            }
        } else if (key == "entries") {
            try {
                profile.raceEntries = std::stoi(value);
            } catch (...) {
            }
        } else if (key == "milestones") {
            try {
                profile.milestones = std::stoull(value);
            } catch (...) {
            }
        }
    }
    if (!versionOk || profile.name.empty()) return std::nullopt;
    return profile;
}

bool saveProfile(const std::filesystem::path& path, const Profile& profile) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        core::logError(std::format("profile: cannot write {}", path.string()));
        return false;
    }
    out << "NFSMW_PROFILE=2\n";
    out << "name=" << sanitizeProfileName(profile.name) << "\n";
    out << "cash=" << profile.cash << "\n";
    out << "selected=" << profile.selectedCar << "\n";
    out << "owned=" << joinCommaList(profile.ownedCars) << "\n";
    out << "defeated=" << joinCommaList(profile.blacklistDefeated) << "\n";
    out << "wins=" << profile.raceWins << "\n";
    out << "entries=" << profile.raceEntries << "\n";
    out << "milestones=" << profile.milestones << "\n";
    core::logInfo(
        std::format("profile: saved {} (owned={})", profile.name, profile.ownedCars.size()));
    return static_cast<bool>(out);
}

}  // namespace nfsmw::app
