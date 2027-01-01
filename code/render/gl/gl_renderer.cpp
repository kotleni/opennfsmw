// SPDX-License-Identifier: GPL-2.0-only
#include "gl_renderer.hpp"

#include <GL/gl.h>

#include <chrono>
#include <core/log.hpp>
#include <cstdlib>
#include <format>
#include <string>

namespace nfsmw::render {
namespace {

constexpr const char* kVertexShader = R"(
#version 330 core
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inTangent;
layout(location = 5) in vec2 inUv1;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat4 uModel;
uniform vec3 uCamPos;
uniform int uFamily;
uniform vec3 uLightDir[3];
uniform vec3 uLightColor[3];
uniform vec3 uDiffMin;
uniform vec3 uDiffRange;
uniform float uAlphaMin;
uniform float uAlphaRange;
uniform vec3 uSpecMin;
uniform vec3 uSpecRange;
uniform float uSpecPow;
uniform float uEnvMin;
uniform float uEnvRange;
uniform float uEnvPow;
uniform vec3 uEmissive;
uniform float uCarSpecScale;
uniform vec3 uFogRayleigh;
uniform vec3 uFogMie;
uniform float uFogInScatter;
uniform float uFogG;
uniform vec3 uSunDirSky;
out vec3 vNormalW;
out vec3 vWorldPos;
out vec4 vColor;
out vec2 vUv;
out vec4 vDiffColor;
out vec4 vSpecColor;
out vec3 vEmissive;
out vec4 vTangentW;
out vec2 vUv1;
out vec3 vSkyBg;
void main() {
    vec4 world = uModel * vec4(inPos, 1.0);
    vWorldPos = world.xyz;
    vec3 N = mat3(uModel) * inNormal;
    vNormalW = N;
    vColor = inColor;
    vUv = inUv;
    vUv1 = inUv1;
    vTangentW = vec4(mat3(uModel) * inTangent.xyz, inTangent.w);
    vDiffColor = vec4(0.0);
    vSpecColor = vec4(0.0);
    vSkyBg = vec3(0.0);
    if (uFamily == 19) {
        vec3 eyeDir = normalize(uCamPos - world.xyz);
        float c = clamp(dot(normalize(uSunDirSky), eyeDir), -1.0, 1.0);
        float hgRay = 0.0596831 * (1.0 + c * c);
        float denom = pow(max(1.0 + uFogG * uFogG - 2.0 * uFogG * c, 1e-4), 1.5);
        float hgMie = (1.0 - uFogG * uFogG) / (12.566371 * denom);
        vec3 sum = uFogRayleigh + uFogMie;
        vec3 hg = uFogRayleigh * hgRay + uFogMie * hgMie;
        vec3 ext = exp(-15000.0 * sum);
        vec3 bg = hg / max(sum, vec3(1e-9)) * (1.0 - ext) * uFogInScatter;
        vSkyBg = clamp(bg, 0.0, 1.0);
    }
    vEmissive = vec3(0.0);
    if (uFamily == 4 || uFamily == 5) {
        vec3 V = normalize(uCamPos - world.xyz);
        float f = max(dot(N, V), 0.01);
        float s = clamp(2.0 * inColor.r, 0.0, 1.0);
        vec3 light = vec3(0.0);
        for (int k = 0; k < 3; ++k)
            light += clamp(dot(N, uLightDir[k]) + 0.1, 0.0, 1.0) * uLightColor[k];
        vec3 diff = uDiffMin + uDiffRange * f;
        float diffa = uAlphaMin + uAlphaRange * f;
        vec3 spec = (uSpecMin + uSpecRange * pow(f, uSpecPow)) * uCarSpecScale;
        float env = uEnvMin + uEnvRange * pow(f, uEnvPow);
        vDiffColor = vec4(clamp(s * light * diff, 0.0, 1.0), clamp(diffa, 0.0, 1.0));
        vSpecColor = vec4(clamp(s * spec, 0.0, 1.0), clamp(s * env, 0.0, 1.0));
        vEmissive = uEmissive * s;
    }
    gl_Position = uProj * uView * world;
}
)";

constexpr const char* kFragmentShader = R"(
#version 330 core
in vec3 vNormalW;
in vec3 vWorldPos;
in vec4 vColor;
in vec2 vUv;
in vec4 vDiffColor;
in vec4 vSpecColor;
in vec3 vEmissive;
in vec4 vTangentW;
in vec2 vUv1;
in vec3 vSkyBg;
uniform sampler2D uTex;
uniform samplerCube uEnvMap;
uniform int uUseTexture;
uniform int uCutout;
uniform int uEnvEnabled;
uniform int uFamily;
uniform vec3 uTint;
uniform float uAlpha;
uniform vec3 uCamPos;
uniform vec3 uLightDir0;
uniform vec3 uSunDir;
uniform vec3 uAmbCol;
uniform vec3 uDiffCol;
uniform vec3 uFogColor;
uniform vec3 uFogExt;
uniform float uFogDistScale;
uniform float uFogG;
uniform sampler2D uNormalMap;
uniform sampler2D uSpecMap;
uniform sampler2D uReflTex;
uniform int uUseNormal;
uniform int uUseSpec;
uniform float uReflScale;
uniform vec2 uViewportSize;
uniform float uSpecPowWorld;
uniform vec3 uSpecCol;
uniform int uClipEnabled;
uniform float uClipZ;
uniform float uCloudScroll;
uniform vec3 uCloudIntensity;
uniform vec3 uFogMie;
uniform vec3 uFogRayleigh;
uniform float uFogInScatter;
uniform sampler2DShadow uShadowMap;
uniform int uShadowEnabled;
uniform float uShadowStrength;
uniform float uShadowTexel;
uniform float uShadowTexelWorld;
uniform int uDebugShadow;
uniform mat4 uLightViewProj;
out vec4 outColor;
float shadowFactor(vec3 wp, vec3 N) {
    if (uShadowEnabled == 0) return 1.0;
    vec3 pos = wp + normalize(N) * (uShadowTexelWorld * 2.0);
    vec4 lc = uLightViewProj * vec4(pos, 1.0);
    vec3 uvw = lc.xyz / lc.w * 0.5 + 0.5;
    if (uvw.x < 0.0 || uvw.x > 1.0 || uvw.y < 0.0 || uvw.y > 1.0 || uvw.z < 0.0 || uvw.z > 1.0)
        return 1.0;
    float s = 0.0;
    s += texture(uShadowMap, vec3(uvw.xy + vec2(-0.5, -0.5) * uShadowTexel, uvw.z));
    s += texture(uShadowMap, vec3(uvw.xy + vec2(0.5, -0.5) * uShadowTexel, uvw.z));
    s += texture(uShadowMap, vec3(uvw.xy + vec2(-0.5, 0.5) * uShadowTexel, uvw.z));
    s += texture(uShadowMap, vec3(uvw.xy + vec2(0.5, 0.5) * uShadowTexel, uvw.z));
    s *= 0.25;
    return clamp(1.0 - uShadowStrength * (1.0 - s), 0.0, 1.0);
}
void main() {
    if (uClipEnabled > 0 && vWorldPos.z < uClipZ) discard;
    vec4 sampled = uUseTexture > 0 ? texture(uTex, vUv) : vec4(1.0);
    vec3 tex = sampled.rgb;
    vec3 N = vNormalW;
    vec3 Vv = normalize(uCamPos - vWorldPos);
    vec4 col;
    if (uFamily == 20) {
        if (uCutout > 0 && sampled.a <= 0.375) discard;
        outColor = vec4(1.0);
        return;
    }
    if (uFamily < 0) {
        vec3 n = normalize(vNormalW);
        vec3 lightDir = normalize(vec3(0.45, 0.35, 0.82));
        float diff = max(dot(n, lightDir), 0.0);
        vec3 vcol = uUseTexture > 0 ? mix(vec3(0.35), vec3(1.0), pow(max(vColor.rgb, vec3(0.0)), vec3(0.30)))
                                    : sqrt(max(vColor.rgb, vec3(0.0)));
        float hemi = n.z * 0.5 + 0.5;
        vec3 ambientL = mix(vec3(0.34, 0.32, 0.28), vec3(0.55, 0.62, 0.72), hemi);
        vec3 light = uUseTexture > 0 ? (vec3(1.0) + vec3(0.35) * diff) : (ambientL + vec3(1.0) * diff);
        vec3 tinted = uUseTexture > 0 ? tex * uTint : tex;
        col = vec4(tinted * vcol * light, (uUseTexture > 0 ? sampled.a : 1.0) * uAlpha);
    } else if (uFamily == 4 || uFamily == 5) {
        if (uCutout > 0 && sampled.a * uAlpha <= 0.375) discard;
        vec3 Nn = normalize(N);
        vec3 C = uEnvEnabled > 0 ? texture(uEnvMap, reflect(-Vv, Nn)).rgb : vec3(0.0);
        vec3 rgb;
        if (uShadowEnabled > 0) {
            float q = shadowFactor(vWorldPos, N);
            vec3 Rl = 2.0 * dot(Nn, uLightDir0) * Nn - uLightDir0;
            float g = 2.0 * pow(clamp(dot(Rl, Vv), 0.0, 1.0), 16.0);
            rgb = (vDiffColor.rgb * tex + g * vDiffColor.a * vSpecColor.rgb * q) * q +
                  C * vSpecColor.a * vDiffColor.a * clamp(vDiffColor.rgb * 2.2, 0.15, 1.0) * 0.5;
            rgb += vEmissive * tex;
        } else {
            vec3 H = normalize(Vv + uLightDir0);
            float g = 2.0 * pow(clamp(dot(Nn, H), 0.0, 1.0), 8.0);
            rgb = vDiffColor.rgb * tex + g * vDiffColor.a * vSpecColor.rgb +
                  C * vSpecColor.a * vDiffColor.a * clamp(vDiffColor.rgb * 2.2, 0.15, 1.0);
            rgb += vEmissive * tex;
        }
        col = vec4(clamp(rgb, 0.0, 1.0), clamp(sampled.a * vDiffColor.a, 0.0, 1.0) * uAlpha);
    } else {
        float dist = clamp(length(uCamPos - vWorldPos) * uFogDistScale, 0.0, 2500.0);
        vec3 E = exp(-uFogExt * dist);
        float L = clamp(dot(N, uSunDir), 0.0, 1.0);
        float cc = clamp(dot(normalize(uSunDir), Vv), -1.0, 1.0);
        float g2 = uFogG * uFogG;
        float hg = (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * uFogG * cc, 1e-4), 1.5);
        // In-scatter (mirrors the sky path): phase-weighted
        // Rayleigh+Mie over their sum, times (1-E) and by
        // FogInLightScatter. hg above is the Mie HG phase.
        float rayPhase = 0.0596831 * (1.0 + cc * cc);
        vec3 invSum = 1.0 / max(uFogExt, vec3(0.000000001));
        vec3 S = clamp((uFogRayleigh * rayPhase + uFogMie * 0.0795775 * hg) * invSum *
                           (1.0 - E) * uFogInScatter,
                       0.0, 1.0);
        vec3 V3 = vColor.rgb;
        float q = shadowFactor(vWorldPos, N);
        if ((uFamily == 3 || uFamily == 1) && uUseNormal > 0) {
            vec3 Ng = normalize(N);
            vec3 Traw = vTangentW.xyz;
            float tlen = length(Traw);
            bool badTangent = !(tlen > 1e-6);
            vec3 Tn = badTangent ? vec3(0.0) : Traw / tlen;
            vec3 Bv = cross(Ng, Tn) * vTangentW.w;
            float blen = length(Bv);
            vec3 Bn = blen > 1e-6 ? Bv / blen : vec3(0.0);
            vec3 Nt = normalize(2.0 * texture(uNormalMap, vUv).rgb - 1.0);
            vec3 specTex = uUseSpec > 0 ? texture(uSpecMap, vUv).rgb : vec3(0.0);
            vec3 Lt = badTangent ? vec3(0.0)
                                 : normalize(vec3(dot(Tn, uSunDir), dot(Bn, uSunDir), dot(Ng, uSunDir)));
            vec3 Vt = badTangent ? vec3(0.0)
                                 : normalize(vec3(dot(Tn, Vv), dot(Bn, Vv), dot(Ng, Vv)));
            float d = badTangent ? 0.0 : dot(Nt, Lt);
            float lam = clamp(d, 0.0, 1.0);
            float hl = badTangent ? 0.0 : pow(clamp(dot(2.0 * d * Nt - Lt, Vt), 0.0, 1.0), uSpecPowWorld);
            vec3 amb = clamp(uAmbCol * V3, 0.0, 1.0);
            vec3 base = tex * (amb + uDiffCol * lam * q);
            vec3 highlight = 2.0 * specTex * uSpecCol * hl * q;
            vec3 refl = vec3(0.0);
            if (uFamily == 1 && uReflScale > 0.0) {
                vec2 ruv = vec2(gl_FragCoord.x / uViewportSize.x,
                                1.0 - gl_FragCoord.y / uViewportSize.y);
                vec3 F = texture(uReflTex, ruv).rgb;
                refl = F * (2.0 * specTex.r) * sampled.a * vColor.a * uReflScale;
            }
            vec3 rgbN = 2.0 * (base + highlight + refl) * E + S;
            float aN = uFamily == 1 ? 1.0 : sampled.a * vColor.a;
            if (uCutout > 0 && sampled.a * vColor.a * uAlpha <= 0.375 && uFamily == 3) discard;
            col = vec4(clamp(rgbN, 0.0, 1.0), clamp(aN, 0.0, 1.0) * uAlpha);
        } else if (uDebugShadow > 0) {
            outColor = vec4(vec3(q), 1.0);
            return;
        }
        else if (uFamily == 6) {
            // Billboard cards carry arbitrary normals: light them
            // orientation-free (abs dot) so canopies do not go
            // black on back-facing cards.
            float L6 = abs(dot(normalize(N), uSunDir));
            vec3 rgb = 2.0 * tex * (clamp(uAmbCol * V3 * 1.8, 0.0, 1.0) + uDiffCol * L6 * E * q) + S;
            if (uCutout > 0 && sampled.a * uAlpha <= 0.375) discard;
            col = vec4(clamp(rgb, 0.0, 1.0), sampled.a * uAlpha);
        } else if (uFamily == 19) {
            vec4 t0 = texture(uTex, vUv + vec2(-0.4 * uCloudScroll, 0.0));
            vec4 t1 = texture(uNormalMap, vUv1);
            vec4 t2 = texture(uSpecMap, vUv + vec2(-0.2 * uCloudScroll - 0.3, 0.0));
            float a = clamp(2.0 * t0.a * t2.a * uCloudIntensity.x, 0.0, 1.0);
            vec3 cloudCol = (t1.rgb + t0.rgb) * 0.5;
            vec3 rgb = cloudCol * a + vSkyBg * (1.0 - a);
            col = vec4(clamp(rgb, 0.0, 1.0), 1.0);
        } else if (uFamily == 8 || uFamily == 17) {
            vec3 rgb = 2.0 * tex * V3;
            float a = uFamily == 17 ? 2.0 * sampled.a * vColor.a : sampled.a * vColor.a;
            col = vec4(clamp(rgb, 0.0, 1.0), clamp(a, 0.0, 1.0) * uAlpha);
        } else {
            vec3 rgb = 2.0 * tex * (clamp(uAmbCol * V3, 0.0, 1.0) * E + uDiffCol * L * q) + S;
            float a = sampled.a * vColor.a;
            if (uCutout > 0 && a * uAlpha <= 0.375) discard;
            col = vec4(clamp(rgb, 0.0, 1.0), clamp(a, 0.0, 1.0) * uAlpha);
        }
    }
    outColor = col;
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


constexpr const char* kPostVertexShader = R"(
#version 330 core
layout(location = 0) in vec2 inPos;
out vec2 vUv;
void main() {
    vUv = inPos * 0.5 + 0.5;
    gl_Position = vec4(inPos, 0.0, 1.0);
}
)";

