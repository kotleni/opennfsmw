// SPDX-License-Identifier: GPL-2.0-only
#include "gl_renderer.hpp"

#include <GL/gl.h>

#include <core/log.hpp>
#include <format>
#include <string>

namespace nfsmw::render {
namespace {

constexpr const char* kVertexShader = R"(
#version 330 core
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec3 inColor;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat4 uModel;
out vec3 vNormal;
out vec3 vColor;
out vec2 vUv;
void main() {
    vec4 world = uModel * vec4(inPos, 1.0);
    vNormal = mat3(uModel) * inNormal;
    vColor = inColor;
    vUv = inUv;
    gl_Position = uProj * uView * world;
}
)";

constexpr const char* kFragmentShader = R"(
#version 330 core
in vec3 vNormal;
in vec3 vColor;
in vec2 vUv;
uniform sampler2D uTex;
uniform int uUseTexture;
uniform vec3 uTint;
uniform float uAlpha;
out vec4 outColor;
void main() {
    vec4 sampled = uUseTexture > 0 ? texture(uTex, vUv) : vec4(1.0);
    vec3 tex = sampled.rgb;
    vec3 n = normalize(vNormal);
    vec3 lightDir = normalize(vec3(0.45, 0.35, 0.82));
    float diff = max(dot(n, lightDir), 0.0);
    // Authored vertex colours sit well below 1.0 (grey ~0.25 on world
    // geometry, ~0.7 on car parts): lifting keeps their variation (and
    // true blacks) without crushing diffuse albedo fourfold. Textured
    // surfaces get the stronger lift; clay keeps vertex colour as albedo.
    vec3 vcol = uUseTexture > 0 ? mix(vec3(0.35), vec3(1.0), pow(vColor, vec3(0.30)))
                                : sqrt(vColor);
    // Hemisphere ambient (sky above, ground bounce below) + directional sun.
    float hemi = n.z * 0.5 + 0.5;
    vec3 ambient = mix(vec3(0.34, 0.32, 0.28), vec3(0.55, 0.62, 0.72), hemi);
    vec3 sun = vec3(1.0) * diff;
    // Textures carry baked shading (paint interiors etc.): light them flatter.
    vec3 light = uUseTexture > 0 ? (vec3(1.0) + vec3(0.35) * diff) : (ambient + sun);
    vec3 tinted = uUseTexture > 0 ? tex * uTint : tex;
    float alpha = (uUseTexture > 0 ? sampled.a : 1.0) * uAlpha;
    outColor = vec4(tinted * vcol * light, alpha);
}
)";

constexpr GLenum kDxt1 = 0x83F1;  // GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
constexpr GLenum kDxt3 = 0x83F2;  // GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
constexpr GLenum kDxt5 = 0x83F3;  // GL_COMPRESSED_RGBA_S3TC_DXT5_EXT

// Alpha for transparent draws whose texture carries no alpha channel
// (untextured glass); alpha-channel textures keep their sampled alpha.
constexpr float kTransparentAlpha = 0.4f;

bool compileShader(const GlFunctions& gl, GLenum type, const char* source, GLuint& out,
                   std::string& log) {
    out = gl.createShader(type);
    gl.shaderSource(out, 1, &source, nullptr);
    gl.compileShader(out);
    GLint ok = 0;
    gl.getShaderiv(out, GL_COMPILE_STATUS, &ok);
    if (ok) return true;
    char buf[1024];
    gl.getShaderInfoLog(out, sizeof(buf), nullptr, buf);
    log = buf;
    return false;
}

}  // namespace

bool GlRenderer::compileProgram() {
    GLuint vs = 0, fs = 0;
    std::string log;
    if (!compileShader(gl_, GL_VERTEX_SHADER, kVertexShader, vs, log) ||
        !compileShader(gl_, GL_FRAGMENT_SHADER, kFragmentShader, fs, log)) {
        core::logError(std::format("gl shader compile failed: {}", log));
        return false;
    }
    program_ = gl_.createProgram();
    gl_.attachShader(program_, vs);
    gl_.attachShader(program_, fs);
    gl_.linkProgram(program_);
    gl_.deleteShader(vs);
    gl_.deleteShader(fs);
    GLint ok = 0;
    gl_.getProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[1024];
        gl_.getProgramInfoLog(program_, sizeof(buf), nullptr, buf);
        core::logError(std::format("gl program link failed: {}", buf));
        return false;
    }
    return true;
}

