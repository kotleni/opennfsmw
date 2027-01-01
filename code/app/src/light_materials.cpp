// SPDX-License-Identifier: GPL-2.0-only
#include <app/light_materials.hpp>

#include <assets/texture.hpp>

#include <algorithm>
#include <cmath>
#include <core/log.hpp>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <fs/archive.hpp>

namespace nfsmw::app {
namespace {

std::uint32_t rd32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}
float rdf(const std::vector<std::byte>& d, size_t off) {
    std::uint32_t u = rd32(d, off);
    float f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

core::Vec3 sphericalDir(float azimuthDeg, float polarDeg) {
    constexpr float kDeg = 0.017453292f;
    float az = azimuthDeg * kDeg;
    float pol = polarDeg * kDeg;
    return {std::sin(pol) * std::cos(az), std::sin(pol) * std::sin(az), std::cos(pol)};
}

}  // namespace

std::unordered_map<std::uint32_t, render::MaterialParams> loadLightMaterials(fs::IFileSystem& fs) {
    std::unordered_map<std::uint32_t, render::MaterialParams> out;
    auto arch = fs::openArchive(fs, "GLOBAL/GlobalB.lzc");
    if (!arch) return out;
    for (size_t i = 0; i < arch->entries().size(); ++i) {
        if ((arch->entries()[i].typeId & 0x7fffffffu) != 0x00135200) continue;
        auto blob = arch->read(i);
        if (!blob || blob->size() < 168) continue;
        const std::vector<std::byte>& d = *blob;
        auto F = [&](int k) { return rdf(d, 0x30 + static_cast<size_t>(k) * 4); };
        render::MaterialParams p;
        // Float layout: DiffMinScale, DiffMinRGB, DiffMaxScale, DiffMaxRGB,
        // DiffMinA, DiffMaxA, SpecPower, SpecMinScale, SpecMinRGB,
        // SpecMaxScale, SpecMaxRGB, EnvPower, EnvMinScale, EnvMinRGB,
        // EnvMaxScale, EnvMaxRGB, MetallicScale, SpecularHotSpot.
        core::Vec3 dMin{F(0) * F(1), F(0) * F(2), F(0) * F(3)};
        core::Vec3 dMax{F(4) * F(5), F(4) * F(6), F(4) * F(7)};
        p.diffuseMin = dMin;
        p.diffuseRange = {dMax.x - dMin.x, dMax.y - dMin.y, dMax.z - dMin.z};
        p.alphaMin = F(8);
        p.alphaRange = (F(9) - F(8)) * 0.25f;
        p.specularPower = F(10);
        core::Vec3 sMin{F(11) * F(12), F(11) * F(13), F(11) * F(14)};
        core::Vec3 sMax{F(15) * F(16), F(15) * F(17), F(15) * F(18)};
        p.specularMin = sMin;
        p.specularRange = {sMax.x - sMin.x, sMax.y - sMin.y, sMax.z - sMin.z};
        p.envPower = F(19);
        p.envMin = F(20) * F(21);
        p.envRange = F(24) * F(25) - p.envMin;
        p.hasParams = true;
        std::uint32_t hash = rd32(d, 0x0C);
        if (!out.count(hash)) out[hash] = p;
    }
    return out;
}

render::MaterialParams paintMaterialParams(const core::Vec3& paintRgb) {
    render::MaterialParams p;
    p.diffuseMin = {paintRgb.x * 0.75f, paintRgb.y * 0.75f, paintRgb.z * 0.75f};
    p.diffuseRange = {paintRgb.x * 0.25f, paintRgb.y * 0.25f, paintRgb.z * 0.25f};
    p.alphaMin = 1.0f;
    p.alphaRange = 0.0f;
    p.specularMin = {0.35f, 0.35f, 0.35f};
    p.specularRange = {-0.25f, -0.25f, -0.25f};
    p.specularPower = 3.0f;
    // Sharper fresnel: reflections concentrate at grazing angles
    // instead of washing the facing diffuse salmon.
    p.envMin = 1.4f;
    p.envRange = -1.1f;
    p.envPower = 1.0f;
    p.hasParams = true;
    return p;
}

render::MaterialParams glassMaterialParams() {
    render::MaterialParams p;
    p.diffuseMin = {0.10f, 0.13f, 0.18f};
    p.diffuseRange = {0.08f, 0.08f, 0.08f};
    p.alphaMin = 0.55f;
    p.alphaRange = 0.0f;
    p.specularMin = {0.2f, 0.2f, 0.2f};
    p.specularRange = {0.3f, 0.3f, 0.3f};
    p.specularPower = 4.0f;
    p.envMin = 5.0f;
    p.envRange = -4.2f;
    p.envPower = 1.2f;
    p.hasParams = true;
    return p;
}

render::MaterialParams defaultCarMaterialParams() {
    render::MaterialParams p;
    p.diffuseMin = {0.8f, 0.8f, 0.8f};
    p.diffuseRange = {0.2f, 0.2f, 0.2f};
    p.alphaMin = 1.0f;
    p.specularMin = {0.1f, 0.1f, 0.1f};
    p.specularRange = {0.1f, 0.1f, 0.1f};
    p.specularPower = 2.0f;
    p.hasParams = true;
    return p;
}

render::LightRig frontendLightRig() {
    render::LightRig rig;
    const struct {
        float theta, phi;
        core::Vec3 rgb;
        float intensity;
    } entries[3] = {{90, 48, {1, 1, 0.95f}, 0.98f},
                    {134, 185, {0.83f, 0.83f, 1}, 0.50f},
                    {27, 175, {0.83f, 0.83f, 1}, 0.35f}};
    for (int i = 0; i < 3; ++i) {
        rig.dir[i] = sphericalDir(entries[i].theta + 180.0f, 90.0f - entries[i].phi).normalized();
        rig.color[i] = {entries[i].rgb.x * entries[i].intensity,
                        entries[i].rgb.y * entries[i].intensity,
                        entries[i].rgb.z * entries[i].intensity};
    }
    return rig;
}

core::Vec3 sunDirForPhase(float phase) {
    // Recovered sun curve: q = clamp(p, 0.05, 0.95), theta =
    // (q - 0.5) * pi, V = cos(theta) * (sin a sin b, cos a sin b,
    // cos b) + sin(theta) * (cos a, sin a, 0), a = 3.28, b = 0.5.
    // At theta = 0 (p = 0.5, Midday) this is the midday point.
    constexpr float a = 3.28f, b = 0.5f;
    float q = std::clamp(phase, 0.05f, 0.95f);
    float theta = (q - 0.5f) * std::numbers::pi_v<float>;
    float ct = std::cos(theta), st = std::sin(theta);
    core::Vec3 v{ct * std::sin(a) * std::sin(b) + st * std::cos(a),
                 ct * std::cos(a) * std::sin(b) + st * std::sin(a), ct * std::cos(b)};
    return v.normalized();
}

core::Vec3 defaultSunDir() {
    // Career-start scene runs at the Sunset phase (p = 1.0): sun just
    // south of due west at ~7.7 deg elevation, vector approximately
    // (-0.969, -0.206, 0.135).
    return sunDirForPhase(1.0f);
}

render::LightRig gameplayLightRig(const core::Vec3& sunDir) {
    render::LightRig rig;
    constexpr float kRadToDeg = 57.29578f;
    float azimuth = std::atan2(sunDir.y, sunDir.x) * kRadToDeg;
    float polar = std::acos(std::clamp(sunDir.z / std::max(sunDir.length(), 1e-6f), -1.0f, 1.0f)) *
                  kRadToDeg;
    const struct {
        float theta, phi;
        core::Vec3 rgb;
        float intensity;
    } entries[3] = {{0, 350, {0.85f, 0.90f, 1}, 0.83f},
                    {50, 220, {0.55f, 0.60f, 1}, 0.40f},
                    {310, 220, {0.65f, 0.70f, 1}, 0.45f}};
    for (int i = 0; i < 3; ++i) {
        rig.dir[i] =
            sphericalDir(azimuth + entries[i].theta + 180.0f, -polar - entries[i].phi).normalized();
        rig.color[i] = {entries[i].rgb.x * entries[i].intensity,
                        entries[i].rgb.y * entries[i].intensity,
                        entries[i].rgb.z * entries[i].intensity};
    }
    return rig;
}

namespace {

float lerpF(float a, float b, float t) { return a + (b - a) * t; }

// High/low preset blend: every field lerps between the sunny root
// and its dusk child (FogDistanceScale/CarSpecScale are equal across
// the dry pair, so they come out constant automatically).
assets::TimeOfDayPreset blendTodPresets(const assets::TimeOfDayPreset& hi,
                                        const assets::TimeOfDayPreset& lo, float t) {
    assets::TimeOfDayPreset out;
    auto lerp3 = [&](const std::array<float, 3>& a, const std::array<float, 3>& b,
                     std::array<float, 3>& dst) {
        for (int i = 0; i < 3; ++i) dst[static_cast<size_t>(i)] = lerpF(a[static_cast<size_t>(i)], b[static_cast<size_t>(i)], t);
    };
    lerp3(hi.ambient, lo.ambient, out.ambient);
    lerp3(hi.diffuse, lo.diffuse, out.diffuse);
    lerp3(hi.specular, lo.specular, out.specular);
    lerp3(hi.fogSky, lo.fogSky, out.fogSky);
    lerp3(hi.fogHaze, lo.fogHaze, out.fogHaze);
    out.fogSkyScale = lerpF(hi.fogSkyScale, lo.fogSkyScale, t);
    out.fogHazeScale = lerpF(hi.fogHazeScale, lo.fogHazeScale, t);
    out.fogSunFalloff = lerpF(hi.fogSunFalloff, lo.fogSunFalloff, t);
    out.fogDistanceScale = lerpF(hi.fogDistanceScale, lo.fogDistanceScale, t);
    out.fogInScatter = lerpF(hi.fogInScatter, lo.fogInScatter, t);
    out.carSpecScale = lerpF(hi.carSpecScale, lo.carSpecScale, t);
    out.found = true;
    return out;
}

// Dusk blend factor from sun height (recovered formula):
// 1 - 4 * (clamp(sunZ, 0.25, 0.5) - 0.25); sunZ >= 0.5 -> 0 (high
// sun), sunZ <= 0.25 -> 1 (low sun / sunset). NFSMW_DUSK overrides
// for tuning captures.
float duskFactorFor(const core::Vec3& sunDir) {
    float t = 1.0f - 4.0f * (std::clamp(sunDir.z, 0.25f, 0.5f) - 0.25f);
    if (const char* e = std::getenv("NFSMW_DUSK")) t = std::clamp(std::atof(e), 0.0, 1.0);
    return t;
}

}  // namespace

render::Atmosphere sharedAtmosphere(fs::IFileSystem& fs, const core::Vec3& sunDir) {
    static std::optional<render::Atmosphere> cached;
    if (!cached) {
        assets::TimeOfDayPreset preset;
        if (auto attr = fs.read("GLOBAL/attributes.bin")) {
            if (auto quad = assets::loadTimeOfDayQuad(*attr); quad.found) {
                float dusk = duskFactorFor(sunDir);
                // Cloud factor: no weather system yet, env-tunable
                // (NFSMW_CLOUD 0..1) for reference matching.
                float cloud = 0.0f;
                if (const char* e = std::getenv("NFSMW_CLOUD"))
                    cloud = std::clamp(static_cast<float>(std::atof(e)), 0.0f, 1.0f);
                auto dry = blendTodPresets(quad.sunny, quad.duskSunny, dusk);
                auto wet = blendTodPresets(quad.overcast, quad.duskOvercast, dusk);
                preset = blendTodPresets(dry, wet, cloud);
                core::logInfo(std::format("atmosphere: dusk {:.2f} cloud {:.2f}", dusk, cloud));
            } else {
                preset = assets::loadTimeOfDayPreset(*attr);
            }
        }
        cached = buildAtmosphere(preset, sunDir);
    }
    return *cached;
}

ShadowCamera shadowCameraFitted(const core::Mat4& view, const core::Mat4& proj,
                                const core::Vec3& sunDir, const core::Mat4& obbModel,
                                const core::Vec3& obbLocalCenter, const core::Vec3& obbHalf) {
    const auto& vm = view.m;
    auto transformPoint = [&](const core::Vec3& p) {
        return core::Vec3{vm[0] * p.x + vm[4] * p.y + vm[8] * p.z + vm[12],
                          vm[1] * p.x + vm[5] * p.y + vm[9] * p.z + vm[13],
                          vm[2] * p.x + vm[6] * p.y + vm[10] * p.z + vm[14]};
    };
    // View-space sun direction and the fit basis (r, d, u).
    core::Vec3 d{vm[0] * sunDir.x + vm[4] * sunDir.y + vm[8] * sunDir.z,
                 vm[1] * sunDir.x + vm[5] * sunDir.y + vm[9] * sunDir.z,
                 vm[2] * sunDir.x + vm[6] * sunDir.y + vm[10] * sunDir.z};
    d = d.normalized();
    core::Vec3 r = core::cross(d, core::Vec3{0, 0, 1});
    if (r.length() < 1e-4f) r = core::cross(d, core::Vec3{0, 1, 0});
    r = r.normalized();
    core::Vec3 u = core::cross(d, r).normalized();
    // Fit points: view frustum corners (0.01..50 defaults) + OBB corners.
    float tanHalf = proj.m[5] != 0.0f ? 1.0f / proj.m[5] : 1.0f;
    float aspect = proj.m[5] != 0.0f && proj.m[0] != 0.0f ? proj.m[5] / proj.m[0] : 1.0f;
    core::Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    auto addPointView = [&](const core::Vec3& pv) {
        core::Vec3 b{core::dot(r, pv), core::dot(d, pv), core::dot(u, pv)};
        lo = {std::min(lo.x, b.x), std::min(lo.y, b.y), std::min(lo.z, b.z)};
        hi = {std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z)};
    };
    for (float dep : {0.01f, 50.0f})
        for (float sx : {-1.0f, 1.0f})
            for (float sy : {-1.0f, 1.0f})
                addPointView({sx * tanHalf * aspect * dep, sy * tanHalf * dep, -dep});
    for (float sx : {-1.0f, 1.0f})
        for (float sy : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f}) {
                core::Vec3 local{obbLocalCenter.x + sx * obbHalf.x, obbLocalCenter.y + sy * obbHalf.y,
                                 obbLocalCenter.z + sz * obbHalf.z};
                core::Vec3 world{
                    obbModel.m[0] * local.x + obbModel.m[4] * local.y + obbModel.m[8] * local.z +
                        obbModel.m[12],
                    obbModel.m[1] * local.x + obbModel.m[5] * local.y + obbModel.m[9] * local.z +
                        obbModel.m[13],
                    obbModel.m[2] * local.x + obbModel.m[6] * local.y + obbModel.m[10] * local.z +
                        obbModel.m[14]};
                addPointView(transformPoint(world));
            }
    // World-space up axis (for ortho extents + light placement).
    core::Vec3 axisU{u.x * vm[0] + u.y * vm[1] + u.z * vm[2],
                     u.x * vm[4] + u.y * vm[5] + u.z * vm[6],
                     u.x * vm[8] + u.y * vm[9] + u.z * vm[10]};
    core::Vec3 camPos{-(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]),
                      -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]),
                      -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14])};
    core::Vec3 centerB{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    // B-frame centre back to world: B maps view->B; world = camPos + R*(B^T * centreB)
    core::Vec3 viewCenter{r.x * centerB.x + d.x * centerB.y + u.x * centerB.z,
                          r.y * centerB.x + d.y * centerB.y + u.y * centerB.z,
                          r.z * centerB.x + d.z * centerB.y + u.z * centerB.z};
    core::Vec3 centerWorld{
        camPos.x + vm[0] * viewCenter.x + vm[1] * viewCenter.y + vm[2] * viewCenter.z,
        camPos.y + vm[4] * viewCenter.x + vm[5] * viewCenter.y + vm[6] * viewCenter.z,
        camPos.z + vm[8] * viewCenter.x + vm[9] * viewCenter.y + vm[10] * viewCenter.z};
    float depthExtent = std::max(hi.y - lo.y, 1.0f);
    float pad = 2.0f;
    core::Vec3 lightPos = centerWorld + sunDir * (depthExtent * 0.5f + 10.0f);
    ShadowCamera sc;
    sc.view = core::Mat4::lookAt(lightPos, centerWorld, axisU);
    sc.proj = core::Mat4::orthographic(lo.x - centerB.x - pad, hi.x - centerB.x + pad,
                                       lo.z - centerB.z - pad, hi.z - centerB.z + pad, 1.0f,
                                       depthExtent + 20.0f);
    return sc;
}

