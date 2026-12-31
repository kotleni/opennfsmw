// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <render/mesh.hpp>
#include <string>

namespace nfsmw::app {

// Writes a frame capture as PNG (rows flipped to top-down order).
bool writePngFile(const std::string& path, const render::FrameCapture& capture);

}  // namespace nfsmw::app
