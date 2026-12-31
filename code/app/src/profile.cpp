// SPDX-License-Identifier: GPL-2.0-only
#include <app/profile.hpp>
#include <core/log.hpp>
#include <format>
#include <fstream>
#include <sstream>

namespace nfsmw::app {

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
            versionOk = value == "1";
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
            std::stringstream ss(value);
            std::string item;
            while (std::getline(ss, item, ',')) {
                if (!item.empty()) profile.ownedCars.push_back(item);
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
    out << "NFSMW_PROFILE=1\n";
    out << "name=" << sanitizeProfileName(profile.name) << "\n";
    out << "cash=" << profile.cash << "\n";
    out << "selected=" << profile.selectedCar << "\n";
    out << "owned=";
    for (size_t i = 0; i < profile.ownedCars.size(); ++i) {
        if (i > 0) out << ",";
        out << profile.ownedCars[i];
    }
    out << "\n";
    core::logInfo(
        std::format("profile: saved {} (owned={})", profile.name, profile.ownedCars.size()));
    return static_cast<bool>(out);
}

}  // namespace nfsmw::app
