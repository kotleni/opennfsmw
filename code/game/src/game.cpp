// SPDX-License-Identifier: GPL-2.0-only
#include <core/log.hpp>
#include <format>
#include <game/game.hpp>

namespace nfsmw::game {

bool Game::init(const std::string& gameDir) {
    fs_ = fs::createLooseFileSystem(gameDir);
    stats_ = {};
    stats_.gameDir = gameDir;

    if (!fs_->isDirectory(".")) {
        core::logError(std::format("game dir not found or not a directory: {}", gameDir));
        ready_ = false;
        return false;
    }
    if (!fs_->exists("speed.exe"))
        core::logWarn("game dir has no speed.exe at root; payload may be incomplete");

    stats_.payloadFiles = countPayloadFiles(".");
    core::logInfo(std::format("game ready: {} ({} payload files)", gameDir, stats_.payloadFiles));
    ready_ = true;
    return true;
}

void Game::update(double dt) {
    stats_.simTime += dt;
    ++stats_.ticks;
}

std::uint64_t Game::countPayloadFiles(const std::filesystem::path& rel) {
    std::uint64_t count = 0;
    for (const std::string& name : fs_->list(rel)) {
        std::filesystem::path child = rel / name;
        if (rel == "." && name == "_iso") continue;  // disc mirror is not payload
        if (fs_->isDirectory(child))
            count += countPayloadFiles(child);
        else
            ++count;
    }
    return count;
}

}  // namespace nfsmw::game
