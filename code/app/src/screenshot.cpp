// SPDX-License-Identifier: GPL-2.0-only
// The only TU with STB_IMAGE_WRITE_IMPLEMENTATION (vendored stb_image_write.h).
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <app/screenshot.hpp>
#include <filesystem>

namespace nfsmw::app {

bool writePngFile(const std::string& path, const render::FrameCapture& capture) {
    if (capture.width <= 0 || capture.height <= 0) return false;
    std::filesystem::path out(path);
    std::error_code ec;
    if (out.has_parent_path()) std::filesystem::create_directories(out.parent_path(), ec);
    stbi_flip_vertically_on_write(1);
    int ok = stbi_write_png(path.c_str(), capture.width, capture.height, 4,
                            reinterpret_cast<const unsigned char*>(capture.rgba.data()),
                            capture.width * 4);
    return ok != 0;
}

}  // namespace nfsmw::app