bool GlRenderer::init(const RendererDesc& desc) {
    width_ = desc.width;
    height_ = desc.height;
    stats_ = {};
    stats_.name = "opengl";
    if (!gl_.loadAll()) {
        core::logError("gl: failed to resolve GL entry points via SDL_GL_GetProcAddress");
        return false;
    }
    if (!compileProgram()) return false;
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    core::logInfo(
        std::format("gl renderer: {} | {}", renderer ? renderer : "?", version ? version : "?"));
    if (width_ > 0 && height_ > 0) glViewport(0, 0, width_, height_);
    glEnable(GL_DEPTH_TEST);
    return true;
}

void GlRenderer::deleteMesh(GlMesh& mesh) {
    GLuint buffers[] = {mesh.position, mesh.normal, mesh.uv, mesh.color, mesh.indices};
    gl_.deleteBuffers(5, buffers);
    gl_.deleteVertexArrays(1, &mesh.vao);
}

void GlRenderer::shutdown() {
    for (auto& [id, mesh] : meshes_) deleteMesh(mesh);
    meshes_.clear();
    for (auto& [id, tex] : textures_) gl_.deleteTextures(1, &tex);
    textures_.clear();
    textureHasAlpha_.clear();
}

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

std::uint64_t GlRenderer::uploadMesh(const MeshData& mesh) {
    GlMesh out;
    gl_.genVertexArrays(1, &out.vao);
    gl_.bindVertexArray(out.vao);
    auto makeBuffer = [&](GLuint location, const auto& data, GLint components) {
        if (data.empty() || location > 3) return;
        GLuint buffer = 0;
        gl_.genBuffers(1, &buffer);
        gl_.bindBuffer(GL_ARRAY_BUFFER, buffer);
        gl_.bufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(data[0])),
                       data.data(), GL_STATIC_DRAW);
        gl_.vertexAttribPointer(location, components, GL_FLOAT, GL_FALSE, 0, nullptr);
        gl_.enableVertexAttribArray(location);
        if (location == 0) out.position = buffer;
        if (location == 1) out.normal = buffer;
        if (location == 2) out.uv = buffer;
        if (location == 3) out.color = buffer;
    };
    makeBuffer(0, mesh.positions, 3);
    makeBuffer(1, mesh.normals, 3);
    makeBuffer(2, mesh.uvs, 2);
    makeBuffer(3, mesh.colors, 3);
    out.transparent = mesh.transparent;
    out.opacity = mesh.opacity;
    out.vertexCount = static_cast<std::uint32_t>(mesh.positions.size());
    out.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    if (!mesh.indices.empty()) {
        gl_.genBuffers(1, &out.indices);
        gl_.bindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.indices);
        gl_.bufferData(GL_ELEMENT_ARRAY_BUFFER,
                       static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(mesh.indices[0])),
                       mesh.indices.data(), GL_STATIC_DRAW);
    }
    gl_.bindVertexArray(0);
    std::uint64_t id = nextId_++;
    meshes_[id] = out;
    ++stats_.meshes;
    return id;
}