constexpr const char* kPostFragmentShader = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uScene;
uniform sampler2D uGainMap;
uniform int uGainEnabled;
uniform float uGamma;
uniform vec4 uBlackY;
uniform vec4 uColourY;
uniform float uSplineOn;
uniform float uDesat;
uniform float uBloomIntensity;
uniform vec3 uBloomTint;
uniform float uBlackIntensity;
uniform float uSpeedBlur;
uniform vec2 uViewportSize;
out vec4 outColor;
float lumOf(vec3 c) { return dot(c, vec3(0.2125, 0.7154, 0.0721)); }
float bezCurve(vec4 y, float t) {
    float u = 1.0 - t;
    return u * u * u * y.x + 3.0 * t * u * u * y.y + 3.0 * t * t * u * y.z + t * t * t * y.w;
}
vec3 brightPass(vec3 c) {
    float l = lumOf(c);
    float w = clamp((l - 0.55) * 2.2, 0.0, 1.0);
    return c * w;
}
vec3 blurBright(vec2 uv) {
    vec2 texel = 1.0 / uViewportSize;
    float offs[4] = float[4](-3.0, -1.5, 1.5, 3.0);
    float wts[4] = float[4](0.1667, 0.3333, 0.3333, 0.1667);
    vec3 acc = brightPass(texture(uScene, uv).rgb) * 0.25;
    for (int i = 0; i < 4; ++i) {
        acc += brightPass(texture(uScene, uv + vec2(offs[i] * texel.x, 0.0)).rgb) * wts[i] * 0.25;
        acc += brightPass(texture(uScene, uv + vec2(0.0, offs[i] * texel.y)).rgb) * wts[i] * 0.25;
    }
    return acc;
}
void main() {
    vec3 c = texture(uScene, vUv).rgb;
    if (uSpeedBlur > 0.001) {
        vec2 dir = vUv - 0.5;
        vec3 acc = c;
        float tot = 1.0;
        for (int i = 1; i <= 4; ++i) {
            float t = float(i) * 0.0125 * uSpeedBlur;
            acc += texture(uScene, vUv - dir * t).rgb;
            tot += 1.0;
        }
        c = acc / tot;
    }
    float lum = lumOf(c);
    vec3 base = uDesat * c + (1.0 - uDesat) * lum;
    vec3 rgb;
    if (uSplineOn > 0.5) {
        // Original ps_2_0 chain: EA luminance drives both spline
        // weights; no blur-bloom pass in the original effect.
        float lumEA = clamp(dot(c, vec3(0.6125, 0.5154, 0.0721)), 0.0, 1.0);
        vec3 desatC = mix(vec3(lumEA), c, uDesat);
        float blkW = bezCurve(uBlackY, lumEA) * uBlackIntensity + (1.0 - uBlackIntensity);
        float colW = bezCurve(uColourY, lumEA) * uBloomIntensity;
        rgb = desatC * blkW + c * uBloomTint * colW;
    } else {
        vec3 bloom = blurBright(vUv) * uBloomTint * uBloomIntensity;
        float blackW = clamp((0.45 - lum) * 2.0, 0.0, 1.0);
        vec3 blackBloom = blurBright(vUv) * uBlackIntensity * blackW * 0.25;
        rgb = base + bloom + blackBloom;
    }
    if (uGainEnabled > 0) rgb *= texture(uGainMap, vec2(vUv.x, 1.0 - vUv.y)).b;
    rgb = pow(clamp(rgb, 0.0, 1.0), vec3(uGamma));
    outColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)";

