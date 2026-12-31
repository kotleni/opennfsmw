// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace nfsmw::render {

// Backend-agnostic geometry handed to IRenderer::uploadMesh.
struct MeshData {
    std::vector<core::Vec3> positions;
    std::vector<core::Vec3> normals;
    std::vector<core::Vec2> uvs;
    std::vector<core::Vec3> colors;
    std::vector<std::uint32_t> indices;  // empty = non-indexed triangle soup
    bool transparent = false;
    float opacity = 1.0f;  // multiplies sampled alpha (frontend SA alpha)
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