void GlRenderer::drawMesh(std::uint64_t meshId) {
    auto it = meshes_.find(meshId);
    if (it == meshes_.end()) return;
    const GlMesh& mesh = it->second;
    gl_.useProgram(program_);
    auto setMat = [&](const char* name, const core::Mat4& m) {
        GLint loc = gl_.getUniformLocation(program_, name);
        if (loc >= 0) gl_.uniformMatrix4fv(loc, 1, GL_FALSE, m.m);
    };
    setMat("uView", view_);
    setMat("uProj", projection_);
    setMat("uModel", model_);
    bool useTexture = false;
    bool texHasAlpha = false;
    auto texIt = textures_.find(boundTexture_);
    if (boundTexture_ != 0 && texIt != textures_.end()) {
        gl_.activeTexture(GL_TEXTURE0);
        gl_.bindTexture(GL_TEXTURE_2D, texIt->second);
        useTexture = true;
        auto alphaIt = textureHasAlpha_.find(boundTexture_);
        texHasAlpha = alphaIt != textureHasAlpha_.end() && alphaIt->second;
    }
    bool transparent = mesh.transparent || texHasAlpha;
    float alphaScale = mesh.opacity;
    if (mesh.transparent && !(useTexture && texHasAlpha)) alphaScale *= kTransparentAlpha;
    if (GLint loc = gl_.getUniformLocation(program_, "uTex"); loc >= 0) gl_.uniform1i(loc, 0);
    if (GLint loc = gl_.getUniformLocation(program_, "uUseTexture"); loc >= 0)
        gl_.uniform1i(loc, useTexture ? 1 : 0);
    if (GLint loc = gl_.getUniformLocation(program_, "uTint"); loc >= 0)
        gl_.uniform3f(loc, tint_.x, tint_.y, tint_.z);
    if (GLint loc = gl_.getUniformLocation(program_, "uAlpha"); loc >= 0)
        gl_.uniform1f(loc, alphaScale);
    if (transparent) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
    }
    gl_.bindVertexArray(mesh.vao);
    if (mesh.indexCount > 0)
        gl_.drawElements(GL_TRIANGLES, static_cast<GLsizei>(mesh.indexCount), GL_UNSIGNED_INT,
                         nullptr);
    else if (mesh.vertexCount > 0)
        gl_.drawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(mesh.vertexCount));
    gl_.bindVertexArray(0);
    if (transparent) {
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    ++stats_.drawCalls;
}

std::uint64_t GlRenderer::uploadTexture(const TextureData& texture) {
    GLuint id = 0;
    gl_.genTextures(1, &id);
    gl_.bindTexture(GL_TEXTURE_2D, id);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (texture.format == TextureFormat::Rgba8) {
        gl_.texImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, texture.width, texture.height, 0, GL_RGBA,
                       GL_UNSIGNED_BYTE, texture.pixels.data());
    } else {
        GLenum compressed = texture.format == TextureFormat::Dxt1   ? kDxt1
                            : texture.format == TextureFormat::Dxt3 ? kDxt3
                                                                    : kDxt5;
        gl_.compressedTexImage2D(GL_TEXTURE_2D, 0, compressed, texture.width, texture.height, 0,
                                 static_cast<GLsizei>(texture.pixels.size()),
                                 texture.pixels.data());
    }
    gl_.generateMipmap(GL_TEXTURE_2D);
    std::uint64_t handle = nextId_++;
    textures_[handle] = id;
    textureHasAlpha_[handle] = texture.hasAlpha;
    ++stats_.textures;
    return handle;
}

void GlRenderer::bindTexture(std::uint64_t textureId) { boundTexture_ = textureId; }

void GlRenderer::setMatrices(const core::Mat4& view, const core::Mat4& projection,
                             const core::Mat4& model) {
    view_ = view;
    projection_ = projection;
    model_ = model;
}

void GlRenderer::setTint(const core::Vec3& tint) { tint_ = tint; }

void GlRenderer::setWireframe(bool enabled) {
    if (gl_.polygonMode) gl_.polygonMode(GL_FRONT_AND_BACK, enabled ? GL_LINE : GL_FILL);
}

std::optional<FrameCapture> GlRenderer::captureFrame() {
    if (width_ <= 0 || height_ <= 0) return std::nullopt;
    FrameCapture capture;
    capture.width = width_;
    capture.height = height_;
    capture.rgba.resize(static_cast<size_t>(width_ * height_ * 4));
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, capture.rgba.data());
    return capture;
}

RendererStats GlRenderer::stats() const { return stats_; }

}  // namespace nfsmw::render
