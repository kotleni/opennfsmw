// SPDX-License-Identifier: GPL-2.0-only
#include "gl_loader.hpp"

#include <SDL3/SDL.h>

namespace nfsmw::render {
namespace {

template <typename T>
bool load(T& fn, const char* name) {
    fn = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    return fn != nullptr;
}

}  // namespace

bool GlFunctions::loadAll() {
    bool ok = true;
    auto get = [&](auto& fn, const char* name) { ok = load(fn, name) && ok; };
    get(genVertexArrays, "glGenVertexArrays");
    get(bindVertexArray, "glBindVertexArray");
    get(deleteVertexArrays, "glDeleteVertexArrays");
    get(genBuffers, "glGenBuffers");
    get(bindBuffer, "glBindBuffer");
    get(bufferData, "glBufferData");
    get(deleteBuffers, "glDeleteBuffers");
    get(vertexAttribPointer, "glVertexAttribPointer");
    get(enableVertexAttribArray, "glEnableVertexAttribArray");
    get(genTextures, "glGenTextures");
    get(bindTexture, "glBindTexture");
    get(deleteTextures, "glDeleteTextures");
    get(texImage2D, "glTexImage2D");
    get(compressedTexImage2D, "glCompressedTexImage2D");
    get(texParameteri, "glTexParameteri");
    get(generateMipmap, "glGenerateMipmap");
    get(activeTexture, "glActiveTexture");
    get(createShader, "glCreateShader");
    get(shaderSource, "glShaderSource");
    get(compileShader, "glCompileShader");
    get(getShaderiv, "glGetShaderiv");
    get(getShaderInfoLog, "glGetShaderInfoLog");
    get(createProgram, "glCreateProgram");
    get(attachShader, "glAttachShader");
    get(linkProgram, "glLinkProgram");
    get(getProgramiv, "glGetProgramiv");
    get(getProgramInfoLog, "glGetProgramInfoLog");
    get(deleteShader, "glDeleteShader");
    get(useProgram, "glUseProgram");
    get(getUniformLocation, "glGetUniformLocation");
    get(uniformMatrix4fv, "glUniformMatrix4fv");
    get(uniform1i, "glUniform1i");
    get(uniform1f, "glUniform1f");
    get(uniform2f, "glUniform2f");
    get(uniform3f, "glUniform3f");
    get(uniform3fv, "glUniform3fv");
    get(uniform4f, "glUniform4f");
    get(uniform4fv, "glUniform4fv");
    get(genFramebuffers, "glGenFramebuffers");
    get(bindFramebuffer, "glBindFramebuffer");
    get(framebufferTexture2D, "glFramebufferTexture2D");
    get(deleteFramebuffers, "glDeleteFramebuffers");
    get(genRenderbuffers, "glGenRenderbuffers");
    get(bindRenderbuffer, "glBindRenderbuffer");
    get(renderbufferStorage, "glRenderbufferStorage");
    get(deleteRenderbuffers, "glDeleteRenderbuffers");
    get(checkFramebufferStatus, "glCheckFramebufferStatus");
    get(framebufferRenderbuffer, "glFramebufferRenderbuffer");
    get(drawElements, "glDrawElements");
    get(drawArrays, "glDrawArrays");
    get(polygonMode, "glPolygonMode");
    return ok;
}

}  // namespace nfsmw::render