bool GlRenderer::compilePostProgram() {
    GLuint vs = 0, fs = 0;
    std::string log;
    if (!compileShader(gl_, GL_VERTEX_SHADER, kPostVertexShader, vs, log) ||
        !compileShader(gl_, GL_FRAGMENT_SHADER, kPostFragmentShader, fs, log)) {
        core::logError(std::format("gl post shader compile failed: {}", log));
        return false;
    }
    postProgram_ = gl_.createProgram();
    gl_.attachShader(postProgram_, vs);
    gl_.attachShader(postProgram_, fs);
    gl_.linkProgram(postProgram_);
    gl_.deleteShader(vs);
    gl_.deleteShader(fs);
    GLint ok = 0;
    gl_.getProgramiv(postProgram_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[1024];
        gl_.getProgramInfoLog(postProgram_, sizeof(buf), nullptr, buf);
        core::logError(std::format("gl post program link failed: {}", buf));
        return false;
    }
    for (const char* name : {"uScene", "uGainMap", "uGainEnabled", "uGamma", "uBlackY", "uColourY",
                             "uSplineOn", "uDesat", "uBloomIntensity",
                             "uBloomTint", "uBlackIntensity", "uSpeedBlur", "uViewportSize"})
        postUniforms_[name] = gl_.getUniformLocation(postProgram_, name);
    // Fullscreen triangle.
    gl_.genVertexArrays(1, &postVao_);
    gl_.bindVertexArray(postVao_);
    GLuint buf = 0;
    gl_.genBuffers(1, &buf);
    const float verts[6] = {-1, -1, 3, -1, -1, 3};
    gl_.bindBuffer(GL_ARRAY_BUFFER, buf);
    gl_.bufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    gl_.vertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    gl_.enableVertexAttribArray(0);
    gl_.bindVertexArray(0);
    return true;
}

