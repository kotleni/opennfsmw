// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <assets/vpak.hpp>
#include <cstdint>
#include <cstdlib>
#include <fs/file_system.hpp>
#include <render/mesh.hpp>
#include <render/renderer.hpp>
#include <unordered_map>

namespace nfsmw::app {

// LightMaterials records (chunk 0x00135200 in GLOBAL/GlobalB.lzc),
// keyed by material name hash. Each record carries authored ramp
// scales/colours; min/range derivation matches the original setup.
std::unordered_map<std::uint32_t, render::MaterialParams> loadLightMaterials(fs::IFileSystem& fs);

// Paint material from the chosen paint colour (authored scales from
// the stock metallic-paint record family).
render::MaterialParams paintMaterialParams(const core::Vec3& paintRgb);

// Windshield glass defaults (authored windshield record pattern).
render::MaterialParams glassMaterialParams();

// Flat diffuse defaults for car-family groups without a record.
render::MaterialParams defaultCarMaterialParams();

// Frontend (world-space) three-light rig.
render::LightRig frontendLightRig();

// Gameplay sun-relative rig for a sun direction (towards the sun).
render::LightRig gameplayLightRig(const core::Vec3& sunDir);

// Default midday sun direction (time-of-day curve at its midpoint).
core::Vec3 defaultSunDir();
// Sun direction for a time-of-day phase p in [0,1] on the recovered
// sun curve (constants a=3.28, b=0.5; p=0.5 midday, p=1.0 sunset).
core::Vec3 sunDirForPhase(float phase);

// Process-wide cached atmosphere for the dusk_sunny preset.
render::Atmosphere sharedAtmosphere(fs::IFileSystem& fs, const core::Vec3& sunDir);

struct ShadowCamera {
    core::Mat4 view{};
    core::Mat4 proj{};
};

// Sun shadow camera fitted to the view frustum (near 0.01/far 50
// fit defaults) plus the caster OBB corners, following the
// original fit algorithm's basis/bounds computation; executed as
// a tight orthographic box in the fitted light frame (the
// original perspective fit is a documented deviation).
ShadowCamera shadowCameraFitted(const core::Mat4& view, const core::Mat4& proj,
                                const core::Vec3& sunDir, const core::Mat4& obbModel,
                                const core::Vec3& obbLocalCenter, const core::Vec3& obbHalf);

// Road dampness from NFSMW_ROAD_WET (0 = dry, the settled default).
inline float roadWetFromEnv() {
    const char* e = std::getenv("NFSMW_ROAD_WET");
    if (!e) return 0.0f;
    float v = std::strtof(e, nullptr);
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

// Cached visual-treatment preset (post grade defaults).
assets::VisualTreatment sharedVisualTreatment(fs::IFileSystem& fs);

// Screen-filter gain/vignette texture (hash 0x968775E8) uploaded, or 0.
std::uint64_t loadGainMapTexture(fs::IFileSystem& fs, render::IRenderer& renderer);

// Builds renderer atmosphere state from a time-of-day preset.
render::Atmosphere buildAtmosphere(const assets::TimeOfDayPreset& preset, const core::Vec3& sunDir);

}  // namespace nfsmw::app
