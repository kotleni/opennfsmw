// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend_backdrop.hpp>
#include <app/light_materials.hpp>
#include <assets/geometry.hpp>
#include <assets/texture.hpp>
#include <cmath>
#include <core/log.hpp>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace nfsmw::app {
namespace {

float envFloat(const char* name, float fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    char* end = nullptr;
    float f = std::strtof(v, &end);
    return end != v ? f : fallback;
}

float deg2rad(float d) { return d * 0.0174532925f; }

core::Vec3 rotZ(const core::Vec3& v, float rad) {
    float c = std::cos(rad), s = std::sin(rad);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

std::string normalizeKey(const std::string& name) {
    std::string out;
    for (char ch : name) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 'a' && c <= 'z') out += static_cast<char>(c);
        if (c >= 'A' && c <= 'Z') out += static_cast<char>(c - 'A' + 'a');
        if (c >= '0' && c <= '9') out += static_cast<char>(c);
    }
    return out;
}

bool contains(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

// FE_ATTRIB angle pose fields (layout offsets): fov @36, lookat
// @44/48/52, orbit azimuth @60, roll @68, orbit radius @80,
// elevation @84 stored in tenths of a degree (raw range +-180 fits
// +-18deg elevations; verified by screenshots). @28/@32/@72 are
// entry->final transition params, not pose.
const std::unordered_map<std::string, FrontendBackdrop::Cam>& angleTable() {
    static const std::unordered_map<std::string, FrontendBackdrop::Cam> table = {

        {"angle3", {55, 1.2, -0.3, 0.3, 97.7, 7.3, 5.5, -3}},
        {"angle4_d", {49, -1.7, 0, 0.4, 101.6, 0, 6, -75}},
        {"angle4_a", {45, 0, 0, 0.8, 95.8, 0, 7, 99}},
        {"angle4_c", {49, 0.3, 0, 0.9, 98.7, 0, 6, 12}},
        {"angle10", {65, -0.2, -0.5, 0.3, 97.3, 16, 4.25, 110}},
        {"angle19", {49, 1.3, 1.8, -1.2, 108.8, 0, 7, 0}},
        {"angle_carlot_car_select", {49, 0.7, 0, 0.8, 97.3, 1, 6, -116}},
        {"angle_carlot_showcase", {49, 0, 0, 1, 98.7, 0, 7, 70}},
        {"angle13", {55, 1, -0.6, 0.5, 94.4, 20.3, 5.5, -6}},
        {"angle_backroom_main", {70, -2.2, 0.3, 0.9, 98.7, 21.8, 6, 110}},
        {"angle_entry_career_safehouse", {55, 2.3, -0.3, 1, 94.4, -13.1, 9, -58}},
        {"angle_career_manager", {65, 1.2, -1.3, 0.5, 95.8, 24.7, 4.5, 64}},
        {"angle2_b", {55, 1.3, -0.3, 0.2, 103.1, -18.9, 6, -180}},
        {"angle_challengeseries", {40, 3.7, 0.6, 1.6, 101.6, 0, 4, 180}},
        {"angle21", {65, 1.1, -2.6, 0.6, 106, 0, 6, -46}},
        {"angle20", {49, -5, -0.7, 1.1, 104.5, -17.4, 6, 21}},
        {"angles_bounty", {65, 1.5, -3.7, -2.6, 116.1, 0, 7, 99}},
        {"angle_racesheet", {55, -0.6, -0.6, -0.7, 101.6, 20.3, 5, -41}},
        {"angle16", {65, -2.7, -1, 0.1, 98.7, 0, 5, 180}},
        {"angle1", {40, 2.4, 1, 0.6, 92.9, 0, 6, -81}},
        {"angle1_a", {55, 0.5, 0.2, 0.7, 92.9, -14.5, 4.25, 105}},
        {"angle26", {65, -5, -2.6, 2.6, 98.7, -16, 5, -75}},
        {"angle99", {60, -0.2, -1.9, 0.6, 98.4, 0, 4, 118}},
        {"angle5", {18, -0.172, 5, 0.172, 97.3, 1.5, 3.5, 48}},
        {"angle94", {60, 1.8, -0.3, 1.5, 95.8, 5.8, 22, -41}},
    };
    return table;
}

render::TextureFormat toRenderFormat(assets::TextureFormat fmt) {
    switch (fmt) {
        case assets::TextureFormat::Dxt1:
            return render::TextureFormat::Dxt1;
        case assets::TextureFormat::Dxt3:
            return render::TextureFormat::Dxt3;
        case assets::TextureFormat::Rgba8:
            return render::TextureFormat::Rgba8;
        default:
            return render::TextureFormat::Dxt5;
    }
}

std::uint64_t uploadTexture(render::IRenderer& renderer, assets::DecodedTexture& tex) {
    render::TextureData data;
    data.width = tex.width;
    data.height = tex.height;
    data.format = toRenderFormat(tex.format);
    data.hasAlpha = tex.format != assets::TextureFormat::Dxt1;
    data.pixels = std::move(tex.pixels);
    return renderer.uploadTexture(data);
}

}  // namespace

