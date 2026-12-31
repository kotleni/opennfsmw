// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <memory>
#include <platform/window.hpp>
#include <string>
#include <vector>

namespace nfsmw::debugui {

struct DebugSettings {
    core::Color clearColor{0.42f, 0.60f, 0.82f, 1.0f};
    bool showDemo = false;
    bool wireframe = false;
    core::Color tint{0.72f, 0.74f, 0.78f, 1.0f};  // paint tint multiplied into sampled textures
    // Transient per-frame requests produced by the archive browser.
    bool openArchiveRequested = false;
    std::string archivePath;
    bool extractEntryRequested = false;
    int archiveSelected = -1;
};

struct ArchiveEntryView {
    std::string name;
    std::uint64_t size = 0;
    std::uint32_t typeId = 0;
};

// Snapshot of the currently open archive, owned by the app layer.
struct ArchiveBrowserModel {
    std::string path;
    std::string format;
    std::vector<ArchiveEntryView> entries;
    std::string status;
    int selected = -1;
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
    const ArchiveBrowserModel* archive = nullptr;  // borrowed, owned by app
    bool viewerActive = false;
    bool driveActive = false;
    float driveSpeedKmh = 0.0f;
    int driveGear = 0;
    float driveRpm = 0.0f;
    core::Vec3 drivePosition{};
    core::Vec3 driveVelocity{};
    float driveYawDeg = 0.0f;
    std::string viewerCar;
    std::uint64_t viewerParts = 0;
    std::uint64_t viewerVerts = 0;
    std::uint64_t viewerTris = 0;
    float camYaw = 0, camPitch = 0, camDist = 0;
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
