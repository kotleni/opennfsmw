// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <core/math.hpp>
#include <cstdint>
#include <memory>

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
    virtual RendererStats stats() const = 0;
    virtual RenderAPI api() const = 0;
};

std::unique_ptr<IRenderer> createRenderer(RenderAPI api);

}  // namespace nfsmw::render
