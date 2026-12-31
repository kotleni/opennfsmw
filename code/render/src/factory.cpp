// SPDX-License-Identifier: GPL-2.0-only
#include <core/log.hpp>
#include <render/renderer.hpp>

#include "../gl/gl_renderer.hpp"
#include "../null/null_renderer.hpp"

namespace nfsmw::render {

std::unique_ptr<IRenderer> createRenderer(RenderAPI api) {
    switch (api) {
        case RenderAPI::Null:
            return std::make_unique<NullRenderer>();
        case RenderAPI::OpenGL:
            return std::make_unique<GlRenderer>();
        case RenderAPI::Vulkan:
            core::logWarn("vulkan renderer not implemented yet, falling back to null");
            return std::make_unique<NullRenderer>();
    }
    return std::make_unique<NullRenderer>();
}

}  // namespace nfsmw::render
