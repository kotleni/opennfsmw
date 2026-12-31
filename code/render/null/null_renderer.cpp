// SPDX-License-Identifier: GPL-2.0-only
#include "null_renderer.hpp"

namespace nfsmw::render {

bool NullRenderer::init(const RendererDesc& desc) {
    width_ = desc.width;
    height_ = desc.height;
    stats_ = {};
    stats_.name = "null";
    return true;
}

void NullRenderer::shutdown() {}

void NullRenderer::beginFrame() { ++stats_.frames; }

void NullRenderer::endFrame() {}

void NullRenderer::resize(int width, int height) {
    width_ = width;
    height_ = height;
}

void NullRenderer::clear(const core::Color&) { ++stats_.clears; }

RendererStats NullRenderer::stats() const { return stats_; }

}  // namespace nfsmw::render
