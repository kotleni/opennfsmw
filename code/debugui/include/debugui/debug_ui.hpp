// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <memory>
#include <platform/window.hpp>
#include <string>

namespace nfsmw::debugui {

struct DebugSettings {
    core::Color clearColor{0.06f, 0.06f, 0.10f, 1.0f};
    bool showDemo = false;
};

// Plain-data snapshot for the panels; keeps debug-ui decoupled from
// render/audio/game internals.
struct DebugFrameInfo {
    float fps = 0.0f;
    double frameMs = 0.0;
    std::string rendererName;
    std::uint64_t frames = 0;
    bool audioReady = false;
    float audioVolume = 1.0f;
    std::uint64_t audioPlays = 0;
    std::string gameDir;
    std::uint64_t payloadFiles = 0;
    std::uint64_t simTicks = 0;
};

class DebugUI {
   public:
    virtual ~DebugUI() = default;
    virtual bool init(platform::IWindow& window) = 0;
    virtual void shutdown() = 0;
    virtual void beginFrame() = 0;
    virtual DebugSettings draw(const DebugFrameInfo& info) = 0;  // between beginFrame/render
    virtual void render() = 0;
};

std::unique_ptr<DebugUI> createImguiDebugUI();

}  // namespace nfsmw::debugui
