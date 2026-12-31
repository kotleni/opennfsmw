// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <render/mesh.hpp>

namespace nfsmw::render {

// Vulkan joins later behind this same interface.
enum class RenderAPI { Null, OpenGL, Vulkan };

struct RendererDesc {
    RenderAPI api = RenderAPI::OpenGL;
    int width = 0;
    int height = 0;
};

struct RendererStats {
    std::uint64_t frames = 0;
    std::uint64_t clears = 0;
    std::uint64_t meshes = 0;
    std::uint64_t textures = 0;
    std::uint64_t drawCalls = 0;
    const char* name = "";
};

class IRenderer {
   public:
    virtual ~IRenderer() = default;
    virtual bool init(const RendererDesc& desc) = 0;
    virtual void shutdown() = 0;
    virtual void beginFrame() = 0;
    virtual void endFrame() = 0;
    virtual void resize(int width, int height) = 0;
    virtual void clear(const core::Color& color) = 0;
    virtual std::uint64_t uploadMesh(const MeshData& mesh) = 0;
    virtual void drawMesh(std::uint64_t meshId) = 0;
    virtual std::uint64_t uploadTexture(const TextureData& texture) = 0;
    virtual void bindTexture(std::uint64_t textureId) = 0;  // 0 = unbind
    virtual void setMatrices(const core::Mat4& view, const core::Mat4& projection,
                             const core::Mat4& model) = 0;
    virtual void setWireframe(bool enabled) = 0;
    virtual void setTint(const core::Vec3& tint) = 0;  // multiplies sampled texture color
    virtual std::optional<FrameCapture> captureFrame() = 0;
    virtual RendererStats stats() const = 0;
    virtual RenderAPI api() const = 0;
};

std::unique_ptr<IRenderer> createRenderer(RenderAPI api);

}  // namespace nfsmw::render
