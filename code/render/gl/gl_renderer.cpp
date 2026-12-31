// SPDX-License-Identifier: GPL-2.0-only
#include "gl_renderer.hpp"

#include <GL/gl.h>

#include <core/log.hpp>
#include <format>

namespace nfsmw::render {

bool GlRenderer::init(const RendererDesc& desc) {
    width_ = desc.width;
    height_ = desc.height;
    stats_ = {};
    stats_.name = "opengl";
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    core::logInfo(
        std::format("gl renderer: {} | {}", renderer ? renderer : "?", version ? version : "?"));
    if (width_ > 0 && height_ > 0) glViewport(0, 0, width_, height_);
    return true;
}

void GlRenderer::shutdown() {}

void GlRenderer::beginFrame() { ++stats_.frames; }

void GlRenderer::endFrame() {}

void GlRenderer::resize(int width, int height) {
    width_ = width;
    height_ = height;
    if (width_ > 0 && height_ > 0) glViewport(0, 0, width_, height_);
}

void GlRenderer::clear(const core::Color& color) {
    glClearColor(color.r, color.g, color.b, color.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    ++stats_.clears;
}

RendererStats GlRenderer::stats() const { return stats_; }

}  // namespace nfsmw::render
