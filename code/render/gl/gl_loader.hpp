// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <GL/gl.h>

namespace nfsmw::render {

// OpenGL 3.3 entry points resolved through SDL_GL_GetProcAddress at
// init time (no generated loader dependency). Members stay null when
// loading fails; GlRenderer::init treats that as an error.
struct GlFunctions {
    using GlGenVertexArraysFn = void(APIENTRY*)(GLsizei, GLuint*);
    using GlBindVertexArrayFn = void(APIENTRY*)(GLuint);
    using GlDeleteVertexArraysFn = void(APIENTRY*)(GLsizei, const GLuint*);
    using GlGenBuffersFn = void(APIENTRY*)(GLsizei, GLuint*);
    using GlBindBufferFn = void(APIENTRY*)(GLenum, GLuint);
    using GlBufferDataFn = void(APIENTRY*)(GLenum, GLsizeiptr, const void*, GLenum);
    using GlDeleteBuffersFn = void(APIENTRY*)(GLsizei, const GLuint*);
    using GlVertexAttribPointerFn = void(APIENTRY*)(GLuint, GLint, GLenum, GLboolean, GLsizei,
                                                    const void*);
    using GlEnableVertexAttribArrayFn = void(APIENTRY*)(GLuint);
    using GlGenTexturesFn = void(APIENTRY*)(GLsizei, GLuint*);
    using GlBindTextureFn = void(APIENTRY*)(GLenum, GLuint);
    using GlDeleteTexturesFn = void(APIENTRY*)(GLsizei, const GLuint*);
    using GlTexImage2DFn = void(APIENTRY*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum,
                                           GLenum, const void*);
    using GlCompressedTexImage2DFn = void(APIENTRY*)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint,
                                                     GLsizei, const void*);
    using GlTexParameteriFn = void(APIENTRY*)(GLenum, GLenum, GLint);
    using GlGenerateMipmapFn = void(APIENTRY*)(GLenum);
    using GlActiveTextureFn = void(APIENTRY*)(GLenum);
    using GlCreateShaderFn = GLuint(APIENTRY*)(GLenum);
    using GlShaderSourceFn = void(APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
    using GlCompileShaderFn = void(APIENTRY*)(GLuint);
    using GlGetShaderivFn = void(APIENTRY*)(GLuint, GLenum, GLint*);
    using GlGetShaderInfoLogFn = void(APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
    using GlCreateProgramFn = GLuint(APIENTRY*)();
    using GlAttachShaderFn = void(APIENTRY*)(GLuint, GLuint);
    using GlLinkProgramFn = void(APIENTRY*)(GLuint);
    using GlGetProgramivFn = void(APIENTRY*)(GLuint, GLenum, GLint*);
    using GlGetProgramInfoLogFn = void(APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
    using GlDeleteShaderFn = void(APIENTRY*)(GLuint);
    using GlUseProgramFn = void(APIENTRY*)(GLuint);
    using GlGetUniformLocationFn = GLint(APIENTRY*)(GLuint, const GLchar*);
    using GlUniformMatrix4fvFn = void(APIENTRY*)(GLint, GLsizei, GLboolean, const GLfloat*);
    using GlUniform1iFn = void(APIENTRY*)(GLint, GLint);
    using GlUniform1fFn = void(APIENTRY*)(GLint, GLfloat);
    using GlUniform2fFn = void(APIENTRY*)(GLint, GLfloat, GLfloat);
    using GlUniform3fFn = void(APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat);
    using GlUniform3fvFn = void(APIENTRY*)(GLint, GLsizei, const GLfloat*);
    using GlUniform4fFn = void(APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
    using GlUniform4fvFn = void(APIENTRY*)(GLint, GLsizei, const GLfloat*);
    using GlGenFramebuffersFn = void(APIENTRY*)(GLsizei, GLuint*);
    using GlBindFramebufferFn = void(APIENTRY*)(GLenum, GLuint);
    using GlFramebufferTexture2DFn = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
    using GlDeleteFramebuffersFn = void(APIENTRY*)(GLsizei, const GLuint*);
    using GlGenRenderbuffersFn = void(APIENTRY*)(GLsizei, GLuint*);
    using GlBindRenderbufferFn = void(APIENTRY*)(GLenum, GLuint);
    using GlRenderbufferStorageFn = void(APIENTRY*)(GLenum, GLenum, GLsizei, GLsizei);
    using GlDeleteRenderbuffersFn = void(APIENTRY*)(GLsizei, const GLuint*);
    using GlCheckFramebufferStatusFn = GLenum(APIENTRY*)(GLenum);
    using GlFramebufferRenderbufferFn = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
    using GlDrawElementsFn = void(APIENTRY*)(GLenum, GLsizei, GLenum, const void*);
    using GlDrawArraysFn = void(APIENTRY*)(GLenum, GLint, GLsizei);
    using GlPolygonModeFn = void(APIENTRY*)(GLenum, GLenum);

    GlGenVertexArraysFn genVertexArrays = nullptr;
    GlBindVertexArrayFn bindVertexArray = nullptr;
    GlDeleteVertexArraysFn deleteVertexArrays = nullptr;
    GlGenBuffersFn genBuffers = nullptr;
    GlBindBufferFn bindBuffer = nullptr;
    GlBufferDataFn bufferData = nullptr;
    GlDeleteBuffersFn deleteBuffers = nullptr;
    GlVertexAttribPointerFn vertexAttribPointer = nullptr;
    GlEnableVertexAttribArrayFn enableVertexAttribArray = nullptr;
    GlGenTexturesFn genTextures = nullptr;
    GlBindTextureFn bindTexture = nullptr;
    GlDeleteTexturesFn deleteTextures = nullptr;
    GlTexImage2DFn texImage2D = nullptr;
    GlCompressedTexImage2DFn compressedTexImage2D = nullptr;
    GlTexParameteriFn texParameteri = nullptr;
    GlGenerateMipmapFn generateMipmap = nullptr;
    GlActiveTextureFn activeTexture = nullptr;
    GlCreateShaderFn createShader = nullptr;
    GlShaderSourceFn shaderSource = nullptr;
    GlCompileShaderFn compileShader = nullptr;
    GlGetShaderivFn getShaderiv = nullptr;
    GlGetShaderInfoLogFn getShaderInfoLog = nullptr;
    GlCreateProgramFn createProgram = nullptr;
    GlAttachShaderFn attachShader = nullptr;
    GlLinkProgramFn linkProgram = nullptr;
    GlGetProgramivFn getProgramiv = nullptr;
    GlGetProgramInfoLogFn getProgramInfoLog = nullptr;
    GlDeleteShaderFn deleteShader = nullptr;
    GlUseProgramFn useProgram = nullptr;
    GlGetUniformLocationFn getUniformLocation = nullptr;
    GlUniformMatrix4fvFn uniformMatrix4fv = nullptr;
    GlUniform1iFn uniform1i = nullptr;
    GlUniform1fFn uniform1f = nullptr;
    GlUniform2fFn uniform2f = nullptr;
    GlUniform3fFn uniform3f = nullptr;
    GlUniform3fvFn uniform3fv = nullptr;
    GlUniform4fFn uniform4f = nullptr;
    GlUniform4fvFn uniform4fv = nullptr;
    GlGenFramebuffersFn genFramebuffers = nullptr;
    GlBindFramebufferFn bindFramebuffer = nullptr;
    GlFramebufferTexture2DFn framebufferTexture2D = nullptr;
    GlDeleteFramebuffersFn deleteFramebuffers = nullptr;
    GlGenRenderbuffersFn genRenderbuffers = nullptr;
    GlBindRenderbufferFn bindRenderbuffer = nullptr;
    GlRenderbufferStorageFn renderbufferStorage = nullptr;
    GlDeleteRenderbuffersFn deleteRenderbuffers = nullptr;
    GlCheckFramebufferStatusFn checkFramebufferStatus = nullptr;
    GlFramebufferRenderbufferFn framebufferRenderbuffer = nullptr;
    GlDrawElementsFn drawElements = nullptr;
    GlDrawArraysFn drawArrays = nullptr;
    GlPolygonModeFn polygonMode = nullptr;

    bool loadAll();  // defined in gl_loader.cpp (the TU including SDL.h)
};

}  // namespace nfsmw::render