void GlRenderer::createSceneTargets() {
    deleteSceneTargets();
    if (width_ <= 0 || height_ <= 0 || !gl_.genTextures) return;
    gl_.genTextures(1, &sceneColor_);
    gl_.bindTexture(GL_TEXTURE_2D, sceneColor_);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_.texImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width_, height_, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                   nullptr);
    gl_.bindTexture(GL_TEXTURE_2D, 0);
    gl_.genRenderbuffers(1, &sceneDepth_);
    gl_.bindRenderbuffer(GL_RENDERBUFFER, sceneDepth_);
    gl_.renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width_, height_);
    gl_.genFramebuffers(1, &sceneFbo_);
    gl_.bindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
    gl_.framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneColor_, 0);
    gl_.framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sceneDepth_);
    gl_.bindFramebuffer(GL_FRAMEBUFFER, 0);
}

void GlRenderer::deleteSceneTargets() {
    if (sceneFbo_) {
        gl_.deleteFramebuffers(1, &sceneFbo_);
        sceneFbo_ = 0;
    }
    if (sceneDepth_) {
        gl_.deleteRenderbuffers(1, &sceneDepth_);
        sceneDepth_ = 0;
    }
    if (sceneColor_) {
        gl_.deleteTextures(1, &sceneColor_);
        sceneColor_ = 0;
    }
}

void GlRenderer::presentPost() {
    if (sceneFbo_ == 0 || postProgram_ == 0) return;
    gl_.bindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width_, height_);
    gl_.useProgram(postProgram_);
    auto U = [&](const char* name) {
        auto it = postUniforms_.find(name);
        return it != postUniforms_.end() ? it->second : -1;
    };
    gl_.activeTexture(GL_TEXTURE0);
    gl_.bindTexture(GL_TEXTURE_2D, sceneColor_);
    bool gainOn = false;
    if (boundGainMap_ != 0) {
        if (auto it = textures_.find(boundGainMap_); it != textures_.end()) {
            gl_.activeTexture(GL_TEXTURE1);
            gl_.bindTexture(GL_TEXTURE_2D, it->second);
            gl_.activeTexture(GL_TEXTURE0);
            gainOn = true;
        }
    }
    if (GLint l = U("uScene"); l >= 0) gl_.uniform1i(l, 0);
    if (GLint l = U("uGainMap"); l >= 0) gl_.uniform1i(l, 1);
    if (GLint l = U("uGainEnabled"); l >= 0) gl_.uniform1i(l, gainOn ? 1 : 0);
    {
        static const float gammaVal = [] {
            const char* e = std::getenv("NFSMW_GAMMA");
            return e ? static_cast<float>(std::atof(e)) : 0.72f;
        }();
        if (GLint l = U("uGamma"); l >= 0) gl_.uniform1f(l, gammaVal);
    }
    if (GLint l = U("uDesat"); l >= 0) gl_.uniform1f(l, postDesat_);
    if (GLint l = U("uBloomIntensity"); l >= 0) gl_.uniform1f(l, postBloom_);
    if (GLint l = U("uBloomTint"); l >= 0) gl_.uniform3f(l, postTint_.x, postTint_.y, postTint_.z);
    if (GLint l = U("uBlackIntensity"); l >= 0) gl_.uniform1f(l, postBlack_);
    if (GLint l = U("uSpeedBlur"); l >= 0) gl_.uniform1f(l, postSpeedBlur_);
    if (GLint l = U("uBlackY"); l >= 0)
        gl_.uniform4f(l, postBlackY_[0], postBlackY_[1], postBlackY_[2], postBlackY_[3]);
    if (GLint l = U("uColourY"); l >= 0)
        gl_.uniform4f(l, postColourY_[0], postColourY_[1], postColourY_[2], postColourY_[3]);
    {
        static const bool splineEnvOff = [] {
            const char* e = std::getenv("NFSMW_SPLINE");
            return e && std::atoi(e) == 0;
        }();
        if (GLint l = U("uSplineOn"); l >= 0)
            gl_.uniform1f(l, (postSplineOn_ && !splineEnvOff) ? 1.0f : 0.0f);
    }
    if (GLint l = U("uViewportSize"); l >= 0)
        gl_.uniform2f(l, static_cast<float>(std::max(width_, 1)),
                      static_cast<float>(std::max(height_, 1)));
    glDisable(GL_DEPTH_TEST);
    gl_.bindVertexArray(postVao_);
    gl_.drawArrays(GL_TRIANGLES, 0, 3);
    gl_.bindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    presented_ = true;
}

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
    uniformLocations_.clear();
    for (const char* name : {"uView", "uProj", "uModel", "uTex", "uEnvMap", "uUseTexture", "uCutout",
                             "uEnvEnabled", "uFamily", "uTint", "uAlpha", "uCamPos", "uLightDir[0]",
                             "uLightColor[0]", "uLightDir0", "uSunDir", "uAmbCol", "uDiffCol",
                             "uFogColor", "uFogExt", "uFogDistScale", "uFogG", "uDiffMin", "uDiffRange",
                             "uEmissive",
                             "uAlphaMin", "uAlphaRange", "uSpecMin", "uSpecRange", "uSpecPow",
                             "uDebugShadow", "uEnvMin", "uEnvRange", "uEnvPow", "uCarSpecScale",
                             "uShadowMap",
                             "uShadowEnabled", "uShadowStrength", "uShadowTexel", "uShadowTexelWorld",
                             "uLightViewProj", "uNormalMap", "uSpecMap", "uReflTex", "uUseNormal",
                             "uUseSpec", "uReflScale", "uViewportSize", "uSpecPowWorld", "uSpecCol",
                             "uClipEnabled", "uClipZ", "uDebugShadow", "uSunDirSky", "uFogRayleigh",
                             "uFogMie", "uFogInScatter", "uCloudScroll", "uCloudIntensity"})
        uniformLocations_[name] = gl_.getUniformLocation(program_, name);
    return true;
}

