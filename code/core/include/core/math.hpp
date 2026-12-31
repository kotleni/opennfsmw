// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cmath>

namespace nfsmw::core {

struct Vec2 {
    float x = 0, y = 0;
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3& operator+=(const Vec3& o) {
        x += o.x;
        y += o.y;
        z += o.z;
        return *this;
    }
    float length() const { return std::sqrt(x * x + y * y + z * z); }
    Vec3 normalized() const {
        float len = length();
        return len > 0.0f ? (*this) * (1.0f / len) : Vec3{};
    }
};

inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
};

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
};

// Column-major 4x4, matching OpenGL/Vulkan clip conventions closely enough
// for the abstract layer; drivers convert if a backend ever needs otherwise.
struct Mat4 {
    float m[16] = {};

    static Mat4 identity() {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }

    Mat4 operator*(const Mat4& o) const {
        Mat4 r{};
        for (int c = 0; c < 4; ++c)
            for (int row = 0; row < 4; ++row) {
                float sum = 0;
                for (int k = 0; k < 4; ++k) sum += m[k * 4 + row] * o.m[c * 4 + k];
                r.m[c * 4 + row] = sum;
            }
        return r;
    }

    static Mat4 perspective(float fovyRadians, float aspect, float nearPlane, float farPlane) {
        Mat4 r{};
        float t = std::tan(fovyRadians * 0.5f);
        r.m[0] = 1.0f / (aspect * t);
        r.m[5] = 1.0f / t;
        r.m[10] = (farPlane + nearPlane) / (nearPlane - farPlane);
        r.m[11] = -1.0f;
        r.m[14] = (2.0f * farPlane * nearPlane) / (nearPlane - farPlane);
        return r;
    }

    // Right-handed view matrix: camera at `eye` looking at `center`.
    static Mat4 lookAt(const Vec3& eye, const Vec3& center, const Vec3& up) {
        Vec3 fwd = (center - eye).normalized();
        Vec3 right = cross(fwd, up).normalized();
        Vec3 trueUp = cross(right, fwd);
        Mat4 r = identity();
        r.m[0] = right.x;
        r.m[4] = right.y;
        r.m[8] = right.z;
        r.m[12] = -dot(right, eye);
        r.m[1] = trueUp.x;
        r.m[5] = trueUp.y;
        r.m[9] = trueUp.z;
        r.m[13] = -dot(trueUp, eye);
        r.m[2] = -fwd.x;
        r.m[6] = -fwd.y;
        r.m[10] = -fwd.z;
        r.m[14] = dot(fwd, eye);
        return r;
    }

    // Left/right/bottom/top in view space, near/far clip distances (positive).
    static Mat4 orthographic(float left, float right, float bottom, float top, float nearPlane,
                             float farPlane) {
        Mat4 r = identity();
        r.m[0] = 2.0f / (right - left);
        r.m[5] = 2.0f / (top - bottom);
        r.m[10] = 1.0f / (nearPlane - farPlane);
        r.m[12] = -(right + left) / (right - left);
        r.m[13] = -(top + bottom) / (top - bottom);
        r.m[14] = nearPlane / (nearPlane - farPlane);
        return r;
    }

    static Mat4 rotationZ(float radians) {
        Mat4 r = identity();
        float c = std::cos(radians), s = std::sin(radians);
        r.m[0] = c;
        r.m[1] = s;
        r.m[4] = -s;
        r.m[5] = c;
        return r;
    }

    static Mat4 rotationX(float radians) {
        Mat4 r = identity();
        float c = std::cos(radians), s = std::sin(radians);
        r.m[5] = c;
        r.m[6] = s;
        r.m[9] = -s;
        r.m[10] = c;
        return r;
    }

    static Mat4 rotationY(float radians) {
        Mat4 r = identity();
        float c = std::cos(radians), s = std::sin(radians);
        r.m[0] = c;
        r.m[2] = -s;
        r.m[8] = s;
        r.m[10] = c;
        return r;
    }

    static Mat4 translation(const Vec3& v) {
        Mat4 r = identity();
        r.m[12] = v.x;
        r.m[13] = v.y;
        r.m[14] = v.z;
        return r;
    }
};

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
    static Quat identity() { return {}; }
    static Quat fromAxisAngle(const Vec3& axis, float radians) {
        Vec3 a = axis.normalized();
        float s = std::sin(radians * 0.5f);
        return {a.x * s, a.y * s, a.z * s, std::cos(radians * 0.5f)};
    }
    Quat operator*(const Quat& o) const {
        return {w * o.x + x * o.w + y * o.z - z * o.y, w * o.y - x * o.z + y * o.w + z * o.x,
                w * o.z + x * o.y - y * o.x + z * o.w, w * o.w - x * o.x - y * o.y - z * o.z};
    }
    float length() const { return std::sqrt(x * x + y * y + z * z + w * w); }
    Quat normalized() const {
        float len = length();
        if (len <= 0.0f) return identity();
        return {x / len, y / len, z / len, w / len};
    }
};

}  // namespace nfsmw::core