assets::VisualTreatment sharedVisualTreatment(fs::IFileSystem& fs) {
    static std::optional<assets::VisualTreatment> cached;
    if (!cached) {
        assets::VisualTreatment vt;
        if (auto attr = fs.read("GLOBAL/attributes.bin")) vt = assets::loadVisualTreatment(*attr);
        cached = vt;
    }
    return *cached;
}

std::uint64_t loadGainMapTexture(fs::IFileSystem& fs, render::IRenderer& renderer) {
    for (assets::DecodedTexture& tex : assets::loadSharedCarTextures(fs)) {
        if (tex.hash != 0x968775E8u) continue;
        render::TextureData data;
        data.width = tex.width;
        data.height = tex.height;
        data.format = tex.format == assets::TextureFormat::Dxt1    ? render::TextureFormat::Dxt1
                      : tex.format == assets::TextureFormat::Dxt3  ? render::TextureFormat::Dxt3
                      : tex.format == assets::TextureFormat::Rgba8 ? render::TextureFormat::Rgba8
                                                                   : render::TextureFormat::Dxt5;
        data.pixels = std::move(tex.pixels);
        return renderer.uploadTexture(data);
    }
    return 0;
}

render::Atmosphere buildAtmosphere(const assets::TimeOfDayPreset& preset, const core::Vec3& sunDir) {
    render::Atmosphere atmo;
    if (!preset.found) {
        // Clear-day fallback (measured preset family values, with
        // the fog colour scales transformed like the found path).
        atmo.ambient = {0.56f, 0.56f, 0.40f};
        atmo.diffuse = {1.0f, 0.95f, 0.75f};
        atmo.specular = {0.81f, 0.69f, 0.46f};
        atmo.sunDir = sunDir;
        atmo.fogColor = {0.37f, 0.60f, 1.0f};
        atmo.fogExtinction = {9.9e-5f, 1.5e-4f, 2.4e-4f};
        atmo.fogRayleigh = {7.4e-5f, 1.19e-4f, 1.99e-4f};
        atmo.fogMie = {2.5e-5f, 3.1e-5f, 4.1e-5f};
        atmo.fogInScatter = 10.0f;
        atmo.fogDistanceScale = 4.0f;
        atmo.fogSunFalloff = 0.0f;
        atmo.carSpecScale = 1.0f;
        return atmo;
    }
    auto cap1 = [](float v) { return std::min(v, 1.0f); };
    auto envScale = [](const char* name, float fallback) {
        const char* e = std::getenv(name);
        return e ? static_cast<float>(std::atof(e)) : fallback;
    };
    // Ambient alpha is forced to 4.0 by the runtime lighting update
    // (NFSMW_AMB overrides the scale for tuning captures).
    float ambScale = envScale("NFSMW_AMB", 4.0f);
    atmo.ambient = {cap1(preset.ambient[0]) * ambScale, cap1(preset.ambient[1]) * ambScale,
                    cap1(preset.ambient[2]) * ambScale};
    // Diffuse passes through at unit scale (capped at 1.0); the
    // earlier 0.42 calibration was compensating for the misapplied
    // fog transform. NFSMW_DIFF overrides for tuning captures.
    float diffScale = envScale("NFSMW_DIFF", 1.0f);
    atmo.diffuse = {cap1(preset.diffuse[0]) * diffScale, cap1(preset.diffuse[1]) * diffScale,
                    cap1(preset.diffuse[2]) * diffScale};
    atmo.specular = {preset.specular[0], preset.specular[1], preset.specular[2]};
    atmo.sunDir = sunDir;
    atmo.fogColor = {preset.fogSky[0], preset.fogSky[1], preset.fogSky[2]};
    // The 0.01/0.0099 transform applies to the fog COLOUR scales,
    // not to FogDistanceScale (which reaches the shader raw):
    // f(s) = s*0.01*0.0099 + 0.0001 when s*0.01 > 0, else 0. The
    // +1e-4 floor keeps a whisper of Rayleigh at dusk (SkyScale
    // 0.001), which is what restores blue extinction there.
    auto fogScale = [](float s) { return s * 0.01f > 0.0f ? s * 0.01f * 0.0099f + 0.0001f : 0.0f; };
    float skyK = fogScale(preset.fogSkyScale);
    float hazeK = fogScale(preset.fogHazeScale);
    atmo.fogRayleigh = {preset.fogSky[0] * skyK, preset.fogSky[1] * skyK, preset.fogSky[2] * skyK};
    atmo.fogMie = {preset.fogHaze[0] * hazeK, preset.fogHaze[1] * hazeK, preset.fogHaze[2] * hazeK};
    atmo.fogExtinction = {atmo.fogRayleigh.x + atmo.fogMie.x, atmo.fogRayleigh.y + atmo.fogMie.y,
                          atmo.fogRayleigh.z + atmo.fogMie.z};
    atmo.fogInScatter = preset.fogInScatter;
    atmo.fogDistanceScale = preset.fogDistanceScale;
    atmo.fogSunFalloff = preset.fogSunFalloff;
    atmo.carSpecScale = preset.carSpecScale > 0.0f ? preset.carSpecScale : 1.0f;
    return atmo;
}

}  // namespace nfsmw::app
