// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace nfsmw::render {

// Per-material ramp parameters (derived min/range form). Used by the
// Car/GlossyWindow families; ignored by legacy/world families.
struct MaterialParams {
    core::Vec3 diffuseMin{0, 0, 0};
    core::Vec3 diffuseRange{0, 0, 0};
    float alphaMin = 1.0f;
    float alphaRange = 0.0f;
    core::Vec3 specularMin{0, 0, 0};
    core::Vec3 specularRange{0, 0, 0};
    float specularPower = 1.0f;
    float envMin = 0.0f;    // env ramps read only the first authored channel
    float envRange = 0.0f;
    float envPower = 1.0f;
    core::Vec3 emissive{};  // added to rgb x diffuse tex (family 4/5)
    bool hasParams = false;
};

// Material families by original effect index; -1 = legacy (frontend).
enum MaterialFamily : int {
    FamilyLegacy = -1,
    FamilyWorld = 0,
    FamilyWorldReflect = 1,
    FamilyWorldBone = 2,
    FamilyWorldNormalMap = 3,
    FamilyCar = 4,
    FamilyGlossyWindow = 5,
    FamilyTree = 6,
    FamilyWorldMin = 7,
    FamilyWorldNoFog = 8,
    FamilyWorldPrelit = 17,
    FamilySky = 19,
};

// Backend-agnostic geometry handed to IRenderer::uploadMesh.
struct MeshData {
    std::vector<core::Vec3> positions;
    std::vector<core::Vec3> normals;
    std::vector<core::Vec2> uvs;
    std::vector<core::Vec3> colors;
    std::vector<core::Vec2> uvs1;            // optional second UV set
    std::vector<core::Vec4> tangents;        // optional (xyz tangent, w handedness)
    std::vector<float> colorAlphas;  // optional, per-vertex D3DCOLOR alpha
    std::vector<std::uint32_t> indices;  // empty = non-indexed triangle soup
    bool transparent = false;
    bool alphaCutout = false;  // discard texels at/below cutout alpha, keep opaque depth
    float opacity = 1.0f;  // multiplies sampled alpha (frontend SA alpha)
    int effectId = FamilyLegacy;  // >=0 selects an original material family
    MaterialParams material{};
};

enum class TextureFormat { Rgba8, Dxt1, Dxt3, Dxt5 };

struct TextureData {
    int width = 0;
    int height = 0;
    TextureFormat format = TextureFormat::Rgba8;
    bool hasAlpha = false;
    std::vector<std::byte> pixels;
};

struct FrameCapture {
    int width = 0;
    int height = 0;
    std::vector<std::byte> rgba;  // bottom-up rows, as read from the framebuffer
};

}  // namespace nfsmw::render