bool GlRenderer::init(const RendererDesc& desc) {
    debugShadow_ = std::getenv("NFSMW_SHADOW_DEBUG") != nullptr;
    width_ = desc.width;
    height_ = desc.height;
    stats_ = {};
    stats_.name = "opengl";
    if (!gl_.loadAll()) {
        core::logError("gl: failed to resolve GL entry points via SDL_GL_GetProcAddress");
        return false;
    }
    if (!compileProgram()) return false;
    if (!compilePostProgram()) return false;
    createSceneTargets();
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    core::logInfo(
        std::format("gl renderer: {} | {}", renderer ? renderer : "?", version ? version : "?"));
    if (width_ > 0 && height_ > 0) glViewport(0, 0, width_, height_);
    glEnable(GL_DEPTH_TEST);
    return true;
}

void GlRenderer::deleteMesh(GlMesh& mesh) {
    GLuint buffers[] = {mesh.position, mesh.normal, mesh.uv,  mesh.color,
                        mesh.indices,   mesh.tangent,  mesh.uv1};
    gl_.deleteBuffers(7, buffers);
    gl_.deleteVertexArrays(1, &mesh.vao);
}

void GlRenderer::shutdown() {
    for (auto& [id, mesh] : meshes_) deleteMesh(mesh);
    meshes_.clear();
    for (auto& [id, tex] : textures_) gl_.deleteTextures(1, &tex);
    if (reflectionFbo_) gl_.deleteFramebuffers(1, &reflectionFbo_);
    if (reflectionDepth_) gl_.deleteRenderbuffers(1, &reflectionDepth_);
    for (auto& [id, tex] : reflectionTextures_) gl_.deleteTextures(1, &tex);
    if (shadowFbo_) gl_.deleteFramebuffers(1, &shadowFbo_);
    if (shadowTexture_) gl_.deleteTextures(1, &shadowTexture_);
    for (auto& [id, tex] : cubeTextures_) gl_.deleteTextures(1, &tex);
    textures_.clear();
    textureHasAlpha_.clear();
}

void GlRenderer::beginFrame() {
    ++stats_.frames;
    presented_ = false;
    if (sceneFbo_) {
        gl_.bindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
        glViewport(0, 0, width_, height_);
    }
}

void GlRenderer::endFrame() {
    if (!presented_) presentPost();
}

void GlRenderer::setPostParams(float desaturation, float bloomIntensity, const core::Vec3& bloomTint,
                               float blackBloomIntensity, float speedBlur, const float* blackY,
                               const float* colourY, bool splineOn) {
    postDesat_ = desaturation;
    postBloom_ = bloomIntensity;
    postTint_ = bloomTint;
    postBlack_ = blackBloomIntensity;
    postSpeedBlur_ = speedBlur;
    if (blackY && colourY) {
        for (int i = 0; i < 4; ++i) {
            postBlackY_[i] = blackY[i];
            postColourY_[i] = colourY[i];
        }
    }
    postSplineOn_ = splineOn;
}

void GlRenderer::bindPostGainMap(std::uint64_t textureId) { boundGainMap_ = textureId; }

void GlRenderer::resize(int width, int height) {
    width_ = width;
    height_ = height;
    createSceneTargets();
    if (width_ > 0 && height_ > 0) glViewport(0, 0, width_, height_);
}

