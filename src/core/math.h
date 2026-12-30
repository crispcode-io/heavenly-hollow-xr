// Minimal vector / quaternion / matrix math. Column-major matrices (OpenGL convention).
#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>

constexpr float kPi = 3.14159265358979f;

struct vec2 { float x = 0, y = 0; };
struct vec3 {
    float x = 0, y = 0, z = 0;
    vec3() = default;
    constexpr vec3(float a, float b, float c) : x(a), y(b), z(c) {}
    vec3 operator+(const vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    vec3 operator-(const vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    vec3 operator-() const { return {-x, -y, -z}; }
    vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
    vec3& operator+=(const vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    vec3& operator-=(const vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
};
struct vec4 {
    float x = 0, y = 0, z = 0, w = 0;
    vec4() = default;
    constexpr vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
    vec4(const vec3& v, float d) : x(v.x), y(v.y), z(v.z), w(d) {}
};

inline float dot(const vec3& a, const vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline vec3 cross(const vec3& a, const vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(const vec3& a) { return std::sqrt(dot(a, a)); }
inline vec3 normalize(const vec3& a) { float l = length(a); return l > 1e-12f ? a / l : vec3(0, 0, 0); }
inline vec3 lerp(const vec3& a, const vec3& b, float t) { return a + (b - a) * t; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float saturate(float v) { return clampf(v, 0.f, 1.f); }
inline float smoothstep(float e0, float e1, float x) { float t = saturate((x - e0) / (e1 - e0)); return t * t * (3.f - 2.f * t); }

struct quat {
    float x = 0, y = 0, z = 0, w = 1;
    quat() = default;
    constexpr quat(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
    static quat axisAngle(const vec3& axis, float angle) {
        vec3 n = normalize(axis); float s = std::sin(angle * 0.5f);
        return {n.x * s, n.y * s, n.z * s, std::cos(angle * 0.5f)};
    }
    quat operator*(const quat& b) const {
        return {w * b.x + x * b.w + y * b.z - z * b.y,
                w * b.y - x * b.z + y * b.w + z * b.x,
                w * b.z + x * b.y - y * b.x + z * b.w,
                w * b.w - x * b.x - y * b.y - z * b.z};
    }
    quat conj() const { return {-x, -y, -z, w}; }
    vec3 rotate(const vec3& v) const {
        vec3 u(x, y, z);
        vec3 t = cross(u, v) * 2.f;
        return v + t * w + cross(u, t);
    }
};
inline quat normalize(const quat& q) {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 0 ? quat(q.x / l, q.y / l, q.z / l, q.w / l) : quat();
}
inline quat slerp(quat a, quat b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0) { b = {-b.x, -b.y, -b.z, -b.w}; d = -d; }
    if (d > 0.9995f) {
        return normalize(quat(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t), lerpf(a.w, b.w, t)));
    }
    float th = std::acos(d), s = std::sin(th);
    float wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
    return {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
}

struct Pose {
    vec3 p;
    quat q;
    vec3 transform(const vec3& v) const { return p + q.rotate(v); }
    vec3 inverseTransform(const vec3& v) const { return q.conj().rotate(v - p); }
    Pose operator*(const Pose& b) const { return {transform(b.p), q * b.q}; }
    Pose inverse() const { quat c = q.conj(); return {c.rotate(-p), c}; }
};

struct mat4 {
    float m[16];  // column-major: m[col*4 + row]
    static mat4 identity() { mat4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
    float& operator()(int row, int col) { return m[col * 4 + row]; }
    float operator()(int row, int col) const { return m[col * 4 + row]; }
    mat4 operator*(const mat4& b) const {
        mat4 r{};
        for (int c = 0; c < 4; ++c)
            for (int rr = 0; rr < 4; ++rr) {
                float s = 0;
                for (int k = 0; k < 4; ++k) s += (*this)(rr, k) * b(k, c);
                r(rr, c) = s;
            }
        return r;
    }
    vec3 transformPoint(const vec3& v) const {
        return {m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12],
                m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13],
                m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14]};
    }
    static mat4 fromPose(const Pose& p, const vec3& scale = vec3(1, 1, 1)) {
        const quat& q = p.q;
        float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
        mat4 r{};
        r.m[0] = (1 - 2 * (yy + zz)) * scale.x; r.m[1] = 2 * (xy + wz) * scale.x;       r.m[2] = 2 * (xz - wy) * scale.x;
        r.m[4] = 2 * (xy - wz) * scale.y;       r.m[5] = (1 - 2 * (xx + zz)) * scale.y; r.m[6] = 2 * (yz + wx) * scale.y;
        r.m[8] = 2 * (xz + wy) * scale.z;       r.m[9] = 2 * (yz - wx) * scale.z;       r.m[10] = (1 - 2 * (xx + yy)) * scale.z;
        r.m[12] = p.p.x; r.m[13] = p.p.y; r.m[14] = p.p.z; r.m[15] = 1;
        return r;
    }
    static mat4 translation(const vec3& t) { mat4 r = identity(); r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z; return r; }
    static mat4 scaling(const vec3& s) { mat4 r = identity(); r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z; return r; }
    // View matrix = inverse of a rigid camera pose.
    static mat4 viewFromPose(const Pose& cam) { return fromPose(cam.inverse()); }
    // OpenXR-style asymmetric frustum (tangents of half-angles), GL clip space z in [-1,1].
    static mat4 projectionFov(float tanL, float tanR, float tanU, float tanD, float n, float f) {
        mat4 r{};
        float w = tanR - tanL, h = tanU - tanD;
        r.m[0] = 2 / w; r.m[8] = (tanR + tanL) / w;
        r.m[5] = 2 / h; r.m[9] = (tanU + tanD) / h;
        r.m[10] = -(f + n) / (f - n); r.m[14] = -2 * f * n / (f - n);
        r.m[11] = -1;
        return r;
    }
};

// Small fast deterministic RNG (xorshift32).
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed = 0x9E3779B9u) : s(seed ? seed : 1) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uniform() { return (next() >> 8) * (1.0f / 16777216.0f); }            // [0,1)
    float range(float a, float b) { return a + (b - a) * uniform(); }
};

inline float hash2(int x, int y) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float(h ^ (h >> 16)) * (1.0f / 4294967296.0f);
}
inline float valueNoise(float x, float y) {
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    float a = hash2(ix, iy), b = hash2(ix + 1, iy), c = hash2(ix, iy + 1), d = hash2(ix + 1, iy + 1);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}
