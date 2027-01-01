// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <render/renderer.hpp>
#include <string>
#include <vector>

namespace nfsmw::app {

struct AppConfig {
    std::string gameDir;     // empty = autodetect
    bool smokeTest = false;  // headless driver/game/FS check, then exit
    int maxFrames = -1;      // auto-quit after N frames (-1 = until Esc/close)
    render::RenderAPI renderer = render::RenderAPI::OpenGL;
    bool viewer = true;  // orbit-viewer for --car (default on in interactive mode)
    std::string car = "PUNTO";
    std::string
        texture;  // viewer texture mode: "" = per-part auto, "NONE" = clay, else forced substring
    bool damage = false;          // viewer: include DAMAGE* variant parts (off = clean body)
    bool track = false;           // static track viewer instead of the car viewer
    bool drive = false;           // drive mode: track + car under arcade physics
    bool race = false;            // race mode: countdown + checkpoints/laps on L2RA.BUN route
    int raceLaps = 2;             // race mode: laps to complete
    int raceTraffic = 6;          // race mode: kinematic traffic cars on the route
    bool frontend = false;        // start in the data-driven frontend (menus)
    std::string startScreen;      // frontend dev: initial screen override
    bool forceNameEntry = false;  // frontend dev: open name entry immediately
    float camDist = 0.0f;         // camera distance override (0 = mode default)
    float camPitch = -1.0f;       // camera pitch override (-1 = mode default)
    bool hasCamTarget = false;
    float camTargetX = 0.0f, camTargetY = 0.0f;
    std::string screenshot;  // write PNG on exit (needs GL renderer)
};

// Returns false on bad arguments; usageText then holds the help string.
bool parseArgs(const std::vector<std::string>& args, AppConfig& config, std::string& usageText);

// Explicit option, $OPENNFSMW_GAME_DIR, ./game, <exe>/game, <exe>/../game —
// first existing directory wins; empty string if none.
std::string findGameDir(const AppConfig& config, const std::string& argv0);

class App {
   public:
    int run(const AppConfig& config, const std::string& argv0);
};

}  // namespace nfsmw::app