void GlRenderer::clear(const core::Color& color) {
    lastClear_ = color;
    glClearColor(color.r, color.g, color.b, color.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    ++stats_.clears;
}

std::uint64_t GlRenderer::uploadMesh(const MeshData& mesh) {
    GlMesh out;
    gl_.genVertexArrays(1, &out.vao);
    gl_.bindVertexArray(out.vao);
    auto makeBuffer = [&](GLuint location, const auto& data, GLint components) {
        if (data.empty() || location > 5) return;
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
        if (location == 4) out.tangent = buffer;
        if (location == 5) out.uv1 = buffer;
    };
    makeBuffer(0, mesh.positions, 3);
    makeBuffer(1, mesh.normals, 3);
    makeBuffer(2, mesh.uvs, 2);
    if (!mesh.colorAlphas.empty() && mesh.colorAlphas.size() == mesh.colors.size()) {
        std::vector<core::Vec4> colors4;
        colors4.reserve(mesh.colors.size());
        for (size_t i = 0; i < mesh.colors.size(); ++i)
            colors4.push_back({mesh.colors[i].x, mesh.colors[i].y, mesh.colors[i].z,
                               mesh.colorAlphas[i]});
        makeBuffer(3, colors4, 4);
    } else {
        makeBuffer(3, mesh.colors, 3);
    }
    if (!mesh.tangents.empty()) makeBuffer(4, mesh.tangents, 4);
    if (!mesh.uvs1.empty()) makeBuffer(5, mesh.uvs1, 2);
    out.effectId = mesh.effectId;
    out.material = mesh.material;
    out.transparent = mesh.transparent;
    out.alphaCutout = mesh.alphaCutout;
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

void GlRenderer::updateMesh(std::uint64_t meshId, const MeshData& mesh) {
    auto it = meshes_.find(meshId);
    if (it == meshes_.end()) return;
    GlMesh& out = it->second;
    gl_.bindVertexArray(out.vao);
    auto refill = [&](GLuint& buffer, GLuint location, const auto& data, GLint components) {
        if (data.empty()) return;
        if (buffer == 0) {
            gl_.genBuffers(1, &buffer);
            gl_.bindBuffer(GL_ARRAY_BUFFER, buffer);
            gl_.vertexAttribPointer(location, components, GL_FLOAT, GL_FALSE, 0, nullptr);
            gl_.enableVertexAttribArray(location);
        } else {
            gl_.bindBuffer(GL_ARRAY_BUFFER, buffer);
        }
        (void)components;
        gl_.bufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(data[0])),
                       data.data(), GL_DYNAMIC_DRAW);
    };
    refill(out.position, 0, mesh.positions, 3);
    refill(out.normal, 1, mesh.normals, 3);
    refill(out.uv, 2, mesh.uvs, 2);
    if (!mesh.colorAlphas.empty() && mesh.colorAlphas.size() == mesh.colors.size()) {
        // Colour attribute was uploaded as vec4 when alphas were present at
        // upload time; if originally vec3, sizes differ and the driver
        // falls back to a fresh vec3 fill (alpha then comes from opacity).
        std::vector<core::Vec4> colors4;
        colors4.reserve(mesh.colors.size());
        for (size_t i = 0; i < mesh.colors.size(); ++i)
            colors4.push_back({mesh.colors[i].x, mesh.colors[i].y, mesh.colors[i].z,
                               mesh.colorAlphas[i]});
        refill(out.color, 3, colors4, 4);
    } else {
        refill(out.color, 3, mesh.colors, 3);
    }
    refill(out.tangent, 4, mesh.tangents, 4);
    refill(out.uv1, 5, mesh.uvs1, 2);
    out.effectId = mesh.effectId;
    out.material = mesh.material;
    out.transparent = mesh.transparent;
    out.alphaCutout = mesh.alphaCutout;
    out.opacity = mesh.opacity;
    out.vertexCount = static_cast<std::uint32_t>(mesh.positions.size());
    out.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    if (!mesh.indices.empty()) {
        if (out.indices == 0) gl_.genBuffers(1, &out.indices);
        gl_.bindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.indices);
        gl_.bufferData(GL_ELEMENT_ARRAY_BUFFER,
                       static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(mesh.indices[0])),
                       mesh.indices.data(), GL_DYNAMIC_DRAW);
    }
    gl_.bindVertexArray(0);
}

void GlRenderer::drawMesh(std::uint64_t meshId) {
    auto it = meshes_.find(meshId);
    if (it == meshes_.end()) return;
    if (depthPass_ && it->second.effectId == 19) return;  // sky never casts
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
    // Alpha-tested cutout (bimodal texture alpha on world families,
    // or an explicit per-mesh request such as wheel sidewall/backing
    // quads whose square textures carry transparent corners)
    // discards in the fragment shader and stays opaque for blending
    // and depth; only explicitly transparent meshes blend.
    const bool cutout = texHasAlpha &&
                        (depthPass_ || mesh.alphaCutout ||
                         (mesh.effectId >= 0 && mesh.effectId != 4 && mesh.effectId != 5));
    bool transparent = mesh.transparent && !cutout;
    float alphaScale = mesh.opacity;
    if (mesh.transparent && !(useTexture && texHasAlpha)) alphaScale *= kTransparentAlpha;
    if (GLint loc = gl_.getUniformLocation(program_, "uTex"); loc >= 0) gl_.uniform1i(loc, 0);
    if (GLint loc = gl_.getUniformLocation(program_, "uUseTexture"); loc >= 0)
        gl_.uniform1i(loc, useTexture ? 1 : 0);
    if (GLint loc = gl_.getUniformLocation(program_, "uTint"); loc >= 0)
        gl_.uniform3f(loc, tint_.x, tint_.y, tint_.z);
    {
        auto U = [&](const char* name) {
            auto it = uniformLocations_.find(name);
            return it != uniformLocations_.end() ? it->second : -1;
        };
        auto U3 = [&](const char* name, const core::Vec3& v) {
            if (GLint l = U(name); l >= 0) gl_.uniform3f(l, v.x, v.y, v.z);
        };
        auto U1 = [&](const char* name, float v) {
            if (GLint l = U(name); l >= 0) gl_.uniform1f(l, v);
        };
        auto UI = [&](const char* name, int v) {
            if (GLint l = U(name); l >= 0) gl_.uniform1i(l, v);
        };
        // Camera world position from the rigid view matrix inverse.
        const auto& vm = view_.m;
        core::Vec3 camPos{-(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]),
                          -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]),
                          -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14])};
        U3("uCamPos", camPos);
        UI("uFamily", depthPass_ ? 20 : mesh.effectId);
        UI("uCutout", cutout ? 1 : 0);
        if (GLint l = U("uLightDir[0]"); l >= 0)
            gl_.uniform3fv(l, 3, reinterpret_cast<const float*>(rig_.dir));
        if (GLint l = U("uLightColor[0]"); l >= 0)
            gl_.uniform3fv(l, 3, reinterpret_cast<const float*>(rig_.color));
        U3("uLightDir0", rig_.dir[0]);
        U3("uSunDir", atmosphere_.sunDir);
        U3("uAmbCol", atmosphere_.ambient);
        U3("uDiffCol", atmosphere_.diffuse);
        U3("uFogColor", atmosphere_.fogColor);
        U3("uFogExt", atmosphere_.fogExtinction);
        U1("uFogDistScale", atmosphere_.fogDistanceScale);
        U1("uFogG", atmosphere_.fogSunFalloff);
        const MaterialParams& mp = mesh.material;
        U3("uDiffMin", mp.diffuseMin);
        U3("uEmissive", mp.emissive);
        U3("uDiffRange", mp.diffuseRange);
        U1("uAlphaMin", mp.alphaMin);
        U1("uAlphaRange", mp.alphaRange);
        U3("uSpecMin", mp.specularMin);
        U3("uSpecRange", mp.specularRange);
        U1("uSpecPow", mp.specularPower);
        U1("uEnvMin", mp.envMin);
        U1("uEnvRange", mp.envRange);
        U1("uEnvPow", mp.envPower);
        U1("uCarSpecScale", atmosphere_.carSpecScale);
        bool envBound = false;
        if (boundEnvironment_ != 0) {
            if (auto eit = cubeTextures_.find(boundEnvironment_); eit != cubeTextures_.end()) {
                gl_.activeTexture(GL_TEXTURE1);
                gl_.bindTexture(GL_TEXTURE_CUBE_MAP, eit->second);
                gl_.activeTexture(GL_TEXTURE0);
                envBound = true;
            }
        }
        UI("uEnvEnabled", (envBound && !depthPass_) ? 1 : 0);
        if (GLint l = U("uEnvMap"); l >= 0) gl_.uniform1i(l, 1);
        bool shadowOn = shadowTexture_ != 0 && shadowStrength_ > 0.0f && !depthPass_;
        if (shadowOn) {
            gl_.activeTexture(GL_TEXTURE2);
            gl_.bindTexture(GL_TEXTURE_2D, shadowTexture_);
            gl_.activeTexture(GL_TEXTURE0);
        }
        UI("uShadowEnabled", shadowOn ? 1 : 0);
        UI("uDebugShadow", debugShadow_ ? 1 : 0);
        U1("uShadowStrength", shadowStrength_);
        U1("uShadowTexel", shadowSize_ > 0 ? 1.0f / static_cast<float>(shadowSize_) : 0.0f);
        U1("uShadowTexelWorld", shadowTexelWorld_);
        if (GLint l = U("uShadowMap"); l >= 0) gl_.uniform1i(l, 2);
        if (GLint l = U("uLightViewProj"); l >= 0)
            gl_.uniformMatrix4fv(l, 1, GL_FALSE, shadowViewProj_.m);
        bool useNormal = false, useSpec = false;
        if (boundNormal_ != 0) {
            if (auto nit = textures_.find(boundNormal_); nit != textures_.end()) {
                gl_.activeTexture(GL_TEXTURE3);
                gl_.bindTexture(GL_TEXTURE_2D, nit->second);
                gl_.activeTexture(GL_TEXTURE0);
                useNormal = true;
            }
        }
        if (boundSpecular_ != 0) {
            if (auto sit = textures_.find(boundSpecular_); sit != textures_.end()) {
                gl_.activeTexture(GL_TEXTURE4);
                gl_.bindTexture(GL_TEXTURE_2D, sit->second);
                gl_.activeTexture(GL_TEXTURE0);
                useSpec = true;
            }
        }
        bool useRefl = false;
        if (boundReflection_ != 0 && !reflectPass_) {
            if (auto rit = reflectionTextures_.find(boundReflection_); rit != reflectionTextures_.end()) {
                gl_.activeTexture(GL_TEXTURE5);
                gl_.bindTexture(GL_TEXTURE_2D, rit->second);
                gl_.activeTexture(GL_TEXTURE0);
                useRefl = true;
            }
        }
        UI("uUseNormal", useNormal ? 1 : 0);
        UI("uUseSpec", useSpec ? 1 : 0);
        U1("uReflScale", useRefl ? atmosphere_.roadDampness : 0.0f);
        if (GLint l = U("uViewportSize"); l >= 0)
            gl_.uniform2f(l, static_cast<float>(std::max(width_, 1)),
                          static_cast<float>(std::max(height_, 1)));
        U1("uSpecPowWorld", 11.0f);
        U3("uSpecCol", atmosphere_.specular);
        U3("uSunDirSky", atmosphere_.sunDir);
        U3("uFogRayleigh", atmosphere_.fogRayleigh);
        U3("uFogMie", atmosphere_.fogMie);
        U1("uFogInScatter", atmosphere_.fogInScatter);
        U3("uCloudIntensity", atmosphere_.cloudIntensity);
        {
            static const auto skyClockStart = std::chrono::steady_clock::now();
            float elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() -
                                                         skyClockStart)
                                .count();
            U1("uCloudScroll", elapsed * 0.02f);
        }
        UI("uClipEnabled", reflectPass_ ? 1 : 0);
        U1("uClipZ", reflectClipZ_);
        if (GLint l = U("uNormalMap"); l >= 0) gl_.uniform1i(l, 3);
        if (GLint l = U("uSpecMap"); l >= 0) gl_.uniform1i(l, 4);
        if (GLint l = U("uReflTex"); l >= 0) gl_.uniform1i(l, 5);
    }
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

