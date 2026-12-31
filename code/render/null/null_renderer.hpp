// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <render/renderer.hpp>

namespace nfsmw::render {

// Headless renderer: validates the frame protocol, draws nothing.
class NullRenderer final : public IRenderer {
   public:
    bool init(const RendererDesc& desc) override;
    void shutdown() override;
    void beginFrame() override;
    void endFrame() override;
    void resize(int width, int height) override;
    void clear(const core::Color& color) override;
    RendererStats stats() const override;
    RenderAPI api() const override { return RenderAPI::Null; }

   private:
    RendererStats stats_{};
    int width_ = 0;
    int height_ = 0;
};

}  // namespace nfsmw::render
