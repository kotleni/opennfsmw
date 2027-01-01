// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <fs/file_system.hpp>
#include <memory>
#include <string>

namespace nfsmw::game {

struct GameStats {
    std::string gameDir;
    std::uint64_t payloadFiles = 0;  // files under game/, excluding _iso/
    std::uint64_t ticks = 0;         // fixed-step updates run
    double simTime = 0.0;
};

// Game shell: mounts the game directory and validates
// the payload. World/physics/frontend arrive in Milestones.
class Game {
   public:
    bool init(const std::string& gameDir);
    void update(double dt);
    bool ready() const { return ready_; }
    const GameStats& stats() const { return stats_; }
    fs::IFileSystem& fileSystem() { return *fs_; }

   private:
    std::uint64_t countPayloadFiles(const std::filesystem::path& rel);

    std::unique_ptr<fs::IFileSystem> fs_;
    GameStats stats_;
    bool ready_ = false;
};

}  // namespace nfsmw::game