void GlRenderer::setLightRig(const LightRig& rig) { rig_ = rig; }

void GlRenderer::setAtmosphere(const Atmosphere& atmosphere) { atmosphere_ = atmosphere; }

void GlRenderer::bindEnvironmentMap(std::uint64_t textureId) {
    if (!capturing_) boundEnvironment_ = textureId;
}

void GlRenderer::bindNormalTexture(std::uint64_t textureId) { boundNormal_ = textureId; }

void GlRenderer::bindSpecularTexture(std::uint64_t textureId) { boundSpecular_ = textureId; }

void GlRenderer::bindReflectionTexture(std::uint64_t textureId) {
    if (!reflectPass_) boundReflection_ = textureId;
}

void GlRenderer::deleteTexture(std::uint64_t textureId) {
    if (auto it = textures_.find(textureId); it != textures_.end()) {
        gl_.deleteTextures(1, &it->second);
        textures_.erase(it);
        textureHasAlpha_.erase(textureId);
        return;
    }
    if (auto it = cubeTextures_.find(textureId); it != cubeTextures_.end()) {
        gl_.deleteTextures(1, &it->second);
        cubeTextures_.erase(it);
        if (boundEnvironment_ == textureId) boundEnvironment_ = 0;
        return;
    }
    if (auto it = reflectionTextures_.find(textureId); it != reflectionTextures_.end()) {
        gl_.deleteTextures(1, &it->second);
        reflectionTextures_.erase(it);
        if (boundReflection_ == textureId) boundReflection_ = 0;
        if (reflectionId_ == textureId) reflectionId_ = 0;
    }
}

