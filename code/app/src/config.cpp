// SPDX-License-Identifier: GPL-2.0-only
#include <app/app.hpp>
#include <core/log.hpp>
#include <cstdlib>
#include <filesystem>
#include <format>

namespace nfsmw::app {
namespace {

const char* kUsage =
    "usage: opennfsmw [--smoke-test] [--game-dir PATH] [--frames N] [--renderer null|gl|vulkan]\n"
    "  --smoke-test     headless check of renderer/audio/game-dir, then exit\n"
    "  --game-dir PATH  original game data dir (default: autodetect, see docs/BUILD.md)\n"
    "  --frames N       quit after N frames (default: run until Esc/close)\n"
    "  --renderer API   null | gl (default) | vulkan (not implemented yet)\n";

bool nextValue(const std::vector<std::string>& args, size_t& i, const std::string& flag,
               std::string& value) {
    if (i + 1 >= args.size()) {
        core::logError(std::format("{} needs a value", flag));
        return false;
    }
    value = args[++i];
    return true;
}

bool isCandidate(const std::filesystem::path& p) {
    return !p.empty() && std::filesystem::is_directory(p);
}

}  // namespace

bool parseArgs(const std::vector<std::string>& args, AppConfig& config, std::string& usageText) {
    usageText = kUsage;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        std::string value;
        if (a == "--smoke-test") {
            config.smokeTest = true;
        } else if (a == "--game-dir") {
            if (!nextValue(args, i, a, value)) return false;
            config.gameDir = value;
        } else if (a == "--frames") {
            if (!nextValue(args, i, a, value)) return false;
            try {
                config.maxFrames = std::stoi(value);
            } catch (...) {
                core::logError(std::format("bad --frames value: {}", value));
                return false;
            }
        } else if (a == "--renderer") {
            if (!nextValue(args, i, a, value)) return false;
            if (value == "null")
                config.renderer = render::RenderAPI::Null;
            else if (value == "gl")
                config.renderer = render::RenderAPI::OpenGL;
            else if (value == "vulkan")
                config.renderer = render::RenderAPI::Vulkan;
            else {
                core::logError(std::format("unknown renderer: {}", value));
                return false;
            }
        } else if (a == "--help" || a == "-h") {
            return false;  // caller prints usageText and exits 0 via help flag below
        } else {
            core::logError(std::format("unknown argument: {}", a));
            return false;
        }
    }
    return true;
}

std::string findGameDir(const AppConfig& config, const std::string& argv0) {
    namespace fs = std::filesystem;
    // An explicit --game-dir is strict: never silently fall back.
    if (!config.gameDir.empty())
        return isCandidate(config.gameDir)
                   ? fs::absolute(config.gameDir).lexically_normal().string()
                   : "";
    std::vector<fs::path> candidates;
    if (const char* env = std::getenv("OPENNFSMW_GAME_DIR"); env && *env) candidates.push_back(env);
    candidates.push_back(fs::current_path() / "game");
    if (!argv0.empty()) {
        fs::path exeDir = fs::absolute(fs::path(argv0)).parent_path();
        candidates.push_back(exeDir / "game");
        candidates.push_back(exeDir / ".." / "game");
    }
    for (const fs::path& c : candidates) {
        if (isCandidate(c)) return fs::absolute(c).lexically_normal().string();
    }
    return {};
}

}  // namespace nfsmw::app