void FrontendBackdrop::attach(fs::IFileSystem& fs, render::IRenderer& renderer) {
    fs_ = &fs;
    renderer_ = &renderer;
}

FrontendBackdrop::Cam FrontendBackdrop::camForScreen(const std::string& screenName,
                                                     std::string& platformPath) {
    // Screen (.fng) -> FE_ATTRIB screen collection -> cam_angle, and the
    // platform stage for that area (FE_ATTRIB names no platform file, so
    // the stage is chosen by area convention). See BACKDROPS_REPORT.md.
    const std::string key = normalizeKey(screenName);
    std::string angle = "angle3";
    platformPath = "FRONTEND/PLATFORMS/PlatformCrib.BIN";
    if (contains(key, "backroom")) {
        platformPath = "FRONTEND/PLATFORMS/CUSTOMIZATION_SHOP_BACKROOM.BIN";
        angle = "angle_backroom_main";
    } else if (contains(key, "customize")) {
        platformPath = "FRONTEND/PLATFORMS/CUSTOMIZATION_SHOP.BIN";
        angle = contains(key, "showcase") ? "angle4_a" : "angle13";
    } else if (contains(key, "shoppingcart")) {
        platformPath = "FRONTEND/PLATFORMS/CAR_LOT.BIN";
        angle = "angle_carlot_car_select";
    } else if (contains(key, "carlot")) {
        platformPath = "FRONTEND/PLATFORMS/CAR_LOT.BIN";
        angle = contains(key, "showcase") ? "angle_carlot_showcase" : "angle_carlot_car_select";
    } else if (contains(key, "carselect") || contains(key, "carlot") ||
               (contains(key, "car") && contains(key, "select"))) {
        platformPath = "FRONTEND/PLATFORMS/CAR_LOT.BIN";
        angle = "angle_carlot_car_select";
    } else if (contains(key, "garage")) {
        platformPath = "FRONTEND/PLATFORMS/CAREER_SAFEHOUSE.BIN";
        angle = "angle4_d";  // career_car_select
    } else if (contains(key, "mycars")) {
        platformPath = "FRONTEND/PLATFORMS/CAREER_SAFEHOUSE.BIN";
        angle = "angle19";  // mycarsmanager
    } else if (contains(key, "milestones")) {
        platformPath = "FRONTEND/PLATFORMS/CAREER_SAFEHOUSE.BIN";
        angle = "angle21";  // career_safehousemilestones
    } else if (contains(key, "safehouse")) {
        platformPath = "FRONTEND/PLATFORMS/CAREER_SAFEHOUSE.BIN";
        angle = "angle10";  // career_mainmenu_sub
    } else if (contains(key, "rapsheet")) {
        platformPath = "FRONTEND/PLATFORMS/CAREER_SAFEHOUSE.BIN";
        angle = "angle_racesheet";
    } else if (contains(key, "showcase")) {
        angle = "angle4_a";
    } else if (contains(key, "challenge")) {
        angle = "angle_challengeseries";
    } else if (contains(key, "credits")) {
        angle = "angle94";
    } else if (contains(key, "options")) {
        angle = "angle5";
    } else if (contains(key, "mainmenu")) {
        angle = "angle3";  // mainmenu -> angle3 on PlatformCrib
    }
    const char* forced = std::getenv("FE_BD_PLATFORM");
    if (forced && *forced) platformPath = forced;
    auto it = angleTable().find(angle);
    return it != angleTable().end() ? it->second : Cam{};
}