std::uint64_t GlRenderer::renderReflectionMap(
    const core::Mat4& view, const core::Mat4& proj, float planeZ, int width, int height,
    const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) {
    if (!drawScene || width <= 0 || height <= 0 || !gl_.genFramebuffers) return 0;
    if (reflectionFbo_ == 0 || reflectionW_ != width || reflectionH_ != height) {
        for (auto& [id, tex] : reflectionTextures_) gl_.deleteTextures(1, &tex);
        reflectionTextures_.clear();
        if (reflectionFbo_) gl_.deleteFramebuffers(1, &reflectionFbo_);
        if (reflectionDepth_) gl_.deleteRenderbuffers(1, &reflectionDepth_);
        GLuint tex = 0;
        gl_.genTextures(1, &tex);
        gl_.bindTexture(GL_TEXTURE_2D, tex);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_.texImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                       nullptr);
        gl_.bindTexture(GL_TEXTURE_2D, 0);
        GLuint fbo = 0, depth = 0;
        gl_.genFramebuffers(1, &fbo);
        gl_.genRenderbuffers(1, &depth);
        gl_.bindFramebuffer(GL_FRAMEBUFFER, fbo);
        gl_.bindRenderbuffer(GL_RENDERBUFFER, depth);
        gl_.renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        gl_.framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        gl_.framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        if (gl_.checkFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            gl_.bindFramebuffer(GL_FRAMEBUFFER, 0);
            gl_.deleteFramebuffers(1, &fbo);
            gl_.deleteRenderbuffers(1, &depth);
            gl_.deleteTextures(1, &tex);
            return 0;
        }
        reflectionId_ = nextId_++;
        reflectionTextures_[reflectionId_] = tex;
        reflectionFbo_ = fbo;
        reflectionDepth_ = depth;
        reflectionW_ = width;
        reflectionH_ = height;
    }
    gl_.bindFramebuffer(GL_FRAMEBUFFER, reflectionFbo_);
    glViewport(0, 0, width, height);
    glClearColor(lastClear_.r, lastClear_.g, lastClear_.b, lastClear_.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glFrontFace(GL_CW);
    reflectPass_ = true;
    reflectClipZ_ = planeZ;
    drawScene(view, proj);
    reflectPass_ = false;
    glFrontFace(GL_CCW);
    gl_.bindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
    glViewport(0, 0, width_, height_);
    ++stats_.textures;
    return reflectionId_;
}

void GlRenderer::setShadowStrength(float strength) { shadowStrength_ = strength; }

void GlRenderer::renderShadowMap(
    const core::Mat4& view, const core::Mat4& proj, int size,
    const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawCasters) {
    if (!drawCasters || size <= 0 || !gl_.genFramebuffers) return;
    if (shadowTexture_ == 0 || shadowSize_ != size) {
        if (shadowTexture_) {
            gl_.deleteTextures(1, &shadowTexture_);
            shadowTexture_ = 0;
        }
        if (shadowFbo_) {
            gl_.deleteFramebuffers(1, &shadowFbo_);
            shadowFbo_ = 0;
        }
        GLuint tex = 0;
        gl_.genTextures(1, &tex);
        gl_.bindTexture(GL_TEXTURE_2D, tex);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
        gl_.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        gl_.texImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0, GL_DEPTH_COMPONENT,
                       GL_UNSIGNED_BYTE, nullptr);
        gl_.bindTexture(GL_TEXTURE_2D, 0);
        GLuint fbo = 0;
        gl_.genFramebuffers(1, &fbo);
        gl_.bindFramebuffer(GL_FRAMEBUFFER, fbo);
        gl_.framebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        if (gl_.checkFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            core::logError("gl: shadow framebuffer incomplete");
            gl_.bindFramebuffer(GL_FRAMEBUFFER, 0);
            gl_.deleteFramebuffers(1, &fbo);
            gl_.deleteTextures(1, &tex);
            return;
        }
        shadowTexture_ = tex;
        shadowFbo_ = fbo;
        shadowSize_ = size;
    }
    shadowViewProj_ = proj * view;
    shadowTexelWorld_ = proj.m[0] != 0.0f ? 2.0f / (proj.m[0] * static_cast<float>(size)) : 0.0f;
    gl_.bindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glViewport(0, 0, size, size);
    glClear(GL_DEPTH_BUFFER_BIT);
    depthPass_ = true;
    drawCasters(view, proj);
    depthPass_ = false;
    gl_.bindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
    glViewport(0, 0, width_, height_);
}

std::uint64_t GlRenderer::captureEnvironmentMap(
    const core::Vec3& center, int size,
    const std::function<void(const core::Mat4& view, const core::Mat4& proj)>& drawScene) {
    if (!drawScene || size <= 0 || !gl_.genFramebuffers || !gl_.genTextures) return 0;
    GLuint cube = 0;
    gl_.genTextures(1, &cube);
    gl_.bindTexture(GL_TEXTURE_CUBE_MAP, cube);
    gl_.texParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl_.texParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl_.texParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl_.texParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_.texParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    for (int face = 0; face < 6; ++face)
        gl_.texImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA8, size, size, 0, GL_RGBA,
                       GL_UNSIGNED_BYTE, nullptr);
    gl_.bindTexture(GL_TEXTURE_2D, 0);

    GLuint fbo = 0, depth = 0;
    gl_.genFramebuffers(1, &fbo);
    gl_.genRenderbuffers(1, &depth);
    gl_.bindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl_.bindRenderbuffer(GL_RENDERBUFFER, depth);
    gl_.renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size, size);
    gl_.framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);

    const core::Vec3 dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const core::Vec3 ups[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
    core::Mat4 proj = core::Mat4::perspective(1.5707963f, 1.0f, 0.5f, 100.0f);
    capturing_ = true;
    glClearColor(lastClear_.r, lastClear_.g, lastClear_.b, lastClear_.a);
    bool ok = true;
    for (int face = 0; face < 6 && ok; ++face) {
        gl_.framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, cube, 0);
        if (gl_.checkFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            ok = false;
            break;
        }
        glViewport(0, 0, size, size);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        core::Mat4 view = core::Mat4::lookAt(center, center + dirs[face], ups[face]);
        drawScene(view, proj);
    }
    capturing_ = false;
    gl_.bindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
    gl_.deleteFramebuffers(1, &fbo);
    gl_.deleteRenderbuffers(1, &depth);
    glViewport(0, 0, width_, height_);
    if (!ok) {
        gl_.deleteTextures(1, &cube);
        return 0;
    }
    std::uint64_t id = nextId_++;
    cubeTextures_[id] = cube;
    ++stats_.textures;
    return id;
}

void GlRenderer::setDepthTestEnabled(bool enabled) {
    if (enabled)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
}

void GlRenderer::setWireframe(bool enabled) {
    if (gl_.polygonMode) gl_.polygonMode(GL_FRONT_AND_BACK, enabled ? GL_LINE : GL_FILL);
}

std::optional<FrameCapture> GlRenderer::captureFrame() {
    if (width_ <= 0 || height_ <= 0) return std::nullopt;
    if (!presented_) presentPost();
    FrameCapture capture;
    capture.width = width_;
    capture.height = height_;
    capture.rgba.resize(static_cast<size_t>(width_ * height_ * 4));
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, capture.rgba.data());
    return capture;
}

RendererStats GlRenderer::stats() const { return stats_; }

}  // namespace nfsmw::render
