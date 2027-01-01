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
    "                 [--viewer --car NAME] [--screenshot FILE.png]\n"
    "  --smoke-test     headless check of renderer/audio/game-dir/archives/car, then exit\n"
    "  --game-dir PATH  original game data dir (default: autodetect, see docs/BUILD.md)\n"
    "  --frames N       quit after N frames (default: run until Esc/close)\n"
    "  --renderer API   null | gl (default) | vulkan (unsupported, falls back to null)\n"
    "  --viewer         orbit-viewer for car geometry (drag/wheel/R) [default on]\n"
    "  --no-viewer      empty debug shell instead of the car viewer\n"
    "  --car NAME       car directory under CARS/ (default: PUNTO)\n"
    "  --texture NAME   viewer textures: NAME substring forces one texture, NONE = clay,\n"
    "                   omitted = per-part material binding (default)\n"
    "  --damage         viewer: include DAMAGE* variant parts (default: hidden)\n"
    "  --track          static track viewer (STREAML2RA.BUN) instead of the car viewer\n"
    "  --drive          drive the car on the track (WASD/arrows, Space handbrake, R respawn)\n"
    "  --race           race mode on the L2RA checkpoint route (countdown, laps, traffic)\n"
    "  --race-laps N    race laps (default: 2)\n"
    "  --race-traffic N traffic cars on the route (default: 6, 0 = none)\n"
    "  --frontend       start in the frontend menus (arrows + Enter, Esc back)\n"
    "  --start-screen N frontend dev: initial screen (e.g. MainMenu.fng)\n"
    "  --name-entry     frontend dev: open name entry immediately\n"
    "  --dist N         camera distance override (meters, 0 = auto)\n"
    "  --pitch R        camera pitch override (radians)\n"
    "  --cam-target X,Y camera target override in world x,y (for screenshots)\n"
    "  --screenshot F   write the final frame as PNG (use with --frames, GL only)\n";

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
        } else if (a == "--viewer") {
            config.viewer = true;
        } else if (a == "--no-viewer") {
            config.viewer = false;
        } else if (a == "--car") {
            if (!nextValue(args, i, a, value)) return false;
            config.car = value;
        } else if (a == "--damage") {
            config.damage = true;
        } else if (a == "--track") {
            config.track = true;
        } else if (a == "--drive") {
            config.drive = true;
        } else if (a == "--race") {
            config.race = true;
        } else if (a == "--race-laps") {
            if (!nextValue(args, i, a, value)) return false;
            try {
                config.raceLaps = std::stoi(value);
            } catch (...) {
                core::logError(std::format("bad --race-laps value: {}", value));
                return false;
            }
            if (config.raceLaps < 1 || config.raceLaps > 20) {
                core::logError(std::format("bad --race-laps value: {} (want 1..20)", value));
                return false;
            }
        } else if (a == "--race-traffic") {
            if (!nextValue(args, i, a, value)) return false;
            try {
                config.raceTraffic = std::stoi(value);
            } catch (...) {
                core::logError(std::format("bad --race-traffic value: {}", value));
                return false;
            }
            if (config.raceTraffic < 0 || config.raceTraffic > 24) {
                core::logError(std::format("bad --race-traffic value: {} (want 0..24)", value));
                return false;
            }
        } else if (a == "--frontend") {
            config.frontend = true;
        } else if (a == "--start-screen") {
            if (!nextValue(args, i, a, value)) return false;
            config.startScreen = value;
        } else if (a == "--name-entry") {
            config.forceNameEntry = true;
        } else if (a == "--dist") {
            if (!nextValue(args, i, a, value)) return false;
            try {
                config.camDist = std::stof(value);
            } catch (...) {
                core::logError(std::format("bad --dist value: {}", value));
                return false;
            }
        } else if (a == "--pitch") {
            if (!nextValue(args, i, a, value)) return false;
            try {
                config.camPitch = std::stof(value);
            } catch (...) {
                core::logError(std::format("bad --pitch value: {}", value));
                return false;
            }
        } else if (a == "--cam-target") {
            if (!nextValue(args, i, a, value)) return false;
            size_t comma = value.find(',');
            if (comma == std::string::npos) {
                core::logError(std::format("bad --cam-target value (want X,Y): {}", value));
                return false;
            }
            try {
                config.camTargetX = std::stof(value.substr(0, comma));
                config.camTargetY = std::stof(value.substr(comma + 1));
                config.hasCamTarget = true;
            } catch (...) {
                core::logError(std::format("bad --cam-target value (want X,Y): {}", value));
                return false;
            }
        } else if (a == "--texture") {
            if (!nextValue(args, i, a, value)) return false;
            config.texture = value;
        } else if (a == "--screenshot") {
            if (!nextValue(args, i, a, value)) return false;
            config.screenshot = value;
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