const FrontendBackdrop::Stage* FrontendBackdrop::ensureStage(const std::string& platformPath) {
    auto cached = stages_.find(platformPath);
    if (cached != stages_.end()) return &cached->second;
    if (stageFailed_.count(platformPath) || !fs_ || !renderer_) return nullptr;
    auto arch = fs::openArchive(*fs_, platformPath);
    if (!arch) {
        core::logError(std::format("backdrop: cannot open {}", platformPath));
        stageFailed_.insert(platformPath);
        return nullptr;
    }
    auto model = assets::parseGeometry(*arch, "backdrop");
    if (!model) {
        core::logError("backdrop: no platform geometry parsed");
        stageFailed_.insert(platformPath);
        return nullptr;
    }
    Stage stage;
    std::vector<assets::GeometryPart> parts;
    for (auto& part : model->parts) {
        if (part.name.find("BACKDROP") == std::string::npos) continue;
        if (part.name.find("CAST_SHADOW_MAP") != std::string::npos) continue;
        // Skip giant skybox/shell parts (CURRGEN sphere): clear colour covers sky.
        core::Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        for (const core::Vec3& v : part.positions) {
            mn = {std::min(mn.x, v.x), std::min(mn.y, v.y), std::min(mn.z, v.z)};
            mx = {std::max(mx.x, v.x), std::max(mx.y, v.y), std::max(mx.z, v.z)};
        }
        float diag = std::sqrt((mx.x - mn.x) * (mx.x - mn.x) + (mx.y - mn.y) * (mx.y - mn.y) +
                               (mx.z - mn.z) * (mx.z - mn.z));
        if (diag > 250.0f) continue;
        parts.push_back(std::move(part));
    }
    model.reset();
    if (parts.empty()) {
        core::logWarn(std::format("backdrop: no BACKDROP parts in {}", platformPath));
        stageFailed_.insert(platformPath);
        return nullptr;
    }
    // Upload only textures the stage parts reference.
    std::unordered_set<std::uint32_t> needed;
    for (const auto& part : parts) {
        if (part.diffuseHash) needed.insert(part.diffuseHash);
        for (std::uint32_t h : part.textureHashes) needed.insert(h);
    }
    auto lightMats = loadLightMaterials(*fs_);
    std::map<std::uint32_t, std::uint64_t> texByHash;
    for (assets::DecodedTexture& tex : assets::parseTextures(*arch)) {
        if (!needed.count(tex.hash)) continue;
        std::uint64_t id = uploadTexture(*renderer_, tex);
        if (!texByHash.count(tex.hash)) texByHash[tex.hash] = id;
    }
    for (const auto& part : parts) {
        std::uint64_t textureId = 0;
        if (part.diffuseHash) {
            if (auto it = texByHash.find(part.diffuseHash); it != texByHash.end())
                textureId = it->second;
        }
        if (textureId == 0) {
            for (std::uint32_t h : part.textureHashes) {
                if (auto it = texByHash.find(h); it != texByHash.end()) {
                    textureId = it->second;
                    break;
                }
            }
        }
        render::MeshData mesh;
        mesh.positions = part.positions;
        mesh.normals = part.normals;
        mesh.uvs = part.uvs;
        mesh.colors = part.colors;
        mesh.colorAlphas = part.colorAlphas;
        mesh.indices = part.indices;
        mesh.effectId = static_cast<int>(part.effectId);
        if (part.lightMaterialHash != 0) {
            if (auto it = lightMats.find(part.lightMaterialHash); it != lightMats.end())
                mesh.material = it->second;
        }
        std::uint64_t nId = 0, sId = 0;
        if (part.effectId == 1 || part.effectId == 3) {
            size_t d = static_cast<size_t>(part.diffuseSlot);
            if (d + 2 < part.textureHashes.size()) {
                if (auto it = texByHash.find(part.textureHashes[d + 2]); it != texByHash.end())
                    nId = it->second;
            }
            if (d + 1 < part.textureHashes.size()) {
                if (auto it = texByHash.find(part.textureHashes[d + 1]); it != texByHash.end())
                    sId = it->second;
            }
        }
        mesh.tangents = part.tangents;
        mesh.uvs1 = part.uvs1;
        stage.parts.push_back({renderer_->uploadMesh(mesh), textureId, nId, sId});
    }
    core::logInfo(std::format("backdrop: platform {} stage parts={} textures={}", platformPath,
                              stage.parts.size(), texByHash.size()));
    return &stages_.emplace(platformPath, std::move(stage)).first->second;
}

void FrontendBackdrop::renderForScreen(render::IRenderer& renderer, const std::string& screenName,
                                       const std::string& carName, int windowW, int windowH) {
    if (!fs_ || !renderer_) return;
    if (!carPoseInit_) {
        carPoseInit_ = true;
        carPos_ = {envFloat("FE_BD_X", 0.0f), envFloat("FE_BD_Y", 0.0f), envFloat("FE_BD_Z", 0.0f)};
        carYaw_ = deg2rad(envFloat("FE_CAR_YAW", 132.7f));
    }
    std::string platformPath;
    const Cam cam = camForScreen(screenName, platformPath);
    const Stage* stage = ensureStage(platformPath);
    const CarAssets* car = ensureCar(carName);
    if ((!stage || stage->parts.empty()) && (!car || !car->ok)) return;

    float aspect =
        windowH > 0 ? static_cast<float>(windowW) / static_cast<float>(windowH) : 1.7778f;
    float fov = deg2rad(envFloat("FE_CAM_FOV", cam.fov));
    float roll = deg2rad(envFloat("FE_CAM_ROLL", cam.roll));
    core::Vec3 lookOffset{cam.lookX, cam.lookY, cam.lookZ};
    const char* lookEnvX = std::getenv("FE_CAM_LOOKX");
    if (lookEnvX && *lookEnvX) lookOffset.x = envFloat("FE_CAM_LOOKX", cam.lookX);
    if (const char* v = std::getenv("FE_CAM_LOOKY"); v && *v)
        lookOffset.y = envFloat("FE_CAM_LOOKY", cam.lookY);
    if (const char* v = std::getenv("FE_CAM_LOOKZ"); v && *v)
        lookOffset.z = envFloat("FE_CAM_LOOKZ", cam.lookZ);
    core::Vec3 target = carPos_ + rotZ(lookOffset, carYaw_) + core::Vec3{0, 0, 0.35f};
    core::Vec3 eye;
    const char* modeEnv = std::getenv("FE_CAM_MODE");
    if (modeEnv && std::strcmp(modeEnv, "linear") == 0) {
        float dist = envFloat("FE_CAM_DIST", 7.0f);
        float camH = envFloat("FE_CAM_H", 0.55f);
        float camYawRel = deg2rad(envFloat("FE_CAM_YAW", -32.0f));
        core::Vec3 camDir = rotZ({1, 0, 0}, carYaw_ + camYawRel);
        eye = carPos_ + camDir * dist + core::Vec3{0, 0, camH + 0.35f};
    } else {
        // Orbit camera from the screen's FE angle fields: azimuth @60,
        // elevation @84, radius @80 (env-tunable FE_CAM_AZ/EL/R/DIST).
        float az = deg2rad(envFloat("FE_CAM_AZ", cam.azimuth));
        float el = deg2rad(envFloat("FE_CAM_EL", cam.elevation * 0.1f));
        float r = envFloat("FE_CAM_DIST", envFloat("FE_CAM_R", cam.radius));
        core::Vec3 dir{std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el)};
        eye = target + dir * r;
    }
    core::Vec3 fwd = target - eye;
    float fl = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
    if (fl > 1e-6f) fwd = fwd * (1.0f / fl);
    core::Vec3 right{fwd.y, -fwd.x, 0.0f};
    float rl = std::sqrt(right.x * right.x + right.y * right.y);
    if (rl > 1e-6f) right = right * (1.0f / rl);
    core::Vec3 up0{right.y * fwd.z - right.z * fwd.y, right.z * fwd.x - right.x * fwd.z,
                   right.x * fwd.y - right.y * fwd.x};
    core::Vec3 up = up0 * std::cos(roll) + right * std::sin(roll);
    core::Mat4 view = core::Mat4::lookAt(eye, target, up);
    core::Mat4 proj = core::Mat4::perspective(fov, aspect, 0.1f, 800.0f);
    renderer.setTint({1, 1, 1});
    renderer.setWireframe(false);
    auto drawParts = [&](const std::vector<BackdropPart>& parts) {
        for (const auto& part : parts) {
            const std::uint64_t& mesh = part.mesh;
            const std::uint64_t& tex = part.texture;
            renderer.setShadowStrength(0.0f);
            renderer.setLightRig(frontendLightRig());
            renderer.setAtmosphere(sharedAtmosphere(*fs_, defaultSunDir()));
            renderer.setMatrices(view, proj, core::Mat4::identity());
            renderer.bindTexture(tex);
            renderer.bindNormalTexture(part.normalTexture);
            renderer.bindSpecularTexture(part.specularTexture);
            renderer.drawMesh(mesh);
        }
    };
    if (stage) drawParts(stage->parts);
    if (car && car->ok) {
        drawParts(car->parts);
        if (car->shadowMesh != 0) {
            renderer.setMatrices(view, proj, core::Mat4::identity());
            renderer.bindTexture(0);
            renderer.drawMesh(car->shadowMesh);
        }
    }
}

}  // namespace nfsmw::app
