#include "render/renderer.h"
#include "game/garden_walk.h"
#include "game/garden_lanterns.h"
#if defined(__APPLE__)
#include "platform/desktop/mac_garden_view.h"
#endif
#include <thread>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "core/log.h"
#include "game/text.h"
#include "render/shaders.h"
#if defined(__APPLE__)
#include "platform/desktop/mac_journal.h"
#endif

namespace {
constexpr float kPostScale = 2.6f;   // the lantern post with MENU and NOTES: the garden lantern at post height

struct FrameUBO {
    float viewProj[2][16];
    float view[2][16];
    float camPos[2][4];
    float simToWorld[16];
    float worldToSim[16];
    float lightVP[16];
    float lightDir[4];
    float lightSim[4];
    float params[4];
    float sunCol[4];
    float skyCol[4];
    float groundCol[4];
    float horizon[4];
    float pointPos[4][4];
    float pointCol[4][4];
    int32_t grid[4];
};

inline uint16_t f2h(float f) {
#if defined(__aarch64__)
    __fp16 h = (__fp16)f;
    uint16_t r;
    std::memcpy(&r, &h, 2);
    return r;
#else
    uint32_t x;
    std::memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = int32_t((x >> 23) & 0xff) - 127 + 15;
    uint32_t mant = x & 0x7fffffu;
    if (e <= 0) return uint16_t(sign);
    if (e >= 31) return uint16_t(sign | 0x7c00u);
    return uint16_t(sign | ((uint32_t(e) << 10) + ((mant + 0x1000u) >> 13)));
#endif
}
inline uint8_t u8(float v) { return uint8_t(clampf(v, 0.f, 1.f) * 255.f + 0.5f); }

mat4 lookAt(vec3 eye, vec3 target, vec3 up) {
    vec3 f = normalize(target - eye), s = normalize(cross(f, up)), u = cross(s, f);
    mat4 m = mat4::identity();
    m.m[0] = s.x; m.m[4] = s.y; m.m[8] = s.z; m.m[12] = -dot(s, eye);
    m.m[1] = u.x; m.m[5] = u.y; m.m[9] = u.z; m.m[13] = -dot(u, eye);
    m.m[2] = -f.x; m.m[6] = -f.y; m.m[10] = -f.z; m.m[14] = dot(f, eye);
    return m;
}
mat4 ortho(float l, float r, float b, float t, float n, float f) {
    mat4 m{};
    m.m[0] = 2 / (r - l); m.m[5] = 2 / (t - b); m.m[10] = -2 / (f - n);
    m.m[12] = -(r + l) / (r - l); m.m[13] = -(t + b) / (t - b); m.m[14] = -(f + n) / (f - n); m.m[15] = 1;
    return m;
}
vec3 mixv(vec3 a, vec3 b, float t) { return a + (b - a) * clampf(t, 0.f, 1.f); }
const int kGL_DEPTH_COMPONENT24 = 0x81A6;
}  // namespace

// The colour of loose ground being carried, from what it is made of: the same sand, soil and snow as the ground.
static vec3 loadColour(float moist, float dirt, float snow) {
    float wet = smoothstep(0.10f, 0.75f, moist);
    vec3 sand = mixv(vec3(0.66f, 0.56f, 0.41f), vec3(0.35f, 0.29f, 0.23f), wet);
    vec3 soil = mixv(vec3(0.215f, 0.155f, 0.125f), vec3(0.085f, 0.066f, 0.062f), wet);
    return mixv(mixv(sand, soil, clampf(dirt, 0.f, 1.f)), vec3(0.84f, 0.87f, 0.99f), clampf(snow, 0.f, 1.f));
}

// Where a lantern prop's light is, in sim space (the lantern hangs off to one side of its post).
static vec3 lanternAt(const Prop& p) {
    float c = std::cos(p.yaw), s = std::sin(p.yaw);
    return {p.p.x + c * kLanternAt.x, p.p.y + kLanternAt.y, p.p.z - s * kLanternAt.x};
}

SkyLight skyAt(float hours, float overcast) {
    SkyLight s;
    hours = std::fmod(std::fmod(hours, 24.f) + 24.f, 24.f);
    // Day: the sun crosses from the left (morning) to the right (evening) on the player's side.
    float u = clampf((hours - 6.f) / 13.f, 0.f, 1.f);
    float az = kPi * (1.f - u);
    float el = (6.f + 46.f * std::sin(u * kPi)) * kPi / 180.f;
    vec3 dayDir = normalize(vec3(std::cos(az) * std::cos(el), std::sin(el), 0.55f * std::sin(az) * std::cos(el) + 0.12f));
    float low = 1.f - smoothstep(6.f, 30.f, el * 180.f / kPi);
    // The picture is built on a warm key and a cool fill: cream sunlight, violet-blue sky light in the shadows and a
    // mossy green bounce from below. That split is what makes clay forms read as round and the set as painted.
    vec3 sun = mixv(vec3(1.0f, 0.92f, 0.78f) * 2.3f, vec3(1.0f, 0.50f, 0.28f) * 1.9f, low);
    vec3 sky = mixv(vec3(0.36f, 0.44f, 0.74f) * 0.80f, vec3(0.50f, 0.36f, 0.56f) * 0.80f, low);
    vec3 ground = mixv(vec3(0.34f, 0.44f, 0.32f), vec3(0.42f, 0.30f, 0.30f), low) * 0.75f;
    vec3 horizon = mixv(vec3(0.80f, 0.86f, 0.92f), vec3(0.95f, 0.62f, 0.45f), low);
    // Night: moonlight, dim blue sky.
    float night = 0;
    if (hours < 6.f) night = 1.f - smoothstep(4.8f, 6.0f, hours);
    else if (hours > 19.f) night = smoothstep(19.0f, 20.3f, hours);
    vec3 moonDir = normalize(vec3(-0.35f, 0.80f, 0.30f));
    s.sunDir = normalize(mixv(dayDir, moonDir, night));
    s.sun = mixv(sun, vec3(0.30f, 0.46f, 0.95f) * 0.42f, night);         // moonlight: cold and clear
    s.sky = mixv(sky, vec3(0.026f, 0.036f, 0.095f), night);
    s.ground = mixv(ground, vec3(0.012f, 0.024f, 0.036f), night);
    s.horizon = mixv(horizon, vec3(0.08f, 0.11f, 0.20f), night);
    // Moonmist: the whole day leans cool, and cloud takes the sun down to a soft grey light from everywhere.
    float oc = clampf(overcast, 0.f, 1.f) * (1.f - night);
    float sunL = (s.sun.x + s.sun.y + s.sun.z) / 3.f;
    auto mul = [](vec3 x, vec3 y) { return vec3(x.x * y.x, x.y * y.y, x.z * y.z); };
    // Under cloud the key stays a little warm and the fill goes violet: soft, but never flat grey.
    s.sun = mixv(s.sun, vec3(1.0f, 0.93f, 0.82f) * (sunL * 0.36f), oc);
    s.sky = mixv(s.sky, vec3(0.32f, 0.37f, 0.58f) * 0.85f, oc * (1.f - night));
    s.ground = mixv(s.ground, vec3(0.20f, 0.30f, 0.27f), oc * 0.8f);
    s.horizon = mixv(s.horizon, vec3(0.62f, 0.68f, 0.75f), oc);
    s.night = night;
    s.exposure = 0.94f + 0.50f * night - 0.08f * oc;   // rainy days are a little dim
    return s;
}

Renderer::Program Renderer::build(const char* vs, const char* fs, const char* name, bool singleView, bool twoTargets) {
    std::string vpre, fpre;
    if (opt_.gles) {
        if (opt_.multiview && !singleView) {
            vpre = "#version 300 es\n#extension GL_OVR_multiview2 : require\nlayout(num_views = 2) in;\n"
                   "#define VIEW_ID int(gl_ViewID_OVR)\n";
        } else if (singleView) {
            vpre = "#version 300 es\n#define VIEW_ID 0\n";
        } else {
            vpre = "#version 300 es\nuniform int uViewId;\n#define VIEW_ID uViewId\n";
        }
        vpre += "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
        fpre = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision mediump sampler2D;\n";
    } else {
        vpre = singleView ? "#version 330 core\n#define VIEW_ID 0\n" : "#version 330 core\nuniform int uViewId;\n#define VIEW_ID uViewId\n";
        fpre = "#version 330 core\n";
    }
    // Every fragment shader writes oColor in shade(); main() tone-maps and encodes it.
    std::string fmain = std::string(
                            "out vec4 fragOut;\nvec4 oColor;\nfloat oGrade = 1.0;\nvoid shade();\n"
                            "vec3 aces(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }\n"
                            "void main() {\n    shade();\n    vec3 c = aces(max(oColor.rgb, vec3(0.0)) * uGroundCol.w);\n"
                            // Moonmist grade: a little colour taken out and the whole picture leaned cool, more so under cloud.
                            "    float oc = float(uGrid.w) * 0.01;\n"
                            "    float lum = dot(c, vec3(0.30, 0.59, 0.11));\n"
                            // Colour is kept (a touch richer in the sun, a touch quieter under cloud); the shadows lean to
                            // indigo and the lights to cream, the way the key art is painted.
                            "    vec3 gr = mix(vec3(lum), c, mix(1.12, 0.98, oc));\n"
                            "    gr *= mix(vec3(0.90, 0.95, 1.09), vec3(1.05, 1.0, 0.93), smoothstep(0.04, 0.70, lum));\n"
                            "    c = mix(c, gr, oGrade);\n") +
                        (opt_.manualGamma ? "    fragOut = vec4(pow(c, vec3(1.0 / 2.2)), oColor.a);\n" : "    fragOut = vec4(c, oColor.a);\n") +
                        "}\n";
    if (twoTargets)
        fmain = "layout(location = 0) out vec4 fragOut;\nlayout(location = 1) out vec4 fragOut1;\nvec4 oColor;\nvec4 oColor1;\n"
                "void shade();\nvoid main() {\n    shade();\n    fragOut = oColor;\n    fragOut1 = oColor1;\n}\n";
    std::string vsrc = vpre + shaders::kFrameBlock + shaders::kNoise + vs;
    std::string fsrc = fpre + shaders::kFrameBlock + shaders::kNoise + shaders::kFSCommon + fmain + fs;
    auto compile = [&](GLenum type, const std::string& src) -> GLuint {
        GLuint s = glCreateShader(type);
        const char* p = src.c_str();
        glShaderSource(s, 1, &p, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(s, sizeof(log), nullptr, log);
            LOGE("Shader %s (%s) failed:\n%s", name, type == GL_VERTEX_SHADER ? "vs" : "fs", log);
        }
        return s;
    };
    GLuint v = compile(GL_VERTEX_SHADER, vsrc), f = compile(GL_FRAGMENT_SHADER, fsrc);
    Program p;
    p.id = glCreateProgram();
    glAttachShader(p.id, v);
    glAttachShader(p.id, f);
    glLinkProgram(p.id);
    GLint ok = 0;
    glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p.id, sizeof(log), nullptr, log);
        LOGE("Program %s link failed:\n%s", name, log);
        p.id = 0;
        return p;
    }
    glDeleteShader(v);
    glDeleteShader(f);
    GLuint bi = glGetUniformBlockIndex(p.id, "Frame");
    if (bi != GL_INVALID_INDEX) glUniformBlockBinding(p.id, bi, 0);
    p.viewId = glGetUniformLocation(p.id, "uViewId");
    p.model = glGetUniformLocation(p.id, "uModel");
    p.mat = glGetUniformLocation(p.id, "uMat");
    p.tint = glGetUniformLocation(p.id, "uTint");
    p.extra = glGetUniformLocation(p.id, "uExtra");
    p.water = glGetUniformLocation(p.id, "uWater");
    p.stride = glGetUniformLocation(p.id, "uStride");
    glUseProgram(p.id);
    const char* samplers[] = {"uState", "uShade", "uFlow", "uDetail", "uShadow", "uWaterN", "uGround", "uLit", "uIrr", "uAlbedo", "uAtlas", "uPalette"};
    for (int k = 0; k < 12; ++k) {
        GLint loc = glGetUniformLocation(p.id, samplers[k]);
        if (loc >= 0) glUniform1i(loc, k);
    }
    return p;
}

Renderer::GpuMesh Renderer::upload(const MeshData& m, bool instanced) {
    GpuMesh g;
    if (m.i.empty()) return g;
    glGenVertexArrays(1, &g.vao);
    glBindVertexArray(g.vao);
    glGenBuffers(1, &g.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
    glBufferData(GL_ARRAY_BUFFER, m.v.size() * sizeof(Vertex), m.v.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &g.ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, m.i.size() * sizeof(uint32_t), m.i.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)24);
    if (instanced) {
        glBindBuffer(GL_ARRAY_BUFFER, instVbo_);
        glEnableVertexAttribArray(3);
        glVertexAttribDivisor(3, 1);
        glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 32, (void*)0);
        glEnableVertexAttribArray(4);
        glVertexAttribDivisor(4, 1);
        glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 32, (void*)16);
    }
    glBindVertexArray(0);
    g.count = GLsizei(m.i.size());
    return g;
}

void Renderer::release(GpuMesh& m) {
    if (m.vao) glDeleteVertexArrays(1, &m.vao);
    if (m.vbo) glDeleteBuffers(1, &m.vbo);
    if (m.ibo) glDeleteBuffers(1, &m.ibo);
    m = {};
}

void Renderer::makeDetailTextures() {
    const int S = 256;
    std::vector<uint8_t> det(size_t(S) * S * 4), wn(size_t(S) * S * 4);
    auto worley = [&](float u, float v, int N, int seed, float& f1, float& f2) {
        float x = u * N, y = v * N;
        int ix = int(std::floor(x)), iy = int(std::floor(y));
        f1 = f2 = 9.f;
        for (int dj = -1; dj <= 1; ++dj)
            for (int di = -1; di <= 1; ++di) {
                int cx = ix + di, cy = iy + dj;
                int wx = ((cx % N) + N) % N, wy = ((cy % N) + N) % N;
                float px = cx + 0.1f + 0.8f * hash2(wx * 7 + seed, wy * 13 + seed);
                float py = cy + 0.1f + 0.8f * hash2(wx * 11 + seed, wy * 5 + seed + 1);
                float d = std::sqrt((x - px) * (x - px) + (y - py) * (y - py));
                if (d < f1) { f2 = f1; f1 = d; } else if (d < f2) f2 = d;
            }
    };
    auto pnoise = [&](float u, float v, int P, int seed) {
        float x = u * P, y = v * P;
        int ix = int(std::floor(x)), iy = int(std::floor(y));
        float fx = x - ix, fy = y - iy;
        fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
        auto h = [&](int i, int j) { return hash2(((i % P) + P) % P + seed, ((j % P) + P) % P - seed); };
        return lerpf(lerpf(h(ix, iy), h(ix + 1, iy), fx), lerpf(h(ix, iy + 1), h(ix + 1, iy + 1), fx), fy);
    };
    // Integer wave vectors keep the ripple normal map tileable.
    struct Wave { int kx, ky; float a, ph; };
    std::vector<Wave> w1, w2;
    Rng rng(99);
    for (int k = 0; k < 14; ++k) {
        int kx = int(rng.range(-9, 9)), ky = int(rng.range(-9, 9));
        if (kx == 0 && ky == 0) kx = 5;
        float len = std::sqrt(float(kx * kx + ky * ky));
        w1.push_back({kx, ky, 0.9f / len, rng.range(0, 6.28f)});
    }
    for (int k = 0; k < 8; ++k) {
        int kx = int(rng.range(-3, 4)), ky = int(rng.range(-3, 4));
        if (kx == 0 && ky == 0) ky = 2;
        float len = std::sqrt(float(kx * kx + ky * ky));
        w2.push_back({kx, ky, 0.7f / len, rng.range(0, 6.28f)});
    }
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x) {
            float u = (x + 0.5f) / S, v = (y + 0.5f) / S;
            float f1, f2;
            worley(u, v, 6, 3, f1, f2);
            float caus = std::exp(-(f2 - f1) * 7.f);
            worley(u, v, 12, 17, f1, f2);
            float lace = 1.f - smoothstep(0.f, 0.22f, f2 - f1);
            lace = clampf(lace * 0.85f + 0.15f * pnoise(u, v, 24, 5), 0.f, 1.f);
            float n = pnoise(u, v, 8, 1) * 0.5f + pnoise(u, v, 16, 2) * 0.3f + pnoise(u, v, 32, 3) * 0.2f;
            uint8_t* d = &det[(size_t(y) * S + x) * 4];
            // Alpha: scattered pebbles (dark) and shell grit (light) on a 12 x 12 jittered lattice.
            float peb = 0.5f;
            {
                const int P = 12;
                float px = u * P, py = v * P;
                int ix = int(std::floor(px)), iy = int(std::floor(py));
                for (int dj = -1; dj <= 1; ++dj)
                    for (int di = -1; di <= 1; ++di) {
                        int cx = ix + di, cy = iy + dj, wx = ((cx % P) + P) % P, wy = ((cy % P) + P) % P;
                        float pick = hash2(wx * 3 + 40, wy * 5 + 9);
                        if (pick > 0.34f) continue;
                        float ox = cx + 0.2f + 0.6f * hash2(wx + 70, wy + 3), oy = cy + 0.2f + 0.6f * hash2(wx + 5, wy + 90);
                        float r = 0.10f + 0.12f * hash2(wx + 11, wy + 23);
                        float dd = std::sqrt((px - ox) * (px - ox) + (py - oy) * (py - oy));
                        float k = 1.f - smoothstep(r * 0.7f, r, dd);
                        peb = lerpf(peb, pick < 0.16f ? 0.20f : 0.62f, k);
                    }
            }
            d[0] = u8(caus); d[1] = u8(lace); d[2] = u8(n); d[3] = u8(peb);
            float gx = 0, gy = 0, hx = 0, hy = 0;
            for (const Wave& wv : w1) {
                float c = std::cos(2 * kPi * (wv.kx * u + wv.ky * v) + wv.ph) * wv.a;
                gx += c * wv.kx; gy += c * wv.ky;
            }
            for (const Wave& wv : w2) {
                float c = std::cos(2 * kPi * (wv.kx * u + wv.ky * v) + wv.ph) * wv.a;
                hx += c * wv.kx; hy += c * wv.ky;
            }
            uint8_t* o = &wn[(size_t(y) * S + x) * 4];
            o[0] = u8(0.5f - gx * 0.08f); o[1] = u8(0.5f - gy * 0.08f);
            o[2] = u8(0.5f - hx * 0.15f); o[3] = u8(0.5f - hy * 0.15f);
        }
    auto make = [&](GLuint& tex, const std::vector<uint8_t>& px) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, S, S, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    };
    make(texDetail_, det);
    make(texWaterN_, wn);
}

bool Renderer::init(const RenderOptions& opt) {
    opt_ = opt;
#if !defined(__ANDROID__)
    if (std::getenv("SANDBOX_NO_ETC2")) { etc2Ok_ = false; LOGI("Renderer: SANDBOX_NO_ETC2, creature textures unpacked on the CPU"); }
#endif
    glGenBuffers(1, &instVbo_);
    sand_ = build(shaders::kSandVS, shaders::kSandFS, "sand");
    water_ = build(shaders::kWaterVS, shaders::kWaterFS, "water");
    mesh_ = build(shaders::kMeshVS, shaders::kMeshFS, "mesh");
    inst_ = build(shaders::kInstVS, shaders::kInstFS, "inst");
    particle_ = build(shaders::kParticleVS, shaders::kParticleFS, "particle");
    skirt_ = build(shaders::kSkirtVS, shaders::kSkirtFS, "skirt");
    bake_ = build(shaders::kBakeVS, shaders::kBakeFS, "bake", true, true);
    skin_ = build(shaders::kSkinVS, shaders::kSkinFS, "skin");
    skinToon_ = skin_.id ? glGetUniformLocation(skin_.id, "uToon") : -1;
    ui_ = build(shaders::kUiVS, shaders::kUiFS, "ui");
    mist_ = build(shaders::kMistVS, shaders::kMistFS, "mist");
    glow_ = build(shaders::kGlowVS, shaders::kGlowFS, "glow");
    glGenVertexArrays(1, &mistVao_);
    glGenVertexArrays(1, &glowVao_);
    glBindVertexArray(glowVao_);
    glGenBuffers(1, &glowVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, glowVbo_);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 32, (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 32, (void*)16);
    glVertexAttribDivisor(0, 1);
    glVertexAttribDivisor(1, 1);
    glBindVertexArray(0);
    if (opt_.shadowSize > 0) {
        shTerrain_ = build(shaders::kShadowTerrainVS, shaders::kShadowFS, "shadow-terrain", true);
        shMesh_ = build(shaders::kShadowMeshVS, shaders::kShadowFS, "shadow-mesh", true);
        shInst_ = build(shaders::kShadowInstVS, shaders::kShadowFS, "shadow-inst", true);
        shSkin_ = build(shaders::kShadowSkinVS, shaders::kShadowFS, "shadow-skin", true);
        shBlob_ = build(shaders::kShadowBlobVS, shaders::kShadowFS, "shadow-blob", true);
        glGenTextures(1, &shadowTex_);
        glBindTexture(GL_TEXTURE_2D, shadowTex_);
        glTexStorage2D(GL_TEXTURE_2D, 1, kGL_DEPTH_COMPONENT24, opt_.shadowSize, opt_.shadowSize);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        glGenFramebuffers(1, &shadowFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex_, 0);
        GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
        GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (st != GL_FRAMEBUFFER_COMPLETE || !shTerrain_.id || !shMesh_.id || !shInst_.id) {
            LOGW("Shadow map unavailable (fbo 0x%x)", st);
            opt_.shadowSize = 0;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    makeDetailTextures();

    glGenBuffers(1, &ubo_);
    glBindBuffer(GL_UNIFORM_BUFFER, ubo_);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(FrameUBO), nullptr, GL_DYNAMIC_DRAW);

    // frame_ and contact_ depend on the plot size; prepare() builds them.
    scoop_ = upload(makeScoop());
    dome_ = upload(makeLoadHeap());
    bottle_ = upload(makeBottle());
    basket_ = upload(makeBasket());
    for (int k = 0; k < 4; ++k) {
        // The overgrown start's stones: warm weathered grey, a little moss on what faces up.
        const vec3 radii = {0.026f, 0.016f, 0.022f};
        MeshData rk = makeRock(9101u + uint32_t(k) * 7919u, radii);
        for (size_t q = 0; q < rk.v.size(); ++q) {
            Vertex& v = rk.v[q];
            // Soften the facets: the ellipsoid's own normal, with a little of the flat one kept.
            vec3 sm = normalize(vec3(v.px / (radii.x * radii.x), v.py / (radii.y * radii.y), v.pz / (radii.z * radii.z)));
            vec3 nn = normalize(sm * 0.7f + vec3(v.nx, v.ny, v.nz) * 0.3f);
            const bool top = v.ny > 0.90f;
            v.nx = nn.x; v.ny = nn.y; v.nz = nn.z;
            // One stone, one colour: a soft mottle across it, not a patchwork of facets.
            const float l = 0.92f + 0.08f * std::sin(v.px * 310.f + v.pz * 190.f) * std::cos(v.pz * 260.f - v.py * 150.f);
            float r = 158.f * 0.62f * l, gg = 145.f * 0.61f * l, b = 132.f * 0.60f * l;
            (void)top;
            v.r = uint8_t(std::min(255.f, r)); v.g = uint8_t(std::min(255.f, gg)); v.b = uint8_t(std::min(255.f, b));
        }
        messRock_[k] = upload(rk);
    }
    trigger_ = upload(makeTrigger());
    flag_ = upload(makeFlag());
    bucket_ = upload(makeBucket());
    {
        MeshData panel;
        float hw = Game::kButtonW * 0.5f, hh = Game::kButtonH * 0.5f;
        appendBox(panel, {-hw, -hh, -0.004f}, {hw, hh, -0.001f}, rgb(1, 1, 1));
        menuPanel_ = upload(panel);
    }
    rake_ = upload(makeRake());
    hoe_ = upload(makeHoe());
    for (int k = 0; k < kLegacyMeshes; ++k) visitorMesh_[k] = upload(makeVisitor(k));
    shears_ = upload(makeShears());
    sphere_ = upload(makeSphere(0.011f, 16, rgb(0.95f, 0.95f, 0.95f)));
    {
        // Blob shadows: a unit sphere of 64 triangles, instanced with three matrix rows each (kShadowBlobVS).
        const MeshData blob = makeSphere(1.f, 8, rgb(1, 1, 1));
        glGenVertexArrays(1, &blobVao_);
        glBindVertexArray(blobVao_);
        glGenBuffers(1, &blobVbo_);
        glBindBuffer(GL_ARRAY_BUFFER, blobVbo_);
        glBufferData(GL_ARRAY_BUFFER, blob.v.size() * sizeof(Vertex), blob.v.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &blobIbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, blobIbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, blob.i.size() * sizeof(uint32_t), blob.i.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
        glGenBuffers(1, &blobInstVbo_);
        glBindBuffer(GL_ARRAY_BUFFER, blobInstVbo_);
        for (int r = 0; r < 3; ++r) {
            glEnableVertexAttribArray(5 + r);
            glVertexAttribPointer(5 + r, 4, GL_FLOAT, GL_FALSE, 48, (void*)(size_t(r) * 16));
            glVertexAttribDivisor(5 + r, 1);
        }
        glBindVertexArray(0);
        blobCount_ = GLsizei(blob.i.size());
    }
    ring_ = upload(makeRing(0.03f, 0.0025f, 40, rgb(1.f, 0.85f, 0.4f)));
    {
        auto box = [&](int k, const MeshData& m) {
            vec3 mn(1e9f, 1e9f, 1e9f), mx(-1e9f, -1e9f, -1e9f);
            for (const Vertex& v : m.v) {
                mn = {std::min(mn.x, v.px), std::min(mn.y, v.py), std::min(mn.z, v.pz)};
                mx = {std::max(mx.x, v.px), std::max(mx.y, v.py), std::max(mx.z, v.pz)};
            }
            toolBoxMin_[k] = mn; toolBoxMax_[k] = mx;
        };
        box(Tool::Scoop, makeScoop()); box(Tool::Bottle, makeBottle()); box(Tool::Bucket, makeBucket()); box(Tool::Rake, makeRake());
        box(Tool::Seeds, makeSeedPouch()); box(Tool::Hoe, makeHoe()); box(Tool::Shears, makeShears()); box(Tool::Sack, makeSeedPouch());
    }
    propMesh_[Prop::Umbrella] = upload(makeUmbrella(rgb(0.20f, 0.28f, 0.42f), rgb(0.90f, 0.89f, 0.84f)));
    propMesh_[Prop::Ball] = upload(makeBall());
    propMesh_[Prop::Berries] = upload(makePickedFruit(false));
    propMesh_[Prop::AppleFruit] = upload(makePickedFruit(true));
    propMesh_[Prop::Buoy] = upload(makeBuoy());
    propMesh_[Prop::Boat] = upload(makeBoat());
    propMesh_[Prop::Torch] = upload(makeLantern());
    propGlow_[Prop::Torch] = upload(makeLanternGlass());
    propGlow_[Prop::Hut] = upload(makeHutGlow());
    paperLantern_ = upload(makePaperLantern());
    paperLanternTrim_ = upload(makePaperLanternTrim());
    propMesh_[Prop::Fence] = upload(makeFence());
    propMesh_[Prop::Hut] = upload(makeHut());
    pouch_ = upload(makeSeedPouch());
    crabBody_ = upload(makeCrabBody());
    crabLeg_ = upload(makeCrabLeg());
    crabClaw_ = upload(makeCrabClaw());
    for (int k = 0; k < kDecorBuckets; ++k)
        for (int v = 0; v < kDecorDraws; ++v) decorMesh_[k][v] = upload(makeDecorDrawMesh(k, v), true);
    glGenBuffers(1, &tuftVbo_);
    for (int v = 0; v < 3; ++v) tuftMesh_[v] = upload(makeMeadowTuft(uint32_t(v + 1)), true);
    tuftMesh_[3] = upload(makeLavender(1), true);
    tuftMesh_[4] = upload(makeMushrooms(2), true);
    tuftMesh_[5] = upload(makeSnowdrop(3), true);

    glGenVertexArrays(1, &partVao_);
    glBindVertexArray(partVao_);
    glGenBuffers(1, &partVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, partVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribDivisor(0, 1);
    glEnableVertexAttribArray(1);
    glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2);
    glVertexAttribDivisor(2, 1);
    glBindVertexArray(0);
    loadRoom();   // the cozy room's paintings and meshes (renderer_room.cpp)
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) LOGW("GL error after renderer init: 0x%x", err);
    return sand_.id && water_.id && mesh_.id && particle_.id && inst_.id && skirt_.id;
}

// A tile is flat enough for a coarser mesh when no cell strays more than 0.12 mm from the surface
// its every-4th (or every-2nd) vertices would draw. Where levels meet, any gap is under that too.
void Renderer::updateLod(const SandSim& sim, int band0, int band1) {
    const int TS = SandSim::TS;
    const float tol = 0.00012f;
    if (tileLod_.size() != size_t(sim.ntx) * sim.ntz) { tileLod_.assign(size_t(sim.ntx) * sim.ntz, 1); lodDirty_ = true; }
    for (int tj = band0; tj < band1; ++tj)
        for (int ti = 0; ti < sim.ntx; ++ti) {
            int i0 = ti * TS, j0 = tj * TS, i1 = std::min(i0 + TS, sim.nx - 1), j1 = std::min(j0 + TS, sim.nz - 1);
            uint8_t lod = 1;
            for (int s = 4; s >= 2 && lod == 1; s >>= 1) {
                bool ok = true;
                for (int j = j0; j <= j1 && ok; ++j) {
                    int ja = j0 + ((j - j0) / s) * s, jb = std::min(ja + s, j1);
                    float tz = jb > ja ? float(j - ja) / (jb - ja) : 0.f;
                    for (int i = i0; i <= i1; ++i) {
                        int ia = i0 + ((i - i0) / s) * s, ib = std::min(ia + s, i1);
                        float tx = ib > ia ? float(i - ia) / (ib - ia) : 0.f;
                        float a = sim.h[sim.idx(ia, ja)], b = sim.h[sim.idx(ib, ja)], c = sim.h[sim.idx(ia, jb)], d = sim.h[sim.idx(ib, jb)];
                        float est = (a + (b - a) * tx) * (1 - tz) + (c + (d - c) * tx) * tz;
                        if (std::fabs(est - sim.h[sim.idx(i, j)]) > tol) { ok = false; break; }
                    }
                }
                if (ok) lod = uint8_t(s);
            }
            uint8_t& cur = tileLod_[size_t(tj) * sim.ntx + ti];
            if (cur != lod) { cur = lod; lodDirty_ = true; }
        }
}

void Renderer::rebuildLodMesh(const SandSim& sim) {
    const int TS = SandSim::TS;
    lodIdx_.clear();
    std::vector<int> xs, zs;
    for (int tj = 0; tj < sim.ntz; ++tj)
        for (int ti = 0; ti < sim.ntx; ++ti) {
            int s = tileLod_[size_t(tj) * sim.ntx + ti];
            int i0 = ti * TS, j0 = tj * TS, i1 = std::min(i0 + TS, sim.nx - 1), j1 = std::min(j0 + TS, sim.nz - 1);
            xs.clear(); zs.clear();
            for (int i = i0; i < i1; i += s) xs.push_back(i);
            xs.push_back(i1);
            for (int j = j0; j < j1; j += s) zs.push_back(j);
            zs.push_back(j1);
            for (size_t b = 0; b + 1 < zs.size(); ++b)
                for (size_t a = 0; a + 1 < xs.size(); ++a) {
                    uint32_t v00 = zs[b] * sim.nx + xs[a], v10 = zs[b] * sim.nx + xs[a + 1];
                    uint32_t v01 = zs[b + 1] * sim.nx + xs[a], v11 = zs[b + 1] * sim.nx + xs[a + 1];
                    lodIdx_.insert(lodIdx_.end(), {v00, v01, v10, v10, v01, v11});
                }
        }
    if (!lodVao_) { glGenVertexArrays(1, &lodVao_); glGenBuffers(1, &lodIbo_); }
    glBindVertexArray(lodVao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lodIbo_);
    size_t bytes = lodIdx_.size() * 4;
    if (bytes > lodCapacity_) {
        lodCapacity_ = bytes + bytes / 4;
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, lodCapacity_, nullptr, GL_DYNAMIC_DRAW);
    }
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, bytes, lodIdx_.data());
    glBindVertexArray(0);
    lodCount_ = GLsizei(lodIdx_.size());
    lodDirty_ = false;
}

void Renderer::uploadSim(SandSim& sim) {
    double t0 = nowSeconds();
    if (!texState_ || nx_ != sim.nx || nz_ != sim.nz) {
        nx_ = sim.nx; nz_ = sim.nz;
        tileLod_.clear();
        shadowKey_ = -1;
        if (texState_) {
            // The plot changed size: drop the old grid and textures.
            GLuint old[6] = {texState_, texShade_, texFlow_, texMat_, texLit_, texIrr_};
            glDeleteTextures(6, old);
            glDeleteFramebuffers(1, &bakeFbo_);
            glDeleteVertexArrays(1, &gridVao_);
            glDeleteVertexArrays(1, &skirtVao_);
            GLuint bufs[4] = {gridIbo_, shadowGridIbo_, skirtVbo_, skirtIbo_};
            glDeleteBuffers(4, bufs);
        }
        auto tex = [&](GLuint& t, GLenum fmt) {
            glGenTextures(1, &t);
            glBindTexture(GL_TEXTURE_2D, t);
            glTexStorage2D(GL_TEXTURE_2D, 1, fmt, nx_, nz_);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        };
        tex(texState_, GL_RGBA16F);
        tex(texShade_, GL_RG8);
        tex(texFlow_, GL_RGBA8);
        tex(texMat_, GL_RGBA8);
        // The baked ground: lit colour and the light arriving just above it, one texel per cell.
        tex(texLit_, GL_RGBA8);
        tex(texIrr_, GL_RGBA8);
        glGenFramebuffers(1, &bakeFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, bakeFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texLit_, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, texIrr_, 0);
        const GLenum bufs2[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        glDrawBuffers(2, bufs2);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) LOGE("Ground bake framebuffer incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        std::fill(sim.bandDirty.begin(), sim.bandDirty.end(), 1);

        // Grid indices, row-major so a band of rows is one contiguous range.
        std::vector<uint32_t> idx;
        idx.reserve(size_t(nx_ - 1) * (nz_ - 1) * 6);
        for (int j = 0; j < nz_ - 1; ++j)
            for (int i = 0; i < nx_ - 1; ++i) {
                uint32_t a = j * nx_ + i, b = a + 1, c = a + nx_, d = c + 1;
                idx.insert(idx.end(), {a, c, b, b, c, d});
            }
        glGenVertexArrays(1, &gridVao_);
        glBindVertexArray(gridVao_);
        glGenBuffers(1, &gridIbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gridIbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 4, idx.data(), GL_STATIC_DRAW);
        gridIndexCount_ = GLsizei(idx.size());
        // A coarser grid (every 2nd cell) is plenty for the shadow map.
        const int stride = 2;
        int cols = (nx_ - 1) / stride + 1, rows = (nz_ - 1) / stride + 1;
        idx.clear();
        for (int j = 0; j < rows - 1; ++j)
            for (int i = 0; i < cols - 1; ++i) {
                uint32_t a = j * cols + i, b = a + 1, c = a + cols, d = c + 1;
                idx.insert(idx.end(), {a, c, b, b, c, d});
            }
        glGenBuffers(1, &shadowGridIbo_);
        glBindVertexArray(0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, shadowGridIbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 4, idx.data(), GL_STATIC_DRAW);
        shadowGridCount_ = GLsizei(idx.size());

        // Slab sides: two vertices (bottom, top) per edge sample around the four edges.
        std::vector<float> sv;
        std::vector<uint32_t> si;
        const float W = sim.width(), D = sim.depth();
        auto edge = [&](int id, int n, auto pos) {
            uint32_t base = uint32_t(sv.size() / 4);
            for (int k = 0; k <= n; ++k) {
                vec2 p = pos(k == n ? 1.f : (k == 0 ? 0.f : (k - 0.5f) / (n - 1)));
                for (int t = 0; t < 2; ++t) sv.insert(sv.end(), {p.x, p.y, float(t), float(id)});
            }
            for (int k = 0; k < n; ++k) {
                uint32_t a = base + k * 2;
                si.insert(si.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
            }
        };
        edge(0, nx_, [&](float u) { return vec2{u * W, 0.f}; });
        edge(1, nz_, [&](float u) { return vec2{W, u * D}; });
        edge(2, nx_, [&](float u) { return vec2{u * W, D}; });
        edge(3, nz_, [&](float u) { return vec2{0.f, u * D}; });
        glGenVertexArrays(1, &skirtVao_);
        glBindVertexArray(skirtVao_);
        glGenBuffers(1, &skirtVbo_);
        glBindBuffer(GL_ARRAY_BUFFER, skirtVbo_);
        glBufferData(GL_ARRAY_BUFFER, sv.size() * 4, sv.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, (void*)0);
        glGenBuffers(1, &skirtIbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, skirtIbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, si.size() * 4, si.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
        skirtCount_ = GLsizei(si.size());
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    int bands = 0;
    const int TS = SandSim::TS;
    for (int b = 0; b < sim.ntz;) {
        if (!sim.bandDirty[b]) { ++b; continue; }
        int e = b;
        while (e < sim.ntz && sim.bandDirty[e]) sim.bandDirty[e++] = 0;
        int j0 = b * TS, j1 = std::min(sim.nz, e * TS), rows = j1 - j0;
        updateLod(sim, b, e);
        staging_.resize(size_t(nx_) * rows * 4);
        flowStaging_.resize(size_t(nx_) * rows * 4);
        matStaging_.resize(size_t(nx_) * rows * 4);
        uint8_t* mo = matStaging_.data();
        uint16_t* o = staging_.data();
        uint8_t* fo = flowStaging_.data();
        for (int j = j0; j < j1; ++j)
            for (int i = 0; i < nx_; ++i) {
                int c = sim.idx(i, j);
                float wd = sim.w[c];
                float turb = wd > 1e-5f ? clampf(sim.s[c] / (wd + 1e-4f) * 4.f, 0.f, 1.f) : 0.f;
                o[0] = f2h(sim.h[c]); o[1] = f2h(wd); o[2] = f2h(sim.m[c]); o[3] = f2h(turb);
                o += 4;
                bool wet = wd > 1e-5f;
                fo[0] = u8(wet ? sim.velx[c] * 0.25f + 0.5f : 0.5f);
                fo[1] = u8(wet ? sim.velz[c] * 0.25f + 0.5f : 0.5f);
                fo[2] = u8(sim.foam[c]);
                fo[3] = sim.seaMask[c] ? 255 : 0;
                fo += 4;
                mo[0] = u8(sim.dirt[c]); mo[1] = u8(sim.snow[c]); mo[2] = u8(sim.grass[c]); mo[3] = 255;
                mo += 4;
            }
        glBindTexture(GL_TEXTURE_2D, texState_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, j0, nx_, rows, GL_RGBA, GL_HALF_FLOAT, staging_.data());
        glBindTexture(GL_TEXTURE_2D, texShade_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, j0, nx_, rows, GL_RG, GL_UNSIGNED_BYTE, &sim.shade[size_t(j0) * nx_ * 2]);
        glBindTexture(GL_TEXTURE_2D, texFlow_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, j0, nx_, rows, GL_RGBA, GL_UNSIGNED_BYTE, flowStaging_.data());
        glBindTexture(GL_TEXTURE_2D, texMat_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, j0, nx_, rows, GL_RGBA, GL_UNSIGNED_BYTE, matStaging_.data());
        bands += e - b;
        b = e;
    }
    lastUploadBands = bands;
    if (lodDirty_ && !tileLod_.empty()) rebuildLodMesh(sim);

    lastUploadMs = (nowSeconds() - t0) * 1000.0;
}

namespace {
int toolModelIndex(int kind) {
    switch (kind) {
        case Tool::Scoop: return int(WorldModel::ToolScoop);
        case Tool::Bottle: return int(WorldModel::ToolBottle);
        case Tool::Bucket: return int(WorldModel::ToolBucket);
        case Tool::Rake: return int(WorldModel::ToolRake);
        case Tool::Seeds: return int(WorldModel::ToolPouch);
        case Tool::Hoe: return int(WorldModel::ToolHoe);
        case Tool::Shears: return int(WorldModel::ToolShears);
        case Tool::Sack: return int(WorldModel::ToolSack);
        default: return -1;
    }
}
}  // namespace

bool Renderer::toolModelDrawn(const Game& g, const Tool& t) const {
    const int m = toolModelIndex(t.kind);
    const size_t at = g.speciesAssets.size() + size_t(std::max(0, m));
    return m >= 0 && at < skinGpu_.size() && skinGpu_[at].lods && skinGpu_[at].src;
}

const Renderer::GpuMesh& Renderer::toolMesh(const Tool& t) const {
    switch (t.kind) {
        case Tool::Scoop: return scoop_;
        case Tool::Bottle: return bottle_;
        case Tool::Bucket: return bucket_;
        case Tool::Seeds: return pouch_;
        case Tool::Sack: return pouch_;
        case Tool::Hoe: return hoe_;
        case Tool::Shears: return shears_;
        default: return rake_;
    }
}

mat4 pointerToolFrame(const Tool& t, float scale, bool pouring) {
    const float size = std::max(t.appear * t.size, .001f);
    const mat4 frame = mat4::fromPose(t.pose, {size, size, size});
    if (scale == 1.f || t.heldBy < 0) return frame;
    // Resize about the contact point so the nozzle, mouth or cutting edge stays under the pointer.
    using namespace ToolGeo;
    vec3 tip{};
    switch (t.kind) {
        case Tool::Scoop:
            tip = pouring ? t.pose.q.conj().rotate(lowestScoopRim(t.pose.q)) : vec3{0,kBowlYc-kBowlR,kBowlFront};
            break;
        case Tool::Rake: tip = {0,kRakeTineY,kRakeHeadZ}; break;
        case Tool::Hoe: tip = {0,kHoeBladeY,kHoeBladeZ}; break;
        case Tool::Bottle: tip = kNozzle; break;
        case Tool::Seeds: tip = {0,.05f,0}; break;
        case Tool::Sack: tip = {0,.085f,0}; break;
        case Tool::Shears: tip = {0,0,-.075f}; break;
        case Tool::Bucket: tip = {0,kBucketRimY,0}; break;
    }
    // Keep the bed tools' working width constant when zooming: each tooth still traces its own groove.
    const float width = t.kind == Tool::Rake || t.kind == Tool::Hoe ? 1.f : scale;
    return frame * mat4::translation(tip) * mat4::scaling({width,scale,scale}) * mat4::translation(tip * -1.f);
}

mat4 Renderer::toolFrame(const Tool& t) const {
    // In a garden visit the cultivator's tools work where the player looks; drawn at full size they would tower over
    // a player the size of a Nuvlet, so they shrink about their working end (the pointer's own scale).
    if (visiting() && t.heldBy >= 0) return pointerToolFrame(t, gardenWalk->pointer.toolScale, gardenWalk->pointerPouring);
    return pointerToolFrame(t, opt_.desktopPointer ? pointerToolScale_ : 1.f, pointerPour_);
}

mat4 Renderer::toolMatrix(const Tool& t) const {
    mat4 tm = toolFrame(t);
    // The bucket mesh is modelled open end down; the tool frame has it open end up.
    if (t.kind == Tool::Bucket)
        tm = tm * mat4::translation({0, ToolGeo::kBucketRimY, 0}) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, kPi)});
    if (t.kind == Tool::Sack) tm = tm * mat4::scaling({1.7f, 1.7f, 1.7f});
    return tm;
}

// Tufts on a jittered lattice wherever there is turf: short for lawn, full height for tall grass.
namespace {
// The low plants grown in beds: grass round them is kept short, so a sunbell or a sick bush is never buried in it.
bool bedPlant(uint8_t k) {
    const DecorKind d = DecorKind(k);
    return d == DecorKind::Sunbell || d == DecorKind::BerryBush || d == DecorKind::Cactus || d == DecorKind::Frostbloom || d == DecorKind::Moonflower;
}
}  // namespace

void Renderer::rebuildTufts(const SandSim& sim, const World& world) {
    std::vector<float> lists[kTuftKinds];
    // Bed plants (2026-11-19 polish): within about 5 cm of one the tufts are cut down to lawn height, like a weeded bed.
    const float bedR = 0.050f;
    // Bucketed on a grid of bedR cells, so each tuft looks only at the beds in its own and the eight cells round it.
    const int gw = std::max(1, int(sim.width() / bedR) + 1), gd = std::max(1, int(sim.depth() / bedR) + 1);
    std::vector<std::vector<vec2>> beds;
    bool anyBed = false;
    for (const Decor& d : world.decor) {
        if (d.state != 0 || !bedPlant(d.kind)) continue;
        if (beds.empty()) beds.resize(size_t(gw * gd));
        const int cx = std::clamp(int(d.x / bedR), 0, gw - 1), cz = std::clamp(int(d.z / bedR), 0, gd - 1);
        beds[size_t(cz * gw + cx)].push_back({d.x, d.z});
        anyBed = true;
    }
    // Bigger plots use a slightly wider lattice with larger tufts, to bound the triangle count.
    const int step = sim.nx * sim.nz > 100000 ? 4 : 3;
    const float big = step == 4 ? 1.22f : 1.f;
    for (int j = 1; j < sim.nz - 1; j += step)
        for (int i = 1; i < sim.nx - 1; i += step) {
            int c = sim.idx(i, j);
            float gr = sim.grass[c];
            if (gr < 0.25f || sim.w[c] > 0.002f) continue;
            float h1 = hash2(i * 3 + 1, j * 7 + 5), h2 = hash2(i * 5 + 9, j * 3 + 2), h3 = hash2(i + 77, j + 31);
            float x = (i + 0.5f + (h1 - 0.5f) * 2.4f) * sim.dx, z = (j + 0.5f + (h2 - 0.5f) * 2.4f) * sim.dx;
            float tall = smoothstep(0.50f, 1.0f, gr);
            if (tall > 0.f && anyBed) {
                float near = bedR;
                const int cx = int(x / bedR), cz = int(z / bedR);
                for (int zz = std::max(0, cz - 1); zz <= std::min(gd - 1, cz + 1); ++zz)
                    for (int xx = std::max(0, cx - 1); xx <= std::min(gw - 1, cx + 1); ++xx)
                        for (const vec2& b : beds[size_t(zz * gw + xx)]) near = std::min(near, std::hypot(x - b.x, z - b.y));
                tall *= smoothstep(0.55f * bedR, bedR, near);
            }
            float scale = big * (0.26f + 0.95f * tall) * (0.8f + 0.4f * h3) * smoothstep(0.25f, 0.45f, gr);
            // Now and then, in loose patches of the short moss, something else grows: lavender, mushrooms, snowdrops.
            float patch = hash2(i / 14 + 3, j / 14 + 9), h4 = hash2(i * 11 + 3, j * 13 + 7);
            if (tall < 0.2f && gr > 0.3f && patch > 0.60f && h4 < 0.075f) {
                int kind = 3 + int(hash2(i / 14 + 41, j / 14 + 17) * 0.7f * 3.f + h3 * 0.9f) % 3;   // a patch leans to one kind
                lists[kind].insert(lists[kind].end(), {x, z, h1 * 6.2832f, 0.75f + 0.45f * h2, sim.h[c], 1.f, 0.45f, 1.f});
                continue;
            }
            auto& L = lists[int(h3 * 2.999f)];
            L.insert(L.end(), {x, z, h1 * 6.2832f, scale, sim.h[c], 1.f, 0.6f + 0.6f * tall, 0.85f + 0.3f * h2});
        }
    tuftData_.clear();
    for (int v = 0; v < kTuftKinds; ++v) {
        tuftStart_[v] = int(tuftData_.size() / 8);
        tuftCount_[v] = int(lists[v].size() / 8);
        tuftData_.insert(tuftData_.end(), lists[v].begin(), lists[v].end());
    }
    statTufts = int(tuftData_.size() / 8);
    glBindBuffer(GL_ARRAY_BUFFER, tuftVbo_);
    size_t bytes = tuftData_.size() * 4;
    if (bytes > tuftCapacity_) {
        tuftCapacity_ = std::max(bytes * 2, size_t(4096));
        glBufferData(GL_ARRAY_BUFFER, tuftCapacity_, nullptr, GL_DYNAMIC_DRAW);
    }
    if (bytes) glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, tuftData_.data());
}

mat4 Renderer::propMatrix(const Game& g, const Prop& p) const {
    mat4 base = simToWorld_ * mat4::translation(p.p);
    if (p.kind == Prop::Ball) return base * mat4::fromPose({vec3(0, 0, 0), p.q});
    quat q = quat::axisAngle({0, 1, 0}, p.yaw) * quat::axisAngle({1, 0, 0}, p.tilt);
    return base * mat4::fromPose({vec3(0, 0, 0), q});
}

void Renderer::prepare(const Game& g, const FrameViews& v, float floorY) {
    // Species first, then the world kit's models (WorldModel order) after them, and last Kuro's body (Game::KuroBody).
    const size_t nsp = g.speciesAssets.size();
    const size_t kuroSlot = nsp + g.worldAssets.size();
    if (skinGpu_.size() != kuroSlot + 1) skinGpu_.resize(kuroSlot + 1);
    for (size_t k = 0; k < nsp; ++k)
        if (g.speciesAssets[k].ok() && skinGpu_[k].src != &g.speciesAssets[k]) uploadSkin(skinGpu_[k], g.speciesAssets[k]);
    for (size_t k = 0; k < g.worldAssets.size(); ++k)
        if (g.worldAssets[k].ok() && skinGpu_[nsp + k].src != &g.worldAssets[k]) uploadSkin(skinGpu_[nsp + k], g.worldAssets[k]);
    if (g.kuroBody.asset.ok() && skinGpu_[kuroSlot].src != &g.kuroBody.asset) uploadSkin(skinGpu_[kuroSlot], g.kuroBody.asset);
    if (skinTwoWeights != twoWeightsUploaded_) {
        // The two-weight switch changed: write every LOD 2 again.
        twoWeightsUploaded_ = skinTwoWeights;
        for (SkinGpu& sg : skinGpu_) {
            if (sg.lods < 3 || !sg.src || !sg.lod[2].vbo) continue;
            const std::vector<SkinVertex> v = lod2Verts(*sg.src, skinTwoWeights != 0);
            glBindBuffer(GL_ARRAY_BUFFER, sg.lod[2].vbo);
            glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(v.size() * sizeof(SkinVertex)), v.data());
        }
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    if (g.uiAtlas.ok() && uiSrc_ != &g.uiAtlas) uploadUiAtlas(g.uiAtlas);
    uiEye_ = (v.camPos[0] + v.camPos[1]) * 0.5f;
    {   // where the eyes look (the view's -Z): a "!" sign looked at opens (signTap)
        const mat4& V = v.view[0];
        const vec3 back{V.m[2], V.m[6], V.m[10]};
        if (length(back) > 1e-4f) uiFwd_ = normalize(back) * -1.f;
    }
    buildUi(g);
    if (!opt_.desktopPointer) updateHandMeshes(g);
    FrameUBO u{};
    for (int e = 0; e < 2; ++e) {
        std::memcpy(u.viewProj[e], v.viewProj[e].m, 64);
        std::memcpy(u.view[e], v.view[e].m, 64);
        u.camPos[e][0] = v.camPos[e].x; u.camPos[e][1] = v.camPos[e].y; u.camPos[e][2] = v.camPos[e].z;
    }
    if (boxW_ != Game::kW || boxD_ != Game::kD) {
        boxW_ = Game::kW; boxD_ = Game::kD;
        release(frame_);
        release(contact_);
        frame_ = upload(makeFrame(Game::kW, Game::kD, Game::kWallT, Game::kWallH, Game::kFloorT));
        contact_ = upload(makeContactShadow(Game::kW, Game::kD, Game::kWallT, -Game::kFloorT + 0.0015f, 0.035f));
        for (GpuMesh& m : menuText_) release(m);
        menuText_.clear();   // the SIZE label changed
        envDirty_ = true;
    }
    const Pose simPose = g.simFrame();
    simToWorld_ = mat4::fromPose(simPose);
    buildSkinFrame(g, v);
    mat4 w2s = mat4::fromPose(simPose.inverse());
    std::memcpy(u.simToWorld, simToWorld_.m, 64);
    std::memcpy(u.worldToSim, w2s.m, 64);

    SkyLight sky = skyAt(g.timeOfDay, g.weather.overcast);
    if (g.lesson.lightDim > 0.001f) {
        // The light dips for a moment as the first lantern lights (game/tutorial.h).
        const float k = 1.f - 0.55f * g.lesson.lightDim;
        sky.sun = sky.sun * k; sky.sky = sky.sky * k; sky.ground = sky.ground * k;
    }
    // The sun belongs to the room (the table), not to the garden: turn the garden and the light stays where it was.
    vec3 L = g.tablePose.q.rotate(sky.sunDir);
    const vec3 sunSim = g.boxPose.q.conj().rotate(L);
    u.lightDir[0] = L.x; u.lightDir[1] = L.y; u.lightDir[2] = L.z; u.lightDir[3] = g.time;
    // Shadow map: orthographic, fitted around the box (and the tools resting beside it).
    shadowLive_ = opt_.shadowSize > 0 && g.phase != Phase::Placing;
    {
        const float W = g.sim.width(), D = g.sim.depth();
        vec3 c = {W * 0.5f, 0.04f, D * 0.5f};
        // Shadows follow the sun in small steps, so the map can be reused between them.
        if (dot(shadowSun_, sunSim) < 0.999986f) { shadowSun_ = sunSim; shadowKey_ = -1; }
        vec3 Ls = shadowSun_;
        mat4 view = lookAt(c + Ls * 0.6f, c, std::fabs(Ls.y) < 0.99f ? vec3(0, 1, 0) : vec3(0, 0, 1));
        vec3 mn(1e9f, 1e9f, 1e9f), mx(-1e9f, -1e9f, -1e9f);
        for (int k = 0; k < 8; ++k) {
            vec3 p = {(k & 1) ? W + 0.13f : -0.13f, (k & 2) ? 0.24f : -0.02f, (k & 4) ? D + 0.08f : -0.05f};
            vec3 q = view.transformPoint(p);
            mn = {std::min(mn.x, q.x), std::min(mn.y, q.y), std::min(mn.z, q.z)};
            mx = {std::max(mx.x, q.x), std::max(mx.y, q.y), std::max(mx.z, q.z)};
        }
        mat4 lvp = ortho(mn.x, mx.x, mn.y, mx.y, -mx.z - 0.01f, -mn.z + 0.01f) * view * w2s;
        std::memcpy(u.lightVP, lvp.m, 64);
        u.lightSim[0] = Ls.x; u.lightSim[1] = Ls.y; u.lightSim[2] = Ls.z;
        u.lightSim[3] = shadowLive_ ? 1.f : 0.f;
    }
    u.params[0] = opt_.passthrough ? 1.f : 0.f;
    u.params[1] = g.sim.dx; u.params[2] = g.sim.width(); u.params[3] = g.sim.depth();
    u.sunCol[0] = sky.sun.x; u.sunCol[1] = sky.sun.y; u.sunCol[2] = sky.sun.z; u.sunCol[3] = sky.night;
    u.skyCol[0] = sky.sky.x; u.skyCol[1] = sky.sky.y; u.skyCol[2] = sky.sky.z;
    u.skyCol[3] = g.sim.sea.on ? g.sim.sea.level : -1.f;
    u.groundCol[0] = sky.ground.x; u.groundCol[1] = sky.ground.y; u.groundCol[2] = sky.ground.z; u.groundCol[3] = sky.exposure;
    u.horizon[0] = sky.horizon.x; u.horizon[1] = sky.horizon.y; u.horizon[2] = sky.horizon.z; u.horizon[3] = g.slab ? 1.f : 0.f;
    // Torches light up at night.
    int nl = 0;
    const float lanternLit = clampf(sky.night + 0.55f * smoothstep(0.55f, 0.95f, g.weather.overcast), 0.f, 1.f);
    lanternLit_ = g.phase == Phase::Placing ? 0.f : lanternLit;
    buildAtmosphere(g, sky.night, lanternLit);
    if (lanternLit > 0.05f && g.phase != Phase::Placing)
        for (const Prop& p : g.world.props) {
            if (p.kind != Prop::Torch || nl >= 4 || p.tilt > 1.f) continue;
            float flick = 0.85f + 0.1f * std::sin(g.time * 13.f + nl * 2.f) + 0.05f * std::sin(g.time * 31.f + nl);
            const vec3 lamp = lanternAt(p);
            u.pointPos[nl][0] = lamp.x; u.pointPos[nl][1] = lamp.y + 0.012f; u.pointPos[nl][2] = lamp.z; u.pointPos[nl][3] = 0.24f;
            float k = lanternLit * flick * 1.5f;
            u.pointCol[nl][0] = 1.0f * k; u.pointCol[nl][1] = 0.60f * k; u.pointCol[nl][2] = 0.24f * k;
            ++nl;
        }
    // The cozy room's two lanterns light the table, the sill, Kuro and the garden's far side too, once they are lit
    // (renderer_room.cpp; by day they would add little for their cost on every lit pixel).
    if (!opt_.passthrough && roomLoaded_ && g.roomShown() && lanternLit > 0.25f)
        for (int k = 0; k < 2 && nl < 4; ++k) {
            const vec3 lamp = g.worldToSim(g.tablePose.transform(g.roomLayout().lantern[k]));
            u.pointPos[nl][0] = lamp.x; u.pointPos[nl][1] = lamp.y; u.pointPos[nl][2] = lamp.z; u.pointPos[nl][3] = 1.6f;
            const float kk = (0.20f + 1.15f * lanternLit) * g.roomAppear;
            u.pointCol[nl][0] = 1.0f * kk; u.pointCol[nl][1] = 0.62f * kk; u.pointCol[nl][2] = 0.28f * kk;
            ++nl;
        }
    u.grid[0] = g.sim.nx; u.grid[1] = g.sim.nz; u.grid[2] = nl;
    u.grid[3] = int(clampf(g.weather.overcast, 0.f, 1.f) * 100.f);   // the grade follows the weather
    glBindBuffer(GL_UNIFORM_BUFFER, ubo_);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(u), &u);
    if (g.phase == Phase::Menu) return;   // the journal (renderer_menu.cpp): nothing of the garden to prepare

    // World: rocks (rebuilt when the layout changes) and decoration instances.
    if (worldSeen_ != &g.world || g.world.rocksChanged) {
        release(rocks_);
        rocks_ = upload(g.world.rockMesh);
        const_cast<World&>(g.world).rocksChanged = false;
        worldSeen_ = &g.world;
        worldVersion_ = -1;
    }
    if (worldVersion_ != g.world.version) {
        worldVersion_ = g.world.version;
        std::memset(bucketCount_, 0, sizeof(bucketCount_));
        // A planted thing is drawn as its sprout, its leaves, its bud or itself (decorDraw); seeds in the ground and
        // the marks over waiting plants come from the world's signs.
        float sc = 1;
        for (const Decor& d : g.world.decor)
            if (d.state != 2) ++bucketCount_[d.kind][decorDraw(d, sc)];
        for (const World::Sign& s : g.world.signs) ++bucketCount_[s.kind][s.draw];
        int run = 0;
        for (int k = 0; k < kDecorBuckets; ++k)
            for (int vv = 0; vv < kDecorDraws; ++vv) { bucketStart_[k][vv] = run; run += bucketCount_[k][vv]; }
        instData_.assign(size_t(run) * 8, 0.f);
        int fill[kDecorBuckets][kDecorDraws] = {};
        const bool needs = g.world.decorNeed.size() == g.world.decor.size();
        for (size_t di = 0; di < g.world.decor.size(); ++di) {
            const Decor& d = g.world.decor[di];
            if (d.state == 2) continue;
            DecorKind k = DecorKind(d.kind);
            float sway = decorSway(k);
            const int dv = decorDraw(d, sc);
            float* o = &instData_[size_t(bucketStart_[d.kind][dv] + fill[d.kind][dv]++) * 8];
            o[0] = d.x; o[1] = d.z; o[2] = d.yaw; o[3] = sc;
            // In ground that does not suit it, a growing plant is dull and dark.
            o[4] = d.rootY; o[5] = d.fade; o[6] = sway; o[7] = d.tint * (needs && g.world.decorNeed[di] == uint8_t(PlantNeed::Ground) ? 0.55f : 1.f);
            if (d.health == 1) { o[3] = sc * 0.88f; o[6] = -(sway + 1.f); }   // sick: it droops (the shader leans it over)
        }
        for (const World::Sign& s : g.world.signs) {
            float* o = &instData_[size_t(bucketStart_[s.kind][s.draw] + fill[s.kind][s.draw]++) * 8];
            o[0] = s.x; o[1] = s.z; o[2] = 0; o[3] = s.scale;
            o[4] = 0; o[5] = 1; o[6] = 0; o[7] = s.tint;
        }
        glBindBuffer(GL_ARRAY_BUFFER, instVbo_);
        size_t bytes = instData_.size() * 4;
        if (bytes > instCapacity_) {
            instCapacity_ = std::max(bytes * 2, size_t(4096));
            glBufferData(GL_ARRAY_BUFFER, instCapacity_, nullptr, GL_DYNAMIC_DRAW);
        }
        if (bytes) glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, instData_.data());
    }

    if (grassWait_ > 0) --grassWait_;
    uint32_t bedSig = 2166136261u;
    for (const Decor& d : g.world.decor)
        if (d.state == 0 && bedPlant(d.kind)) bedSig = (bedSig ^ uint32_t(int(d.x * 1000.f) * 73856093 ^ int(d.z * 1000.f) * 19349663)) * 16777619u;
    if ((grassSeen_ != g.sim.grassVersion || bedSig != bedSig_) && grassWait_ == 0) {
        grassSeen_ = g.sim.grassVersion;
        bedSig_ = bedSig;
        grassWait_ = 8;   // at most a few rebuilds a second while digging through turf
        rebuildTufts(g.sim, g.world);
    }

    // Particles: opaque grains first, then translucent droplets.
    partData_.clear();
    // In a garden visit the player is a Nuvlet's size: a droplet drawn at the tabletop's size (and streaked as far)
    // becomes a beam of white across the view. Drawn finer there; the drops themselves are the same.
    const float visitFine = visiting() ? 0.35f : 1.f;
    for (int pass = 0; pass < 2; ++pass) {
        for (const Particle& p : g.particles.list) {
            bool water = p.kind == PKind::Water;
            if (water != (pass == 1)) continue;
            PartGpu q{p.p.x, p.p.y, p.p.z, p.size * (water ? visitFine : 1.f), p.v.x, p.v.y, p.v.z, (water ? 0.012f : 0.004f) * visitFine, 0, 0, 0, 255};
            if (water) { q.r = 225; q.g = 240; q.b = 255; q.a = 150; }
            else if (p.rgba) { q.r = uint8_t(p.rgba); q.g = uint8_t(p.rgba >> 8); q.b = uint8_t(p.rgba >> 16); }
            else {
                float wk = smoothstep(0.04f, 0.8f, p.moist);
                float r = lerpf(232, 150, wk), gg = lerpf(205, 118, wk), b = lerpf(160, 80, wk);
                r = lerpf(r, lerpf(118, 70, wk), p.dirt); gg = lerpf(gg, lerpf(84, 48, wk), p.dirt); b = lerpf(b, lerpf(56, 32, wk), p.dirt);
                r = lerpf(r, 240, p.snow); gg = lerpf(gg, 246, p.snow); b = lerpf(b, 255, p.snow);
                q.r = uint8_t(r); q.g = uint8_t(gg); q.b = uint8_t(b);
            }
            if (g.layout == Layout::Garden && p.kind == PKind::Seed && p.tag != uint8_t(SeedKind::Grass)) q.a = 240;
            partData_.push_back(q);
        }
        if (pass == 0) {
            // Seeds lying on the ground (buried ones are out of sight).
            for (const PlantedSeed& s : g.world.seeds) {
                if (s.buried) continue;
                Rgba c = seedInfo(s.kind).colour;
                const float y = g.layout == Layout::Garden ? g.sim.surfaceAt(s.x,s.z) + .004f : g.sim.sandAt(s.x,s.z) + .0016f;
                partData_.push_back({s.x, y, s.z, g.layout == Layout::Garden ? .0075f : .0024f, 0, 0, 0, 0, c.r, c.g, c.b, uint8_t(g.layout == Layout::Garden ? 240 : 255)});
            }
            if (g.world.carriedSeed) {
                const vec3 at = g.world.carriedSeedPos;
                const Rgba c = seedInfo(g.world.carriedSeed->kind).colour;
                partData_.push_back({at.x, at.y, at.z, .0075f, 0, 0, 0, 0, c.r, c.g, c.b, 240});
            }
            // Torch flames: a few flickering emissive blobs (alpha 128 marks them as glowing).
            if (lanternLit > 0.05f)
                for (size_t k = 0; k < g.world.props.size(); ++k) {
                    const Prop& p = g.world.props[k];
                    if (p.kind != Prop::Torch || p.tilt > 1.f) continue;
                    for (int f = 0; f < 3; ++f) {
                        float ph = g.time * (7.f + f * 3.f) + k * 1.7f;
                        float s = (0.0028f - f * 0.0007f) * (0.85f + 0.15f * std::sin(ph)) * lanternLit;
                        const vec3 lamp = lanternAt(p);
                        PartGpu q{lamp.x + 0.0005f * std::sin(ph * 1.3f), lamp.y - 0.0030f + f * 0.0020f, lamp.z, s, 0, 0, 0, 0,
                                  255, uint8_t(150 + f * 40), uint8_t(40 + f * 50), 128};
                        partData_.push_back(q);
                    }
                }
            partOpaque_ = int(partData_.size());
        }
    }
    partBlend_ = int(partData_.size()) - partOpaque_;
    glBindBuffer(GL_ARRAY_BUFFER, partVbo_);
    size_t bytes = partData_.size() * sizeof(PartGpu);
    if (bytes > partCapacity_) {
        partCapacity_ = std::max(bytes, size_t(4096) * sizeof(PartGpu));
        glBufferData(GL_ARRAY_BUFFER, partCapacity_, nullptr, GL_STREAM_DRAW);
    }
    if (bytes) glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, partData_.data());

    if (!opt_.desktopPointer && g.hintAlpha > 0.01f && g.hint != textCached_) {
        textCached_ = g.hint;
        release(text_);
        text_ = upload(makeText(textCached_, 0.0015f, rgb(1, 1, 1), rgb(0.05f, 0.05f, 0.06f, 0.72f)));
    }

    if (!opt_.passthrough) {
        float tableY = -Game::kFloorT;
        float fy = std::min(floorY - g.boxPose.p.y, tableY - 0.45f);
        if (envDirty_ || std::fabs(fy - floorY_) > 0.01f) {
            floorY_ = fy;
            envDirty_ = false;
            release(table_);
            release(floor_);
            table_ = upload(makeTable(std::max(1.25f, Game::kW + 0.55f), std::max(0.80f, Game::kD + 0.36f), tableY, fy));
            floor_ = upload(makeFloorPlane(4.f, fy));
        }
        // The cozy room fits the table and the floor (renderer_room.cpp).
        if (roomLoaded_) {
            const Game::RoomLayout rl = g.roomLayout();
            if (std::fabs(rl.tw - roomBuiltW_) > 1e-4f || std::fabs(rl.td - roomBuiltD_) > 1e-4f || std::fabs(floorY_ - roomBuiltFloor_) > 0.005f)
                buildRoom(g, floorY_);
        }
    }
    // Triangles in the main pass (the shadow pass adds about a quarter of the heightfield).
    statSandTris = (lodCount_ ? lodCount_ : gridIndexCount_) / 3;
    statTris = statSandTris;
    if (g.sim.waterBandMax >= g.sim.waterBandMin) statTris += (g.sim.waterBandMax - g.sim.waterBandMin + 1) * SandSim::TS * (nx_ - 1) * 2;
    for (int v = 0; v < kTuftKinds; ++v) statTris += tuftCount_[v] * (tuftMesh_[v].count / 3);
    for (int k = 0; k < kDecorBuckets; ++k)
        for (int v = 0; v < kDecorDraws; ++v) statTris += bucketCount_[k][v] * (decorMesh_[k][v].count / 3);
    if (shadowLive_) {
        // Redraw the shadow map only when the sun, the ground or a caster has moved.
        double key = pointerToolScale_ + g.sim.sandVersion * 0.771 + g.world.version * 0.37 +
                     g.boxPose.p.x * 1.3 + g.boxPose.p.y * 2.9 + g.boxPose.p.z * 5.1 + g.boxPose.q.y * 13.0 + (g.mode == GameMode::Tide ? g.castleHealth : 0.f);
        for (const Tool& t : g.tools)
            if (toolVisible(t))
                key += t.pose.p.x * 17.1 + t.pose.p.y * 19.3 + t.pose.p.z * 23.9 + t.pose.q.x * 29.0 + t.pose.q.y * 31.0 + t.pose.q.z * 37.0 + t.appear;
        for (const Prop& p : g.world.props) key += p.p.x * 41.0 + p.p.y * 43.0 + p.p.z * 47.0 + p.yaw * 0.53 + p.tilt * 0.59 + p.q.x + p.q.z;
        for (const Critter& k : g.creatures.list) key += k.p.x * 61.0 + k.p.y * 67.0 + k.p.z * 71.0 + k.yaw * 0.73 + k.peek;
        for (const Visitor& v : g.visitors.list) key += v.p.x * 103.0 + v.p.y * 107.0 + v.p.z * 109.0 + v.yaw * 0.79 + v.hopPhase * 0.01 + v.anim.t * 0.37 + v.anim.clip * 1.3;
        for (int h = 0; h < 2; ++h)
            if (!opt_.desktopPointer && g.handSkel[h].valid)
                for (int j : {int(HJ_Palm), int(HJ_ThumbTip), int(HJ_IndexTip), int(HJ_LittleTip)})
                    key += g.handSkel[h].p[j].x * 83.0 + g.handSkel[h].p[j].y * 89.0 + g.handSkel[h].p[j].z * 97.0;
        // Also refresh twice a second regardless, for slow creep the counters don't catch.
        bool moving = g.phase != Phase::Playing || ++shadowAge_ > 40;
        if ((opt_.debugSkip & 64) && g.phase == Phase::Playing && shadowDrawn_) moving = false, key = shadowKey_;
        if (moving || key != shadowKey_) {
            shadowDrawn_ = g.phase == Phase::Playing;
            shadowKey_ = key;
            shadowAge_ = 0;
            renderShadows(g);
        } else {
            ++statShadowSkips;
        }
    }
    if (texState_ && g.phase != Phase::Placing) bakeGround();
    // The ring of mossy stones round a slab: made once the garden stands, and again if the plot changes size.
    if (g.slab && g.phase == Phase::Playing && (!rim_.vao || rimW_ != g.sim.width() || rimD_ != g.sim.depth())) {
        float sum = 0;
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < 7; ++i) sum += g.sim.sandAt(g.sim.width() * (i + 0.5f) / 7.f, g.sim.depth() * (j + 0.5f) / 5.f);
        release(rim_);
        rim_ = upload(makeStoneRim(g.sim.width(), g.sim.depth(), sum / 35.f, 7));
        rimW_ = g.sim.width(); rimD_ = g.sim.depth();
    }
    if (!g.slab && rim_.vao) { release(rim_); rimW_ = rimD_ = 0; }
    // Kuro's plank, made for the plot's depth.
    if (g.slab && g.phase == Phase::Playing) {
        const float len = g.kuroPlank().len;
        if (!kuroPlank_.vao || std::fabs(len - kuroPlankLen_) > 1e-4f) {
            release(kuroPlank_);
            kuroPlank_ = upload(makeKuroPlank(len));
            kuroPlankLen_ = len;
        }
    }
}

void Renderer::uploadDynamic(GpuMesh& m, size_t& vcap, size_t& icap, const MeshData& d) {
    m.count = 0;
    if (d.i.empty()) return;
    if (!m.vao) {
        glGenVertexArrays(1, &m.vao);
        glGenBuffers(1, &m.vbo);
        glGenBuffers(1, &m.ibo);
    }
    glBindVertexArray(m.vao);
    glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
    size_t vb = d.v.size() * sizeof(Vertex), ib = d.i.size() * sizeof(uint32_t);
    if (vb > vcap) { vcap = vb; glBufferData(GL_ARRAY_BUFFER, vb, d.v.data(), GL_DYNAMIC_DRAW); }
    else glBufferSubData(GL_ARRAY_BUFFER, 0, vb, d.v.data());
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
    if (ib > icap) { icap = ib; glBufferData(GL_ELEMENT_ARRAY_BUFFER, ib, d.i.data(), GL_DYNAMIC_DRAW); }
    else glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, ib, d.i.data());
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)24);
    glBindVertexArray(0);
    m.count = GLsizei(d.i.size());
}

void Renderer::updateHandMeshes(const Game& g) {
    // The lesson's ghost hand: a pale, cool hand with no cuff.
    ghostMesh_.count = 0;
    if (g.lesson.ghostDraw() > 0.01f && g.lesson.ghost.valid) {
        buildHandMesh(g.lesson.ghost, 1.0f, rgb(0.80f, 0.90f, 1.0f), handData_);
        uploadDynamic(ghostMesh_, ghostVCap_, ghostICap_, handData_);
    } else if (g.basketGhostA > 0.01f && g.basketGhost.valid) {   // the basket's: reaching into it (Game::updateFan)
        buildHandMesh(g.basketGhost, 1.0f, rgb(0.80f, 0.90f, 1.0f), handData_);
        uploadDynamic(ghostMesh_, ghostVCap_, ghostICap_, handData_);
    }
    // A garden visit's movement coach: the walking hand pinching and pushing, in the player's own space (in a visit the
    // table's own ghosts are not drawn, so it comes first).
    ghostIsCoach_ = false;
    if (visiting() && gardenWalk->coachGhostA > 0.01f && gardenWalk->coachGhost.valid) {
        buildHandMesh(gardenWalk->coachGhost, 1.0f, rgb(0.80f, 0.90f, 1.0f), handData_);
        const Pose origin = gardenWalk->view({});
        for (Vertex& v : handData_.v) {
            const vec3 p = gardenWalk->view({{v.px, v.py, v.pz}, {}}).p;
            v.px = p.x; v.py = p.y; v.pz = p.z;
            const vec3 n = origin.q.rotate({v.nx, v.ny, v.nz});
            v.nx = n.x; v.ny = n.y; v.nz = n.z;
        }
        uploadDynamic(ghostMesh_, ghostVCap_, ghostICap_, handData_);
        ghostIsCoach_ = true;
    }
    for (int h = 0; h < 2; ++h) {
        GpuMesh& m = handMesh_[h];
        m.count = 0;
        const auto& sk = gardenWalk && (visiting() || gardenWalk->menuShown() || gardenWalk->resting) ? gardenWalk->shownHand(h) : g.handSkel[h];
        if (!sk.valid) continue;
        if (opt_.passthrough && opt_.handCutout)
            buildHandMesh(sk, 1.10f, rgb(0, 0, 0), handData_);
        else   // a gardening glove: pale canvas with a terracotta cuff, big enough to cover the hand inside it
            buildHandMesh(sk, opt_.passthrough ? 1.15f : 1.0f, rgb(0.86f, 0.80f, 0.66f), handData_, 0.032f, rgb(0.66f, 0.30f, 0.17f));
        if (visiting()) {
            const Pose origin = gardenWalk->view({});
            for (Vertex& v : handData_.v) {
                const vec3 p = gardenWalk->view({{v.px,v.py,v.pz},{}}).p;
                v.px=p.x; v.py=p.y; v.pz=p.z;
                const vec3 n = origin.q.rotate({v.nx,v.ny,v.nz});
                v.nx=n.x; v.ny=n.y; v.nz=n.z;
            }
        }
        if (handData_.i.empty()) continue;
        if (!m.vao) {
            glGenVertexArrays(1, &m.vao);
            glGenBuffers(1, &m.vbo);
            glGenBuffers(1, &m.ibo);
        }
        glBindVertexArray(m.vao);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        size_t vb = handData_.v.size() * sizeof(Vertex), ib = handData_.i.size() * sizeof(uint32_t);
        if (vb > handVCap_[h]) { handVCap_[h] = vb; glBufferData(GL_ARRAY_BUFFER, vb, handData_.v.data(), GL_DYNAMIC_DRAW); }
        else glBufferSubData(GL_ARRAY_BUFFER, 0, vb, handData_.v.data());
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        if (ib > handICap_[h]) { handICap_[h] = ib; glBufferData(GL_ELEMENT_ARRAY_BUFFER, ib, handData_.i.data(), GL_DYNAMIC_DRAW); }
        else glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, ib, handData_.i.data());
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)12);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)24);
        glBindVertexArray(0);
        m.count = GLsizei(handData_.i.size());
    }
}

void Renderer::bindSimTextures() {
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, texState_);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, texShade_);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, texFlow_);
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D, texDetail_);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, shadowLive_ ? shadowTex_ : 0);
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, texWaterN_);
    glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_2D, texMat_);
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, texLit_);
    glActiveTexture(GL_TEXTURE8); glBindTexture(GL_TEXTURE_2D, texIrr_);
    glActiveTexture(GL_TEXTURE0);
}

void Renderer::drawDecor(const Program& p, bool shadow) {
    if (instData_.empty() || (opt_.debugSkip & 1)) return;
    glUseProgram(p.id);
    if (p.viewId >= 0) glUniform1i(p.viewId, curView_);
    glBindBuffer(GL_ARRAY_BUFFER, instVbo_);
    for (int k = 0; k < kDecorBuckets; ++k) {
        // Tiny things (shells) don't need to cast shadows, and the marks over waiting plants must not.
        if (shadow && (k == int(DecorKind::Shell) || k == int(DecorKind::ShellPink) || k == int(DecorKind::Starfish) || k == kSignKind)) continue;
        for (int vv = 0; vv < kDecorDraws; ++vv) {
            int n = bucketCount_[k][vv];
            const GpuMesh& m = decorMesh_[k][vv];
            if (!n || !m.vao) continue;
            glBindVertexArray(m.vao);
            size_t off = size_t(bucketStart_[k][vv]) * 32;
            glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 32, (void*)off);
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 32, (void*)(off + 16));
            glDrawElementsInstanced(GL_TRIANGLES, m.count, GL_UNSIGNED_INT, nullptr, n);
        }
    }
}

void Renderer::residentLanterns(const Game& g, std::vector<ResidentLantern>& out) const {
    out.clear();
    if (g.layout == Layout::Garden) {
        std::vector<BorderLantern> lamps;
        gardenBorderLanterns(g, lamps);
        for (const auto& lamp : lamps) {
            ResidentLantern L;
            L.p = lamp.center;
            L.bed = lamp.bed;
            L.ground = -Game::kFloorT;
            L.grow = lamp.scale;
            L.bright = lamp.brightness;
            L.settled = lamp.settled;
            L.seed = lamp.bed.x * 50.f;
            out.push_back(L);
        }
        return;
    }

    const SandSim& sim = g.sim;
    const float W = sim.width(), D = sim.depth();
    std::vector<vec3> from;
    std::vector<int> whose;   // the lantern each rise starts from (-1: a sleeper's, from the Lantern House)
    // The player's side of the table, in the garden's own frame (it turns with the garden): each lantern floats a
    // little in front of its bed, toward it.
    const vec3 dockS = g.worldToSim(g.dock().p);
    for (const Visitor& v : g.visitors.list) {
        if (!v.resident || v.state == Visitor::Leaving) continue;
        ResidentLantern L;
        const float hx = clampf(v.home.x, 0.f, W), hz = clampf(v.home.y, 0.f, D);
        L.bed = {hx, sim.sandAt(hx, hz), hz};
        // Beside its bed: not straight over it (shade over a bed, Pottle's umbrella or a hut, hid it there) nor in front
        // (it covered the creature from the player's seat). Some 7 cm to one side as the player sees it (the other side
        // at the plot's edge), a little toward them, a little above the height it stands; bobbing; lit as it settles,
        // dim as it greys.
        float dx = dockS.x - hx, dz = dockS.z - hz;
        const float dl = std::sqrt(dx * dx + dz * dz);
        if (dl > 1e-4f) { dx /= dl; dz /= dl; } else { dx = 0; dz = 1; }
        const float sx = -dz, sz = dx;   // across the player's view
        float lx = hx + sx * 0.068f + dx * 0.012f, lz = hz + sz * 0.068f + dz * 0.012f;
        if (lx < 0.01f || lx > W - 0.01f || lz < 0.01f || lz > D - 0.01f) { lx = hx - sx * 0.068f + dx * 0.012f; lz = hz - sz * 0.068f + dz * 0.012f; }
        lx = clampf(lx, 0.01f, W - 0.01f);
        lz = clampf(lz, 0.01f, D - 0.01f);
        L.ground = sim.sandAt(lx, lz);
        const float lift = std::max(0.040f, speciesDef(v.sp).height * v.size) + 0.022f;
        L.p = {lx, L.ground + lift + 0.004f * std::sin(g.time * 1.3f + v.home.y * 40.f), lz};
        L.settled = v.settledFor;
        L.grow = v.settledFor < 1e8f ? smoothstep(0.4f, 1.6f, v.settledFor) : 1.f;
        L.bright = 1.f - 0.75f * v.grey;
        L.sway = 0.10f * std::sin(g.time * 0.9f + v.home.x * 31.f);
        L.seed = v.home.x * 50.f;
        out.push_back(L);
        from.push_back(L.p);
        whose.push_back(int(out.size()) - 1);
    }
    // Lantern Night (game_kit.cpp, step 7), from 15 s: every lantern lifts off from over its bed (the House's sleepers'
    // from its windows) into an arc over the plot and holds there; from 40 s they drift up and away.
    const float t = g.finaleT;
    if (t <= 15.f) return;
    for (size_t r = 0; r < g.visitors.resting.size(); ++r) {
        from.push_back(g.worldToSim(g.lanternHouseSlot(int(std::min(r, size_t(CritterCtx::kHouseSlots - 1))))));
        whose.push_back(-1);
    }
    const int n = int(from.size());
    const float away = smoothstep(40.f, 46.f, t);
    for (int i = 0; i < n; ++i) {
        const float start = 15.f + 8.f * float(i) / float(std::max(n, 1));
        const float k = smoothstep(start, start + 3.5f, t);
        if (k <= 0) continue;
        const float a = kPi * (float(i) + 0.5f) / float(n);
        const vec3 to = {W * 0.5f - std::cos(a) * W * 0.46f, 0.17f + 0.09f * std::sin(a), D * 0.5f};
        const vec3 p = lerp(from[size_t(i)], to, k) + vec3(0, 0.05f * std::sin(kPi * k) + 0.35f * away, 0);
        ResidentLantern L;
        if (whose[size_t(i)] >= 0) L = out[size_t(whose[size_t(i)])];
        else L.seed = float(i) * 1.7f;
        L.p = p;
        L.rising = true;
        L.grow = 1.f - away;
        L.sway = 0.14f * std::sin(g.time * 0.7f + float(i));
        if (whose[size_t(i)] >= 0) out[size_t(whose[size_t(i)])] = L;
        else out.push_back(L);
    }
}

void Renderer::drawProps(const Game& g, bool shadow) {
    const size_t nsp = g.speciesAssets.size();
    // Each resident's paper lantern over its bed (residentLanterns): the paper glowing, warmer at night; it lights with
    // a little pop as the resident settles, and sways a touch as it bobs.
    if (!shadow && paperLantern_.vao) {
        std::vector<ResidentLantern> ls;
        if (!(filmClean & 512)) residentLanterns(g, ls);
        for (const ResidentLantern& L : ls) {
            if (L.grow <= 0.01f) continue;
            const float s = opt_.desktopPointer || L.rising ? L.grow : L.grow * (1.f + 0.18f * std::sin(kPi * L.grow));
            const mat4 M = simToWorld_ * mat4::translation(L.p) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 0, 1}, L.sway)}) *
                           mat4::scaling({s, s, s});
            const float flick = 0.92f + 0.08f * std::sin(g.time * 7.f + L.seed);
            drawMesh(paperLantern_, M, 2, {0, 0, 0, 0}, {(0.80f + 0.70f * lanternLit_) * flick * L.bright, 1, 0, 0});
            drawMesh(paperLanternTrim_, M, 0, {0, 0, 0, 0}, {1, 1, 0, 0});
        }
    }
    // The basket at the corner (game_kit.cpp), and the overgrown start's stones as faceted rocks.
    if (!visiting() && !opt_.desktopPointer && g.phase == Phase::Playing && basket_.vao) {
        const mat4 bm = mat4::fromPose(g.basketWorld());
        if (shadow) { glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, bm.m); glBindVertexArray(basket_.vao); glDrawElements(GL_TRIANGLES, basket_.count, GL_UNSIGNED_INT, nullptr); }
        else {
            // While it is being taught, or its fan is up, the basket glows warm at its edges (Game::updateFan).
            const float pulse = 0.75f + 0.25f * std::sin(g.time * 2.6f);
            const float glow = std::max(0.85f * smoothstep(0.f, 1.f, g.basketTeachA) * pulse, 0.55f * smoothstep(0.3f, 1.f, g.fanAppear));
            drawMesh(basket_, bm, 0, {0, 0, 0, 0}, {1.f + 0.18f * glow, 1, 0.9f * glow, 0});
        }
    }
    for (const Prop& p : g.world.props) {
        if (!isMess(p.variant) || p.kind != Prop::Stone) continue;
        const int which = int(std::fabs(p.anchor.x * 7919.f + p.anchor.y * 104729.f)) & 3;
        const float sc = messScale(p);
        const mat4 rm = propMatrix(g, p) * mat4::scaling({sc, sc, sc});
        const GpuMesh& rk = messRock_[which];
        if (!rk.vao) continue;
        if (shadow) { glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, rm.m); glBindVertexArray(rk.vao); glDrawElements(GL_TRIANGLES, rk.count, GL_UNSIGNED_INT, nullptr); }
        else drawMesh(rk, rm, 0, {0, 0, 0, 0}, {1, 1, 0, 0});
    }
    for (const Prop& p : g.world.props) {
        if (isMess(p.variant) && p.kind == Prop::Stone) continue;
        const GpuMesh& m = propMesh_[p.kind];
        if (!m.vao) continue;
        const int pm = propModel(p);
        if (pm >= 0 && nsp + size_t(pm) < skinGpu_.size() && skinGpu_[nsp + size_t(pm)].lods) continue;   // drawn as a model
        mat4 model = propMatrix(g, p);
        if (shadow) {
            glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, model.m);
            glBindVertexArray(m.vao);
            glDrawElements(GL_TRIANGLES, m.count, GL_UNSIGNED_INT, nullptr);
        } else {
            drawMesh(m, model, p.kind == Prop::Umbrella ? 5 : 0, {0, 0, 0, 0}, {1, 1, 0, 0});
            // What gives light: lantern panes are dull amber glass by day and bright at night; a hut's doorway is
            // dark until its lamp is lit.
            const GpuMesh& gm = propGlow_[p.kind];
            if (gm.vao && p.tilt <= 1.f) {
                float flick = 0.90f + 0.07f * std::sin(g.time * 13.f + p.p.x * 90.f) + 0.03f * std::sin(g.time * 31.f + p.p.z * 70.f);
                float bright = p.kind == Prop::Torch ? 0.26f + 2.6f * lanternLit_ * flick : 2.0f * lanternLit_ * flick;
                if (bright > 0.08f) drawMesh(gm, model, 2, {0, 0, 0, 0}, {bright, 1, 0, 0});
            }
        }
    }
    if (!shadow && propPreview_) {
        const Prop& prop = *propPreview_;
        const GpuMesh& mesh = propMesh_[prop.kind];
        const int model = propModel(prop);
        const bool skinned = model >= 0 && nsp + size_t(model) < skinGpu_.size() && skinGpu_[nsp + size_t(model)].lods;
        if (mesh.vao && !skinned)
            drawMesh(mesh, propMatrix(g, prop), prop.kind == Prop::Umbrella ? 5 : 0, {0, 0, 0, 0}, {1, 1, 0, 0});
    }
    // The lantern post at the near corner opposite the basket, MENU and NOTES hanging on it (2026-11-22): the garden's
    // own lamp at post height (some 20 cm), its lantern out on the crook away from the middle, its panes always lit.
    if (!opt_.desktopPointer && (g.layout != Layout::Garden || g.basketOpen || g.notesOpen) && g.phase == Phase::Playing && propMesh_[Prop::Torch].vao) {
        const quat outward = quat::axisAngle({0, 1, 0}, g.basketLeft ? 0.f : kPi);
        const mat4 pm = mat4::fromPose(g.dock() * g.postLocal() * Pose{vec3(0, 0, 0), outward}) * mat4::scaling({kPostScale, kPostScale, kPostScale});
        if (shadow) {
            glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, pm.m);
            glBindVertexArray(propMesh_[Prop::Torch].vao);
            glDrawElements(GL_TRIANGLES, propMesh_[Prop::Torch].count, GL_UNSIGNED_INT, nullptr);
        } else {
            drawMesh(propMesh_[Prop::Torch], pm, 0, {0, 0, 0, 0}, {1, 1, 0, 0});
            if (propGlow_[Prop::Torch].vao) drawMesh(propGlow_[Prop::Torch], pm, 2, {0, 0, 0, 0}, {0.66f + 1.5f * lanternLit_, 1, 0, 0});
        }
    }
}

// Scuttlebugs: a body, six legs that step as it walks sideways, two claws it waves and eats with.
void Renderer::drawCreatures(const Game& g, bool shadow) {
    // The visiting animals: one model each, bobbing or hopping as they go.
    for (const Visitor& v : g.visitors.list) {
        if (v.sp < skinGpu_.size() && skinGpu_[v.sp].lods) continue;   // skinned: drawSkinned()
        const SpeciesDef& in = speciesDef(v.sp);
        if (in.legacyMesh < 0 || in.legacyMesh >= kLegacyMeshes) continue;   // no body yet
        if (shadow ? v.spirit > 0.5f : (v.spirit > 0.02f) != spiritPass_) continue;   // wandering spirits are drawn see-through, later
        const float inHop = in.gait == Gait::Hop ? 0.0065f : in.gait == Gait::Slither ? 0.f : 0.0015f;
        float hop = inHop * std::fabs(std::sin(v.hopPhase)) * v.moving;
        float nod = v.state == Visitor::Eat ? 0.35f * (0.5f + 0.5f * std::sin(v.t * 9.f)) : -0.25f * std::sin(v.hopPhase) * v.moving * (inHop > 0.004f ? 1.f : 0.2f);
        mat4 M = simToWorld_ * mat4::translation(v.p + vec3(0, hop, 0)) *
                 mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, v.yaw) * quat::axisAngle({1, 0, 0}, nod)});
        const GpuMesh& vm = visitorMesh_[in.legacyMesh];
        if (shadow) {
            if (!vm.vao) continue;
            glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, M.m);
            glBindVertexArray(vm.vao);
            glDrawElements(GL_TRIANGLES, vm.count, GL_UNSIGNED_INT, nullptr);
            continue;
        }
        if (spiritPass_) drawMesh(vm, M, 0, {0.50f, 0.80f, 1.0f, 0.70f * v.spirit}, {1.f + 0.9f * v.spirit, 1.f - 0.55f * v.spirit, 0.6f * v.spirit, 0});
        else drawMesh(vm, M, 0, {0, 0, 0, 0}, {1, 1, 0, 0});
    }
    if (spiritPass_) return;
    const Species crabSp = speciesByKey("crab");
    if (crabSp < skinGpu_.size() && skinGpu_[crabSp].lods) return;   // the Scuttlebugs are skinned: buildSkinFrame()
    for (const Critter& k : g.creatures.list) {
        float s = 1.25f * (0.55f + 0.45f * k.peek);
        mat4 M = simToWorld_ * mat4::translation(k.p) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, k.yaw)}, {s, s, s});
        if (shadow) {
            glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, M.m);
            glBindVertexArray(crabBody_.vao);
            glDrawElements(GL_TRIANGLES, crabBody_.count, GL_UNSIGNED_INT, nullptr);
            continue;
        }
        const vec4 none(0, 0, 0, 0), ex(1, 1, 0, 0);
        float bob = 0.0004f * std::sin(k.legPhase * 2.f) * k.moving;
        drawMesh(crabBody_, M * mat4::translation({0, bob, 0}), 0, none, ex);
        for (int side = -1; side <= 1; side += 2)
            for (int i = 0; i < 3; ++i) {
                float ph = k.legPhase + i * 2.1f + (side > 0 ? 0.f : kPi);
                float swing = std::sin(ph) * 0.45f * k.moving, lift = std::max(0.f, std::cos(ph)) * 0.35f * k.moving;
                quat q = quat::axisAngle({0, 1, 0}, (i - 1) * -0.45f + swing) * quat::axisAngle({0, 0, 1}, lift);
                mat4 L = M * mat4::translation({side * 0.0058f, 0.0045f, (i - 1) * 0.0034f - 0.0006f}) * mat4::scaling({float(side), 1, 1}) *
                         mat4::fromPose({vec3(0, 0, 0), q});
                drawMesh(crabLeg_, L, 0, none, ex);
            }
        for (int side = -1; side <= 1; side += 2) {
            float up = k.clawUp * (side > 0 ? 1.f : 0.7f);
            quat q = quat::axisAngle({0, 1, 0}, 0.35f) * quat::axisAngle({1, 0, 0}, -0.2f - up * 1.1f);
            mat4 C = M * mat4::translation({side * 0.0052f, 0.0042f, 0.0038f}) * mat4::scaling({float(side), 1, 1}) * mat4::fromPose({vec3(0, 0, 0), q});
            drawMesh(crabClaw_, C, 0, none, ex);
        }
    }
}

// Lights the ground once per sand cell into two small textures (see kBakeFS).
void Renderer::bakeGround() {
    if (!bakeFbo_ || !bake_.id) return;
    glBindFramebuffer(GL_FRAMEBUFFER, bakeFbo_);
    glViewport(0, 0, nx_, nz_);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    bindSimTextures();
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, 0);   // not while they are being written
    glActiveTexture(GL_TEXTURE8); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(bake_.id);
    glBindVertexArray(gridVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::renderShadows(const Game& g) {
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glViewport(0, 0, opt_.shadowSize, opt_.shadowSize);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo_);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 2.0f);
    bindSimTextures();
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);

    glUseProgram(shTerrain_.id);
    glUniform1i(shTerrain_.stride, 2);
    glBindVertexArray(gridVao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, shadowGridIbo_);
    glDrawElements(GL_TRIANGLES, shadowGridCount_, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(gridVao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gridIbo_);  // restore the VAO's element buffer

    glUseProgram(shMesh_.id);
    auto cast = [&](const GpuMesh& m, const mat4& model) {
        if (!m.vao) return;
        glUniformMatrix4fv(shMesh_.model, 1, GL_FALSE, model.m);
        glBindVertexArray(m.vao);
        glDrawElements(GL_TRIANGLES, m.count, GL_UNSIGNED_INT, nullptr);
    };
    cast(rocks_, simToWorld_);
    if (g.slab && g.phase == Phase::Playing && !(opt_.debugSkip & 8)) cast(rim_, simToWorld_);
    drawProps(g, true);
    for (const Tool& t : g.tools) if (!visiting() && toolVisible(t) && !toolModelDrawn(g, t)) cast(toolMesh(t), toolMatrix(t));
    for (int h = 0; h < 2; ++h)
        if (handMesh_[h].count) cast(handMesh_[h], mat4::identity());
    drawCreatures(g, true);
    drawSkinned(g, SkinPass::Shadow);
    if (!blobInst_.empty() && shBlob_.id && !(opt_.debugSkip & 32)) {
        glUseProgram(shBlob_.id);
        glBindVertexArray(blobVao_);
        glDrawElementsInstanced(GL_TRIANGLES, blobCount_, GL_UNSIGNED_INT, nullptr, GLsizei(blobInst_.size() / 12));
        ++statSkinDraws;
        statSkinTris += int(blobCount_ / 3) * int(blobInst_.size() / 12);
        statSkinShadowTris += int(blobCount_ / 3) * int(blobInst_.size() / 12);
    }
    glUseProgram(shMesh_.id);
    if (g.mode == GameMode::Tide) {
        float top = g.sim.sandAt(g.castle.x, g.castle.y);
        float tilt = g.gameOver ? 1.45f : (1.f - clampf(g.castleHealth, 0.f, 1.f)) * 0.8f;
        cast(flag_, simToWorld_ * mat4::translation({g.castle.x, top - 0.004f, g.castle.y}) *
                        mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 0, 1}, -tilt)}));
    }
    drawDecor(shInst_, true);

    glDisable(GL_POLYGON_OFFSET_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::use(const Program& p) {
    glUseProgram(p.id);
    if (p.viewId >= 0) glUniform1i(p.viewId, curView_);
}

void Renderer::drawMesh(const GpuMesh& m, const mat4& model, int mat, vec4 tint, vec4 extra) {
    if (!m.vao) return;
    glUniformMatrix4fv(mesh_.model, 1, GL_FALSE, model.m);
    glUniform1i(mesh_.mat, mat);
    glUniform4f(mesh_.tint, tint.x, tint.y, tint.z, tint.w);
    glUniform4f(mesh_.extra, extra.x, extra.y, extra.z, extra.w);
    glBindVertexArray(m.vao);
    glDrawElements(GL_TRIANGLES, m.count, GL_UNSIGNED_INT, nullptr);
}

void Renderer::drawScene(const Game& g, int viewIndex) {
    using namespace ToolGeo;
    curView_ = viewIndex;
    if (gardenWalk && gardenWalk->blink()) {
        glClearColor(.015f,.025f,.019f,1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); return;
    }
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo_);
    SkyLight sky = skyAt(g.timeOfDay, g.weather.overcast);
    if (opt_.passthrough) {
        // The room itself takes on the hour and the weather: the frame is cleared to a thin veil (premultiplied)
        // that the passthrough picture shows through, deep blue at night and a soft grey under cloud.
        float built = g.phase == Phase::Placing || g.phase == Phase::Menu ? 0.f : 1.f;
        float a = built * clampf(0.62f * sky.night + 0.18f * g.weather.overcast * (1.f - sky.night) + 0.08f * g.weather.rain, 0.f, 0.68f);
        vec3 veil = mixv(vec3(0.20f, 0.24f, 0.30f), vec3(0.012f, 0.020f, 0.055f), sky.night);
        glClearColor(veil.x * a, veil.y * a, veil.z * a, a);
    }
    else {
        vec3 bg = mixv(mixv(vec3(0.34f, 0.30f, 0.27f), vec3(0.22f, 0.25f, 0.29f), g.weather.overcast), vec3(0.02f, 0.03f, 0.06f), sky.night);
        // In the cozy room, beyond its window: the town's sky (only ever seen past the painting's edge).
        if (roomLoaded_ && g.roomShown()) bg = mixv(vec3(0.36f, 0.41f, 0.50f), vec3(0.03f, 0.05f, 0.10f), sky.night) * g.roomAppear;
        if (visiting()) bg = mixv(vec3(.35f,.55f,.65f),vec3(.06f,.10f,.15f),sky.night);
        glClearColor(bg.x, bg.y, bg.z, 1);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    bindSimTextures();

    const mat4 boxM = mat4::fromPose(g.boxPose);
    const mat4 tableM = mat4::fromPose(g.tablePose);   // the room's table and floor do not turn with the garden
    const bool built = g.phase != Phase::Placing;
    const vec4 noTint(0, 0, 0, 0);
    if (g.phase == Phase::Menu) { drawMenuScene(g, tableM); return; }   // the journal alone in the room

    use(mesh_);
    if (visiting()) {
        // Soft silhouettes beyond the enlarged plot give a player looking up a stable horizon.
        for (int i=0; i<12; ++i) {
            const float angle=(2*kPi/12.f)*i;
            const float radius=1.34f+ .15f*std::sin(2.4f*i);
            const float lift=.095f*std::cos(1.85f*i);
            const vec4 tone=i%2 ? vec4{.29f,.46f,.45f,1} : vec4{.35f,.49f,.48f,1};
            const mat4 hill=boxM*mat4::translation({radius*std::cos(angle),-.18f+lift,radius*std::sin(angle)})
                *mat4::scaling({56,24,53});
            drawMesh(sphere_,hill,0,tone,{1,1,0,0});
        }
    }
    if (!opt_.passthrough && !visiting()) {
        // The cozy room around the table (renderer_room.cpp), or the plain floor while it is not up.
        const bool room = roomLoaded_ && g.roomShown() && g.roomAppear > 0.f;
        if (room) {
            drawRoom(g, tableM, sky.night);
            use(mesh_);
        } else {
            drawMesh(floor_, tableM, 0, noTint, {1, 1, 0, 0});
        }
        // In the room the table is the workroom's own, old and dark (in passthrough it is the real one, not drawn).
        drawMesh(table_, tableM, 1, room ? vec4(0.17f, 0.10f, 0.06f, 0.86f) : noTint, {1, 1, 0, 0.0f});
    }
    if (built && !g.slab) {
        mat4 rise = mat4::translation({0, -Game::kFloorT, 0}) * mat4::scaling({1, std::max(g.wallRise, 0.001f), 1}) *
                    mat4::translation({0, Game::kFloorT, 0});
        drawMesh(frame_, boxM * rise, 1, noTint, {1, 1, 0, Game::kW * 0.5f});
    }

    if (built && texState_) {
        use(sand_);
        if (lodCount_ && !(opt_.debugSkip & 16)) {
            glBindVertexArray(lodVao_);
            if (!(opt_.debugSkip & 4)) glDrawElements(GL_TRIANGLES, lodCount_, GL_UNSIGNED_INT, nullptr);
        } else {
            glBindVertexArray(gridVao_);
            if (!(opt_.debugSkip & 4)) glDrawElements(GL_TRIANGLES, gridIndexCount_, GL_UNSIGNED_INT, nullptr);
        }
        if (g.slab) {
            use(skirt_);
            glUniform1i(skirt_.water, 0);
            glBindVertexArray(skirtVao_);
            glDrawElements(GL_TRIANGLES, skirtCount_, GL_UNSIGNED_INT, nullptr);
        }
        use(mesh_);
        float rs = clampf((g.wallRise - 0.2f) / 0.8f, 0.f, 1.f);
        if (rocks_.vao && rs > 0 && !(opt_.debugSkip & 8)) {
            mat4 rm = simToWorld_ * mat4::scaling({1, std::max(rs, 0.001f), 1});
            drawMesh(rocks_, rm, 4, noTint, {1, 1, 0, 0});
        }
        if (g.phase == Phase::Playing) {
            if (g.slab && rim_.vao && !(opt_.debugSkip & 8)) drawMesh(rim_, simToWorld_, 0, noTint, {1, 1, 0, 0});
            // Kuro's plank beside the plot, in passthrough (in the cozy room he lies on the sill).
            if (!visiting() && g.slab && kuroPlank_.vao && !g.roomShown() && g.kuro.cornerAppear > 0.01f) {
                const Game::KuroPlank kp = g.kuroPlank();
                drawMesh(kuroPlank_, mat4::fromPose(g.tablePose) * mat4::translation(kp.mid) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, kp.yaw)}),
                         0, noTint, {1, 1, 0, 0});
            }
            if (!(opt_.debugSkip & 8)) drawProps(g, false);
            drawCreatures(g, false);
            drawSkinned(g, SkinPass::Solid);
            use(inst_);
            drawDecor(inst_, false);
            if (!tuftData_.empty() && !(opt_.debugSkip & 1)) {
                glBindBuffer(GL_ARRAY_BUFFER, tuftVbo_);
                for (int v = 0; v < kTuftKinds; ++v) {
                    if (!tuftCount_[v] || !tuftMesh_[v].vao) continue;
                    glBindVertexArray(tuftMesh_[v].vao);
                    size_t off = size_t(tuftStart_[v]) * 32;
                    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 32, (void*)off);
                    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 32, (void*)(off + 16));
                    glDrawElementsInstanced(GL_TRIANGLES, tuftMesh_[v].count, GL_UNSIGNED_INT, nullptr, tuftCount_[v]);
                }
            }
        }
    }

    use(mesh_);
    if (built && !visiting()) {
        for (const Tool& t : g.tools) {
            if (!toolVisible(t)) continue;
            mat4 tm = toolFrame(t);
            vec4 ex(1, 1, t.highlight * 0.7f, 0);
            const bool model = toolModelDrawn(g, t);   // drawn from its Tripo model with the skinned instances
            if (t.kind == Tool::Scoop) {
                if (!model) drawMesh(scoop_, tm, 0, noTint, ex);
                float f = clampf(t.load / kScoopCapacity, 0.f, 1.f);
                if (f > 0.002f) {
                    float sf = std::sqrt(f);
                    vec3 sc = {kBowlR * 0.95f * std::min(1.f, 0.35f + 0.65f * sf), f * (kBowlR + 0.010f),
                               0.5f * (kBowlBack - kBowlFront) * 0.95f * (0.45f + 0.55f * sf)};
                    mat4 dm = tm * mat4::translation({0, kBowlYc - kBowlR + 0.003f, 0.5f * (kBowlBack + kBowlFront)}) *
                              mat4::scaling(sc);
                    vec3 lc = loadColour(t.loadMoist, t.loadDirt, t.loadSnow);
                    drawMesh(dome_, dm, 7, {lc.x, lc.y, lc.z, 1.f}, {1, 1, 0, 0});
                }
            } else if (t.kind == Tool::Bottle) {
                if (!model) {
                    drawMesh(bottle_, tm, 0, noTint, ex);
                    mat4 trig = tm * mat4::translation({0, 0.0f, -0.030f}) *
                                mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, t.trigger * 0.35f)});
                    drawMesh(trigger_, trig, 0, noTint, ex);
                }
            } else if (t.kind == Tool::Bucket) {
                if (!model) drawMesh(bucket_, toolMatrix(t), 0, noTint, ex);
                float f = clampf(t.load / kBucketCap, 0.f, 1.f);
                if (f > 0.01f) {
                    // Sand inside: a shallow mound at the fill level.
                    float r = lerpf(kBucketTop, kBucketRim, f) * 0.92f;
                    mat4 dm = tm * mat4::translation({0, kBucketRimY - kBucketH + f * kBucketH - 0.004f, 0}) *
                              mat4::scaling({r, 0.006f, r});
                    vec3 lc = loadColour(t.loadMoist, 0.f, 0.f);
                    drawMesh(dome_, dm, 7, {lc.x, lc.y, lc.z, 1.f}, {1, 1, 0, 0});
                }
            } else if (t.kind == Tool::Seeds) {
                if (!model) drawMesh(pouch_, tm, 0, noTint, ex);
                // A bead on the tie shows which seed is inside.
                Rgba c = seedInfo(t.species).colour;
                vec4 tint(std::pow(c.r / 255.f, 2.2f), std::pow(c.g / 255.f, 2.2f), std::pow(c.b / 255.f, 2.2f), 1.f);
                drawMesh(sphere_, tm * mat4::translation({0, 0.038f, 0.0105f}) * mat4::scaling({0.42f, 0.42f, 0.42f}), 0, tint, ex);
            } else if (t.kind == Tool::Sack) {
                // The sack is the pouch's big brother; the bead shows what is in it.
                static const vec3 kStuff[3] = {vec3(0.70f, 0.55f, 0.24f), vec3(0.92f, 0.96f, 1.0f), vec3(0.075f, 0.035f, 0.015f)};
                mat4 sm = tm * mat4::scaling({1.7f, 1.7f, 1.7f});
                if (!model) drawMesh(pouch_, sm, 0, {0.45f, 0.36f, 0.22f, 0.55f}, ex);
                vec3 c = kStuff[t.species < 0 || t.species > 2 ? 0 : t.species];
                if (!opt_.desktopPointer) drawMesh(sphere_, sm * mat4::translation({0, 0.038f, 0.0105f}) * mat4::scaling({0.5f, 0.5f, 0.5f}), 0, {c.x, c.y, c.z, 1.f}, ex);
            } else if (!model) {
                drawMesh(toolMesh(t), tm, 0, noTint, ex);
            }
        }
        // The prop tray: small turning models of each prop.
        if (!opt_.desktopPointer) {
            for (const Game::TrayProp& tp : g.propTray) {
                const GpuMesh& pm = propMesh_[tp.kind];
                if (!pm.vao) continue;
                {
                    Prop probe{tp.kind};
                    const int mm = propModel(probe);
                    const size_t ws = g.speciesAssets.size() + size_t(std::max(0, mm));
                    if (mm >= 0 && ws < skinGpu_.size() && skinGpu_[ws].lods) continue;   // drawn as a model
                }
                float s = tp.kind == Prop::Hut || tp.kind == Prop::Umbrella ? 0.46f : 0.72f;
                mat4 model = mat4::translation(tp.p) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, tp.yaw)}) * mat4::scaling({s, s, s});
                drawMesh(pm, model, tp.kind == Prop::Umbrella ? 5 : 0, noTint, {1, 1, 0.25f, 0});
            }
        }
        // The dots over a held pouch or sack.
        if (!opt_.desktopPointer) {
            for (const Game::PickDot& d : g.picker) {
                vec4 tint(std::pow(d.colour.r / 255.f, 2.2f), std::pow(d.colour.g / 255.f, 2.2f), std::pow(d.colour.b / 255.f, 2.2f), 1.f);
                float s = d.on ? 1.35f : 0.8f;
                drawMesh(sphere_, mat4::translation(d.p) * mat4::scaling({s, s, s}), 0, tint, {d.on ? 1.5f : 1.f, 1, d.on ? 0.6f : 0.f, 0});
            }
        }
    }
    if (built && g.mode == GameMode::Tide) {
        float top = g.sim.sandAt(g.castle.x, g.castle.y);
        float tilt = g.gameOver ? 1.45f : (1.f - clampf(g.castleHealth, 0.f, 1.f)) * 0.8f;
        mat4 fm = simToWorld_ * mat4::translation({g.castle.x, top - 0.004f, g.castle.y}) *
                  mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 0, 1}, -tilt)});
        drawMesh(flag_, fm, 5, noTint, {1, 1, 0, 0});
    }
    if (!opt_.desktopPointer && g.phase != Phase::Building) {
        for (int h = 0; h < 2; ++h) {
            if (!g.handValid[h] || g.holding(h)) continue;
            float p = g.handPress[h];
            if (g.handSeed[h] >= 0) {
                // The seed resting on your open hand.
                Rgba c = seedInfo(g.handSeed[h]).colour;
                vec4 tint(std::pow(c.r / 255.f, 2.2f), std::pow(c.g / 255.f, 2.2f), std::pow(c.b / 255.f, 2.2f), 1.f);
                drawMesh(sphere_, mat4::translation(g.handGrip[h].p + vec3(0, 0.0125f, 0)) * mat4::scaling({0.2f, 0.2f, 0.2f}), 0, tint, {1, 1, 0, 0});
            }
            if (g.pinchSeed[h] >= 0) {
                // The one seed held between finger and thumb.
                Rgba c = seedInfo(g.pinchSeed[h]).colour;
                vec4 tint(std::pow(c.r / 255.f, 2.2f), std::pow(c.g / 255.f, 2.2f), std::pow(c.b / 255.f, 2.2f), 1.f);
                drawMesh(sphere_, mat4::translation(g.pinchSeedAt[h]) * mat4::scaling({0.30f, 0.30f, 0.30f}), 0, tint, {1, 1, 0.3f, 0});
            }
            if (g.handBare[h]) {
                // A bare hand needs no cursor. What it shows is the sand it is carrying.
                float f = clampf(g.handLoad[h] / 6.0e-5f, 0.f, 1.f);
                if (f > 0.01f) {
                    float sf = std::sqrt(f);
                    float rr = 0.030f * (0.40f + 0.60f * sf);
                    mat4 dm = mat4::translation(g.handPose[h].palm + g.handPose[h].fingers * 0.012f + vec3(0, 0.001f, 0)) * mat4::scaling({rr, f * 0.022f, rr});
                    vec3 lc = loadColour(g.handLoadMoist[h], g.handLoadDirt[h], g.handLoadSnow[h]);
                    drawMesh(dome_, dm, 7, {lc.x, lc.y, lc.z, 1.f}, {1, 1, 0, 0});
                }
                continue;
            }
            if (g.handPoke[h]) {
                // Poking: a small fingertip cursor at the controller's tip.
                if (!(filmClean & 1024)) drawMesh(sphere_, mat4::translation(g.handTip[h]) * mat4::scaling({0.7f, 0.7f, 0.7f}), 0,
                         {1.f, 0.55f, 0.15f, p * 0.8f}, {1, 1, 0, 0});
                continue;
            }
            if (!(filmClean & 1024))
                drawMesh(sphere_, mat4::translation(g.handGrip[h].p), 0, {1.f, 0.55f, 0.15f, p * 0.8f},
                         {1, 1, g.hoverTool[h] >= 0 ? 0.8f : 0.f, 0});
        }
    }

    // The gloves (matte, like cloth).
    if (!(opt_.passthrough && opt_.handCutout))
        for (int h = 0; h < 2; ++h)
            if (handMesh_[h].count) drawMesh(handMesh_[h], mat4::identity(), 5, noTint, {1, 1, 0, 0});

    if (partOpaque_ > 0 || partBlend_ > 0) {
        use(particle_);
        glBindVertexArray(partVao_);
        glBindBuffer(GL_ARRAY_BUFFER, partVbo_);
        if (partOpaque_ > 0) {
            glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PartGpu), (void*)0);
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(PartGpu), (void*)16);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PartGpu), (void*)32);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, partOpaque_);
        }
    }

    // ---- translucent ----
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);

    use(mesh_);
    if (built) drawMesh(contact_, boxM, 3, noTint, {1, g.wallRise, 0, 0});

    if (built && texState_ && g.slab && g.sim.sea.on) {
        use(skirt_);
        glUniform1i(skirt_.water, 1);
        glBindVertexArray(skirtVao_);
        glDrawElements(GL_TRIANGLES, skirtCount_, GL_UNSIGNED_INT, nullptr);
    }
    if (built && texState_ && g.sim.waterBandMax >= g.sim.waterBandMin && !(opt_.debugSkip & 2)) {
        int j0 = std::max(0, g.sim.waterBandMin * SandSim::TS - 1);
        int j1 = std::min(nz_ - 1, (g.sim.waterBandMax + 1) * SandSim::TS + 1);
        if (j1 > j0) {
            use(water_);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // premultiplied
            glBindVertexArray(gridVao_);
            size_t first = size_t(j0) * (nx_ - 1) * 6;
            GLsizei count = GLsizei(size_t(j1 - j0) * (nx_ - 1) * 6);
            glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, (void*)(first * 4));
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }
    }

    if (partBlend_ > 0) {
        use(particle_);
        glBindVertexArray(partVao_);
        glBindBuffer(GL_ARRAY_BUFFER, partVbo_);
        size_t off = size_t(partOpaque_) * sizeof(PartGpu);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PartGpu), (void*)off);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(PartGpu), (void*)(off + 16));
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PartGpu), (void*)(off + 32));
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, partBlend_);
    }

    use(mesh_);
    // The lesson's ghost hand, see-through, and what it holds (game/tutorial.h).
    if ((!visiting() || ghostIsCoach_) && ghostMesh_.count && g.phase == Phase::Playing && !(filmClean & 64)) {
        const bool lessonGhost = g.lesson.ghostDraw() > 0.01f && !ghostIsCoach_;
        const float loop = std::fmod(g.time, 2.6f) / 2.6f;   // the basket's ghost fades at each loop's ends
        const float a = ghostIsCoach_ ? gardenWalk->coachGhostA
                      : lessonGhost ? g.lesson.ghostDraw() : g.basketGhostA * smoothstep(0.f, 0.12f, loop) * (1.f - smoothstep(0.88f, 1.f, loop));
        const vec4 ghostTint(0.62f, 0.80f, 1.0f, 0.85f);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        // Depth first, then colour on the nearest surface only: the fingers no longer stack into a white blob.
        glDepthMask(GL_TRUE);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        drawMesh(ghostMesh_, mat4::identity(), 2, ghostTint, {1.0f, 0.f, 1, 0});
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        drawMesh(ghostMesh_, mat4::identity(), 2, ghostTint, {1.05f, 0.40f * a, 1, 0});
        const int holds = lessonGhost ? g.lesson.ghostHolds : -1;
        const mat4 hm = mat4::fromPose(g.lesson.ghostHoldPose);
        const GpuMesh* held = nullptr;
        mat4 heldM = hm;
        if (holds == Tool::Scoop) held = &scoop_;
        else if (holds == Tool::Bottle) held = &bottle_;
        else if (holds == Tool::Seeds) held = &pouch_;
        else if (holds >= 100 && holds - 100 < Prop::KindCount) {
            const int kind = holds - 100;
            if (propMesh_[kind].vao) { held = &propMesh_[kind]; heldM = hm * mat4::scaling({0.9f, 0.9f, 0.9f}); }
            else { held = &sphere_; heldM = hm * mat4::translation({0, 0.003f, 0}) * mat4::scaling({1.05f, 0.30f, 1.05f}); }   // a slice: a flat round
        } else if (holds == -2) {
            held = &sphere_;
            heldM = hm * mat4::scaling({0.28f, 0.28f, 0.28f});   // a seed
        }
        if (held && held->vao) drawMesh(*held, heldM, 2, ghostTint, {1.05f, 0.38f * a, 1, 0});
        glDepthMask(GL_TRUE);
    }
    // A glowing ring of radius r (m) lying flat at a world point.
    auto glowRing = [&](vec3 at, float r, float bright, float alpha) {
        float s = r / 0.03f;
        drawMesh(ring_, mat4::translation(at) * mat4::scaling({s, 1, s}), 2, noTint, {bright, alpha, 0, 0});
    };
    const Tool& shovel = g.tools[Tool::Scoop];
    if (!opt_.desktopPointer && g.layout == Layout::Garden && !g.lesson.active() && shovel.heldBy >= 0 && shovel.scoopContact > 0) {
        vec3 center = shovel.scoopContactAt;
        if (g.sim.inside(center.x,center.z)) {
            center.y = g.sim.surfaceAt(center.x,center.z)+.003f;
            const float scale = shovel.scoopRadius/.030f;
            drawMesh(ring_,simToWorld_ * mat4::translation(center) * mat4::scaling({scale,.5f,scale}),2,
                     {.88f,.90f,.71f,1.f},{1.f,.75f,0,0});
        }
    }
    if (opt_.desktopPointer && groundCursorVisible_ && g.phase == Phase::Playing) {
        // A pale ring with a dark outside edge remains visible on wet soil, sand and snow.
        vec3 center = g.worldToSim(groundCursor_);
        // The shovel lowers the center of the hole while charging. Keep its guide on the rim.
        if (g.tools[Tool::Scoop].heldBy >= 0 && g.sim.inside(center.x, center.z)) {
            for (int i = 0; i < 16; ++i) {
                const float angle = 2.f * kPi * i / 16.f;
                const float x = center.x + groundCursorRadius_ * std::cos(angle);
                const float z = center.z + groundCursorRadius_ * std::sin(angle);
                if (g.sim.inside(x, z)) center.y = std::max(center.y, g.sim.surfaceAt(x, z));
            }
        }
        const mat4 at = mat4::translation(g.simToWorld(center + vec3(0, .004f, 0)));
        const float scale = groundCursorRadius_ / .030f;
        drawMesh(ring_, at * mat4::scaling({scale+.06f, 0.50f, scale+.06f}), 2,
                 {0.035f, 0.047f, 0.042f, 1.f}, {1.f, 0.70f, 0, 0});
        vec4 tint{.92f,.94f,.78f,1.f};
        if (cropNeed_) {
            tint = {.49f,.95f,.53f,1.f};
            if (*cropNeed_ == PlantNeed::Water) tint = {.32f,.78f,1.f,1.f};
            if (*cropNeed_ == PlantNeed::Ground) tint = {1.f,.73f,.28f,1.f};
        }
        drawMesh(ring_, at * mat4::scaling({scale, 0.52f, scale}), 2, tint, {1.f, 0.95f, 0, 0});
    }
    if (g.phase == Phase::Placing) {
        float pulse = 0.5f + 0.5f * std::sin(g.time * 5.f);
        if (g.placeHand >= 0) {
            // A bare hand is placing: the outline brightens as the hand settles, rings spread from
            // under it (quicker and brighter the longer it is still), and one ring closes in on it.
            float d = g.placeDwell;
            drawMesh(frame_, boxM, 1, {1.f, 0.9f, 0.6f, 0.25f}, {1, 0.22f + 0.55f * d + 0.08f * pulse, 0.5f, Game::kW * 0.5f});
            vec3 at = g.placeAt + vec3(0, 0.003f, 0);
            for (int k = 0; k < 3; ++k) {
                float ph = g.time * (0.55f + 1.3f * d) + k / 3.f;
                ph -= std::floor(ph);
                glowRing(at, 0.035f + ph * 0.20f, 1.2f + d, (1.f - ph) * (0.30f + 0.70f * d));
            }
            glowRing(at, lerpf(0.34f, 0.045f, d * d * (3.f - 2.f * d)), 1.6f, 0.35f + 0.6f * d);
        } else {
            drawMesh(frame_, boxM, 1, {1.f, 0.9f, 0.6f, 0.25f}, {1, 0.30f + 0.15f * pulse, 0.5f, Game::kW * 0.5f});
            float rs = 1.f + 0.25f * pulse;
            mat4 rm = boxM * mat4::translation({0, -Game::kFloorT + 0.002f, Game::kD * 0.5f + Game::kWallT}) *
                      mat4::scaling({rs, 1, rs});
            drawMesh(ring_, rm, 2, noTint, {1.2f, 0.9f, 0, 0});
        }
    } else if (g.placeFlash < 0.9f) {
        // Anchored: a pulse runs out from the hand across the table.
        float t = g.placeFlash / 0.9f, fade = (1.f - t) * (1.f - t);
        vec3 at = g.placeAt + vec3(0, 0.004f, 0);
        glowRing(at, 0.05f + t * 0.95f, 2.2f, fade);
        glowRing(at, 0.03f + t * 0.60f, 1.8f, fade * 0.7f);
        drawMesh(frame_, boxM, 1, {1.f, 0.9f, 0.6f, 0.25f}, {1, 0.8f * fade, 0.5f, Game::kW * 0.5f});
    }
    // Wandering spirits: see-through, so they are drawn after everything solid. A depth-only pass first keeps each one
    // to a single layer (no insides showing through).
    {
        bool any = false;
        for (const Visitor& v : g.visitors.list) any = any || v.spirit > 0.02f;
        const size_t sprayer = g.speciesAssets.size() + size_t(WorldModel::ToolBottle);
        const bool glass = toolVisible(g.tools[Tool::Bottle]) && sprayer < skinGpu_.size() &&
                           skinGpu_[sprayer].lod[0].glassCount > 0;
        if ((any || glass) && g.phase == Phase::Playing) {
            glDepthMask(GL_TRUE);
            for (int pass = 0; pass < 2; ++pass) {
                if (pass == 0) { glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glDisable(GL_BLEND); }
                else { glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glEnable(GL_BLEND); glDepthMask(GL_FALSE); }
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                use(mesh_);
                spiritPass_ = true;
                drawCreatures(g, false);
                spiritPass_ = false;
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // the skinned shader premultiplies
                if (any) drawSkinned(g, SkinPass::Spirits);
                if (glass) drawSkinned(g, SkinPass::Glass);
            }
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            use(mesh_);
        }
    }
    if (built && g.phase == Phase::Playing && !(opt_.debugSkip & 128)) drawAtmosphere();
    if (gardenWalk && gardenWalk->ready) drawWalkMap(g);
    if (uiTex_ && ui_.id) {
        drawUi();
        use(mesh_);
    } else {
        // No atlas: the plain pixel-text UI.
        if (!opt_.desktopPointer && g.hintAlpha > 0.01f && text_.vao)
            drawMesh(text_, mat4::fromPose(g.hintPose), 2, noTint, {1, g.hintAlpha, 0, 0});
        // The journal: what the residents want, ticked off as the land provides it.
        if (g.phase == Phase::Playing && !g.journal.empty() && g.cardShow[int(Card::Journal)] > 0.5f) {
            if (g.journal != journalCached_) {
                journalCached_ = g.journal;
                release(journalText_);
                journalText_ = upload(makeText(journalCached_, 0.0011f, rgb(0.20f, 0.13f, 0.08f), rgb(0.95f, 0.90f, 0.78f, 0.96f)));
            }
            drawMesh(journalText_, mat4::fromPose(g.journalPose), 2, noTint, {1, 1, 0, 0});
        }
        // The guide: who will come, and what each one wants.
        if (g.phase == Phase::Playing && !g.visitors.guide.empty() && g.cardShow[int(Card::Guide)] > 0.5f) {
            if (g.visitors.guide != guideCached_) {
                guideCached_ = g.visitors.guide;
                release(guideText_);
                guideText_ = upload(makeText(guideCached_, 0.0010f, rgb(0.20f, 0.13f, 0.08f), rgb(0.95f, 0.90f, 0.78f, 0.96f)));
            }
            drawMesh(guideText_, mat4::fromPose(g.guidePose), 2, noTint, {1, 1, 0, 0});
        }
        // Menu buttons: sand-coloured tiles; the current choice lit, hover brightens, a press flashes.
        if (!opt_.desktopPointer && g.phase != Phase::Placing && !g.menu.empty()) {
            if (menuText_.size() != g.menu.size()) {
                for (GpuMesh& m : menuText_) release(m);
                menuText_.clear();
                for (const MenuButton& b : g.menu) menuText_.push_back(upload(makeText(b.label, 0.00135f, rgb(0.15f, 0.10f, 0.06f), rgb(0, 0, 0, 0))));
            }
            glDisable(GL_BLEND);
            glDepthMask(GL_TRUE);
            for (size_t k = 0; k < g.menu.size(); ++k) {
                const MenuButton& b = g.menu[k];
                if (!b.shown) continue;
                mat4 bm = mat4::fromPose(g.menuWorld(b)) * mat4::translation({0, 0, -std::max(b.press.sink, 0.004f * std::max(b.flash, b.hold))});
                vec3 base = b.active ? vec3(1.0f, 0.78f, 0.36f) : vec3(0.93f, 0.86f, 0.70f);
                base = mixv(base, vec3(1.0f, 0.62f, 0.20f), b.hold);   // filling up while it is held
                float lift = 0.85f + 0.35f * b.hover + 0.4f * b.flash + 0.3f * b.hold;
                drawMesh(menuPanel_, bm, 2, {base.x * lift, base.y * lift, base.z * lift, 1.f}, {1, 1, 0, 0});
                drawMesh(menuText_[k], bm * mat4::translation({0, 0, 0.0005f}), 2, noTint, {1, 1, 0, 0});
            }
            glEnable(GL_BLEND);
            glDepthMask(GL_FALSE);
        }
    }

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    // Passthrough: cut the real hands out of everything drawn behind them. Where the sand (or a
    // tool, or a wall) is nearer than the hand it stays, so a hand pushed into the sand goes under it.
    if (opt_.passthrough && opt_.handCutout && (handMesh_[0].count || handMesh_[1].count)) {
        use(mesh_);
        for (int h = 0; h < 2; ++h)
            if (handMesh_[h].count) drawMesh(handMesh_[h], mat4::identity(), 6, noTint, {1, 1, 0, 0});
    }
    glBindVertexArray(0);
}

// ---------------- Skinned creatures ----------------
// LOD 2's vertices, with only their two heaviest bone weights (renormalised) when `two`: the shaders stop at the first
// zero weight, so a far vertex costs two palette reads instead of up to four. `many` counts the vertices that had more.
std::vector<SkinVertex> Renderer::lod2Verts(const CreatureAsset& a, bool two, int* many) const {
    std::vector<SkinVertex> v = a.lods.size() >= 2 ? a.lods[1].verts : std::vector<SkinVertex>();
    int n = 0;
    for (SkinVertex& x : v) {
        // Heaviest first (the export sorts them, but don't rely on it).
        int o[4] = {0, 1, 2, 3};
        std::sort(o, o + 4, [&](int p, int q) { return x.weights[p] > x.weights[q]; });
        if (x.weights[o[2]] == 0) continue;
        ++n;
        if (!two) continue;
        const int w0 = x.weights[o[0]], w1 = x.weights[o[1]];
        const uint8_t j0 = x.joints[o[0]], j1 = x.joints[o[1]];
        const int k0 = int(std::lround(255.0 * w0 / std::max(1, w0 + w1)));
        x.joints[0] = j0; x.joints[1] = j1; x.joints[2] = 0; x.joints[3] = 0;
        x.weights[0] = uint8_t(k0); x.weights[1] = uint8_t(255 - k0); x.weights[2] = 0; x.weights[3] = 0;
    }
    if (many) *many = n;
    return v;
}

// Toon experiment (2026-11-24): smooth normals. Vertices at the same place (split at UV seams or hard edges) share one
// normal, the area-weighted average of the faces round them; then each is averaged with its neighbours a few times,
// which irons out the noise a decimated scan leaves (it shows as facets once light falls in bands).
static void toonSmoothNormals(std::vector<SkinVertex>& v, const std::vector<uint16_t>& idx, int iters) {
    if (v.empty() || idx.size() < 3) return;
    std::unordered_map<uint64_t, int> groupOf;
    std::vector<int> g(v.size());
    int ng = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        const int64_t qx = int64_t(std::llround(v[i].px * 2e5)), qy = int64_t(std::llround(v[i].py * 2e5)), qz = int64_t(std::llround(v[i].pz * 2e5));
        const uint64_t key = (uint64_t(qx & 0x1FFFFF) << 42) | (uint64_t(qy & 0x1FFFFF) << 21) | uint64_t(qz & 0x1FFFFF);
        auto it = groupOf.find(key);
        if (it == groupOf.end()) it = groupOf.emplace(key, ng++).first;
        g[i] = it->second;
    }
    std::vector<vec3> n(size_t(ng), vec3(0, 0, 0));
    std::vector<std::vector<int>> nb(static_cast<size_t>(ng));
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const SkinVertex &a = v[idx[t]], &b = v[idx[t + 1]], &c = v[idx[t + 2]];
        const vec3 fn = cross(vec3(b.px - a.px, b.py - a.py, b.pz - a.pz), vec3(c.px - a.px, c.py - a.py, c.pz - a.pz));   // area-weighted
        const int ga = g[idx[t]], gb = g[idx[t + 1]], gc = g[idx[t + 2]];
        n[size_t(ga)] = n[size_t(ga)] + fn; n[size_t(gb)] = n[size_t(gb)] + fn; n[size_t(gc)] = n[size_t(gc)] + fn;
        nb[size_t(ga)].push_back(gb); nb[size_t(ga)].push_back(gc);
        nb[size_t(gb)].push_back(ga); nb[size_t(gb)].push_back(gc);
        nb[size_t(gc)].push_back(ga); nb[size_t(gc)].push_back(gb);
    }
    // Keep the exported normal's side (a face wound the wrong way must not flip a whole group).
    std::vector<vec3> orig(size_t(ng), vec3(0, 0, 0));
    for (size_t i = 0; i < v.size(); ++i) orig[size_t(g[i])] = orig[size_t(g[i])] + vec3(v[i].nx, v[i].ny, v[i].nz);
    for (int k = 0; k < ng; ++k) {
        float l = length(n[size_t(k)]);
        n[size_t(k)] = l > 1e-12f ? n[size_t(k)] * (1.f / l) : normalize(orig[size_t(k)] + vec3(0, 1e-6f, 0));
        if (dot(n[size_t(k)], orig[size_t(k)]) < 0) n[size_t(k)] = n[size_t(k)] * -1.f;
    }
    for (int it = 0; it < iters; ++it) {
        std::vector<vec3> m(n);
        for (int k = 0; k < ng; ++k) {
            vec3 acc = n[size_t(k)] * 2.f;
            for (int j : nb[size_t(k)]) acc = acc + n[size_t(j)] * 0.5f;   // each neighbour is listed once per shared face
            const float l = length(acc);
            if (l > 1e-12f) m[size_t(k)] = acc * (1.f / l);
        }
        n.swap(m);
    }
    for (size_t i = 0; i < v.size(); ++i) { const vec3& q = n[size_t(g[i])]; v[i].nx = q.x; v[i].ny = q.y; v[i].nz = q.z; }
}

// Toon experiment: clean a creature texture without touching it by hand. mode 1: a bilateral filter twice (the
// speckle of the scan, the baked grain and the ETC blocks go; edges between colours stay); mode 2: a Kuwahara filter
// after it (flat painted patches). rgba is sRGB, w x h.
static void toonCleanTexture(std::vector<uint8_t>& rgba, int w, int h, int mode) {
    std::vector<float> lin(size_t(w) * h * 3), out(lin.size());
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (int c = 0; c < 3; ++c) lin[i * 3 + c] = rgba[i * 4 + c] / 255.f;   // filtered in sRGB terms: as the eye sees steps
    const float sc = float(w) / 1024.f;
    auto bilateral = [&](int r, float ss, float sr) {
        std::vector<float> wsp(size_t(2 * r + 1) * (2 * r + 1));
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) wsp[size_t(dy + r) * (2 * r + 1) + (dx + r)] = std::exp(-(dx * dx + dy * dy) / (2 * ss * ss));
        const float ir = 1.f / (2 * sr * sr);
        auto rows = [&](int ya, int yb) {
        for (int y = ya; y < yb; ++y)
            for (int x = 0; x < w; ++x) {
                const float* c0 = &lin[(size_t(y) * w + x) * 3];
                float acc[3] = {0, 0, 0}, wt = 0;
                for (int dy = -r; dy <= r; ++dy) {
                    const int yy = std::min(std::max(y + dy, 0), h - 1);
                    for (int dx = -r; dx <= r; ++dx) {
                        const int xx = std::min(std::max(x + dx, 0), w - 1);
                        const float* c1 = &lin[(size_t(yy) * w + xx) * 3];
                        const float d0 = c1[0] - c0[0], d1 = c1[1] - c0[1], d2 = c1[2] - c0[2];
                        const float k = wsp[size_t(dy + r) * (2 * r + 1) + (dx + r)] * std::exp(-(d0 * d0 + d1 * d1 + d2 * d2) * ir);
                        acc[0] += c1[0] * k; acc[1] += c1[1] * k; acc[2] += c1[2] * k; wt += k;
                    }
                }
                float* o = &out[(size_t(y) * w + x) * 3];
                o[0] = acc[0] / wt; o[1] = acc[1] / wt; o[2] = acc[2] / wt;
            }
        };
        std::vector<std::thread> th;   // 8 at most: the PC is shared (docs: keep the machine clean)
        const int nt = 8;
        for (int t = 0; t < nt; ++t) th.emplace_back(rows, h * t / nt, h * (t + 1) / nt);
        for (std::thread& t : th) t.join();
        lin.swap(out);
    };
    const int r = std::max(2, int(std::lround(5 * sc)));
    bilateral(r, 2.5f * sc, 0.10f);
    bilateral(r, 2.5f * sc, 0.08f);
    if (mode >= 2) {
        // Kuwahara: each pixel takes the mean of whichever of its four corner windows varies least.
        const int k = std::max(2, int(std::lround(4 * sc)));
        std::vector<double> S((size_t(w) + 1) * (h + 1) * 3, 0.0), Q(S.size(), 0.0);
        auto at = [&](std::vector<double>& A, int x, int y, int c) -> double& { return A[(size_t(y) * (w + 1) + x) * 3 + c]; };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 3; ++c) {
                    const double v = lin[(size_t(y) * w + x) * 3 + c];
                    at(S, x + 1, y + 1, c) = v + at(S, x, y + 1, c) + at(S, x + 1, y, c) - at(S, x, y, c);
                    at(Q, x + 1, y + 1, c) = v * v + at(Q, x, y + 1, c) + at(Q, x + 1, y, c) - at(Q, x, y, c);
                }
        auto box = [&](std::vector<double>& A, int x0, int y0, int x1, int y1, int c) {   // inclusive pixel box
            return at(A, x1 + 1, y1 + 1, c) - at(A, x0, y1 + 1, c) - at(A, x1 + 1, y0, c) + at(A, x0, y0, c);
        };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                double best = 1e30, m[3] = {0, 0, 0};
                const int qx[4][2] = {{x - k, x}, {x, x + k}, {x - k, x}, {x, x + k}}, qy[4][2] = {{y - k, y}, {y - k, y}, {y, y + k}, {y, y + k}};
                for (int q = 0; q < 4; ++q) {
                    const int x0 = std::max(qx[q][0], 0), x1 = std::min(qx[q][1], w - 1), y0 = std::max(qy[q][0], 0), y1 = std::min(qy[q][1], h - 1);
                    const double n = double(x1 - x0 + 1) * (y1 - y0 + 1);
                    double var = 0, mm[3];
                    for (int c = 0; c < 3; ++c) {
                        const double su = box(S, x0, y0, x1, y1, c), sq = box(Q, x0, y0, x1, y1, c);
                        mm[c] = su / n;
                        var += sq / n - mm[c] * mm[c];
                    }
                    if (var < best) { best = var; m[0] = mm[0]; m[1] = mm[1]; m[2] = mm[2]; }
                }
                float* o = &out[(size_t(y) * w + x) * 3];
                o[0] = float(m[0]); o[1] = float(m[1]); o[2] = float(m[2]);
            }
        lin.swap(out);
    }
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = uint8_t(clampf(lin[i * 3 + c] * 255.f + 0.5f, 0.f, 255.f));
}

static void toonDumpPPM(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (size_t i = 0; i < size_t(w) * h; ++i) std::fwrite(&rgba[i * 4], 1, 3, f);
        std::fclose(f);
    }
}

void Renderer::uploadSkin(SkinGpu& s, const CreatureAsset& a) {
    s.src = &a;
    s.rig = plantRigOf(a);
    s.bmin = vec3(1e9f, 1e9f, 1e9f); s.bmax = vec3(-1e9f, -1e9f, -1e9f);
    for (const SkinVertex& v : a.verts) {
        s.bmin = {std::min(s.bmin.x, v.px), std::min(s.bmin.y, v.py), std::min(s.bmin.z, v.pz)};
        s.bmax = {std::max(s.bmax.x, v.px), std::max(s.bmax.y, v.py), std::max(s.bmax.z, v.pz)};
    }
    if (!skin_.id) return;
    // The instance stream (shared by every LOD) and the palette texture: one row a creature, three texels a bone, and
    // after them one texel a bone for a tint (read only for a plant split into parts: plant_rig.h).
    if (!skinInstVbo_) glGenBuffers(1, &skinInstVbo_);
    if (!palTex_) {
        palW_ = kMaxCreatureBones * 4;
        glGenTextures(1, &palTex_);
        glBindTexture(GL_TEXTURE_2D, palTex_);
        glTexStorage2D(GL_TEXTURE_2D, 1, 0x8814 /* GL_RGBA32F */, palW_, kSkinMax);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    s.lods = 0;
    for (int l = 0; l < kSkinLods; ++l) {
        const std::vector<SkinVertex>* verts = l == 0 ? &a.verts : (l - 1 < int(a.lods.size()) ? &a.lods[size_t(l - 1)].verts : nullptr);
        const std::vector<uint16_t>* idx = l == 0 ? &a.idx : (l - 1 < int(a.lods.size()) ? &a.lods[size_t(l - 1)].idx : nullptr);
        if (!verts || verts->empty()) break;
        int many = 0;
        std::vector<SkinVertex> two;
        if (l == 2) { two = lod2Verts(a, skinTwoWeights != 0, &many); verts = &two; }
        std::vector<SkinVertex> smooth;
        if (toonNormals) {
            smooth = *verts;
            toonSmoothNormals(smooth, *idx, 3);
            verts = &smooth;
        }
        SkinLod& g = s.lod[l];
        g.glassCount = 0;
        if (a.inToolGripSpace()) {
            // Exported glass triangles follow the opaque ones and use the second UV tile.
            for (auto at = idx->rbegin(); at != idx->rend() && (*verts)[*at].u >= 1.f; ++at) ++g.glassCount;
        }
        glGenVertexArrays(1, &g.vao);
        glBindVertexArray(g.vao);
        glGenBuffers(1, &g.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glBufferData(GL_ARRAY_BUFFER, verts->size() * sizeof(SkinVertex), verts->data(), GL_STATIC_DRAW);
        glGenBuffers(1, &g.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx->size() * sizeof(uint16_t), idx->data(), GL_STATIC_DRAW);
        const GLsizei st = sizeof(SkinVertex);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, st, (void*)12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, st, (void*)24);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_FALSE, st, (void*)32);   // joint indices
        glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (void*)36);    // weights
        glBindBuffer(GL_ARRAY_BUFFER, skinInstVbo_);
        glEnableVertexAttribArray(5); glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, 16, (void*)0);            // per creature
        glVertexAttribDivisor(5, 1);
        glBindVertexArray(0);
        g.count = GLsizei(idx->size());
        s.lods = l + 1;
        LOGI("Creature: LOD %d uploaded: %zu verts, %d tris%s", l, verts->size(), int(g.count / 3),
             l == 2 ? (many ? (skinTwoWeights ? " (two weights)" : " (four weights)") : " (two weights or fewer already)") : "");
        if (l == 2 && many) LOGI("Creature: LOD 2: %d of %zu vertices had more than two weights", many, verts->size());
    }
    // NUV2: one compressed mip chain with the grain already in it (art/recipe/anim/nuv_compress.py). It serves both
    // paths; the per-pixel path (skinFast 0, a comparison only) then shows the grain twice.
    if (!a.texLevels.empty() && toonTexture > 0) {
        const CreatureAsset::TexLevel& t0 = a.texLevels[0];
        std::vector<uint8_t> rgba(size_t(t0.w) * t0.h * 4);
        etc1DecodeRGBA(t0.data.data(), t0.w, t0.h, rgba.data());
        static int dumpN = 0;
        const std::string tag = std::to_string(dumpN++) + "_" + std::to_string(a.verts.size());
        if (!toonDump.empty()) toonDumpPPM(toonDump + "/tex_" + tag + "_before.ppm", rgba, t0.w, t0.h);
        const double tc = nowSeconds();
        toonCleanTexture(rgba, t0.w, t0.h, toonTexture);
        LOGI("Creature: toon texture %dx%d cleaned (mode %d) in %.0f ms", t0.w, t0.h, toonTexture, (nowSeconds() - tc) * 1000.0);
        if (!toonDump.empty()) toonDumpPPM(toonDump + "/tex_" + tag + "_after.ppm", rgba, t0.w, t0.h);
        glGenTextures(1, &s.tex);
        glBindTexture(GL_TEXTURE_2D, s.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, t0.w, t0.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        s.texPlain = s.tex;
        return;
    }
    if (!a.texLevels.empty()) {
        glGenTextures(1, &s.tex);
        glBindTexture(GL_TEXTURE_2D, s.tex);
        const int nl = int(a.texLevels.size());
        bool compressed = etc2Ok_;
        while (glGetError() != GL_NO_ERROR) {}
        for (int l = 0; l < nl && compressed; ++l) {
            const CreatureAsset::TexLevel& t = a.texLevels[size_t(l)];
            glCompressedTexImage2D(GL_TEXTURE_2D, l, GL_COMPRESSED_SRGB8_ETC2, t.w, t.h, 0, GLsizei(t.data.size()), t.data.data());
            if (glGetError() != GL_NO_ERROR) compressed = false;
        }
        if (!compressed) {                                      // a desktop GL without ETC2: unpack on the CPU
            if (etc2Ok_) { etc2Ok_ = false; LOGI("Creature: no ETC2 in this GL, unpacking creature textures on the CPU"); }
            std::vector<uint8_t> rgba;
            for (int l = 0; l < nl; ++l) {
                const CreatureAsset::TexLevel& t = a.texLevels[size_t(l)];
                rgba.resize(size_t(t.w) * t.h * 4);
                etc1DecodeRGBA(t.data.data(), t.w, t.h, rgba.data());
                glTexImage2D(GL_TEXTURE_2D, l, GL_SRGB8_ALPHA8, t.w, t.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            }
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, nl - 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        s.texPlain = s.tex;
        return;
    }
    // NUV1: the texture, twice: as exported, and with the clay grain baked in (two sizes of soft speckle, the same
    // strength the per-pixel noise had). sRGB with alpha (renderable, so mipmaps can be generated on GLES 3.0).
    std::vector<uint8_t> rgba(size_t(a.texW) * a.texH * 4);
    auto vnoise = [](float x, float y) {
        int i = int(std::floor(x)), j = int(std::floor(y));
        float fx = x - i, fy = y - j;
        fx = fx * fx * (3.f - 2.f * fx); fy = fy * fy * (3.f - 2.f * fy);
        float a0 = hash2(i, j), a1 = hash2(i + 1, j), b0 = hash2(i, j + 1), b1 = hash2(i + 1, j + 1);
        return (a0 + (a1 - a0) * fx) + ((b0 + (b1 - b0) * fx) - (a0 + (a1 - a0) * fx)) * fy;
    };
    const float texScale = float(a.texW) / 512.f, clay = 0.85f;
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < a.texH; ++y)
            for (int x = 0; x < a.texW; ++x) {
                size_t i = size_t(y) * a.texW + x;
                float k = 1.f;
                if (pass == 1) {
                    float grain = 0.5f * vnoise(x / (5.5f * texScale), y / (5.5f * texScale)) + 0.5f * vnoise(x / (2.2f * texScale) + 31.f, y / (2.2f * texScale) + 17.f);
                    k = std::pow(1.f - clay + clay * (0.91f + 0.18f * grain), 1.f / 2.2f);   // the texture is sRGB-encoded
                }
                for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = uint8_t(clampf(a.texRGB[i * 3 + c] * k, 0.f, 255.f) + 0.5f);
                rgba[i * 4 + 3] = 255;
            }
        GLuint& tex = pass == 0 ? s.texPlain : s.tex;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, a.texW, a.texH, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

// Each kind stands as tall as its species table says (Pottle about 4.5 cm); the export is 1 unit tall with its foot at
// minY, facing +Z (a visitor's forward).
mat4 Renderer::creatureMatrix(const Visitor& v, const CreatureAsset& a) const {
    float s = speciesDef(v.sp).height * v.size / std::max(a.height, 1e-3f);
    if (v.fresh >= 0 && v.fresh < 0.9f) s *= 1.f + 0.16f * std::sin(kPi * v.fresh / 0.9f);   // the pop as it finishes blooming
    return simToWorld_ * mat4::translation(v.p) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, v.yaw)}, {s, s, s}) *
           mat4::translation({0, -a.minY, 0});
}

namespace {
// A view's four side planes, normalised: a point is in view when it is on the inner side of all four (together they
// also keep out everything behind the eye, so near and far are not needed for a garden on a table).
struct Frustum { vec4 p[4]; };
Frustum frustumOf(const mat4& vp) {
    Frustum f;
    const vec4 r0(vp.m[0], vp.m[4], vp.m[8], vp.m[12]), r1(vp.m[1], vp.m[5], vp.m[9], vp.m[13]), r3(vp.m[3], vp.m[7], vp.m[11], vp.m[15]);
    for (int k = 0; k < 4; ++k) {
        const vec4& a = k < 2 ? r0 : r1;
        const float sg = (k & 1) ? -1.f : 1.f;
        const vec4 q(r3.x + sg * a.x, r3.y + sg * a.y, r3.z + sg * a.z, r3.w + sg * a.w);
        const float l = std::max(std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z), 1e-9f);
        f.p[k] = vec4(q.x / l, q.y / l, q.z / l, q.w / l);
    }
    return f;
}
// Out when the centre is further than the radius outside any one plane (a little generous at the corners).
bool sphereIn(const Frustum& f, const vec3& c, float r) {
    for (const vec4& p : f.p)
        if (p.x * c.x + p.y * c.y + p.z * c.z + p.w < -r) return false;
    return true;
}
// A model-space palette (one matrix a bone) as 3x4 rows, 12 floats a bone.
void paletteRows(const AnimState& s, const CreatureAsset& a, float* out) {
    mat4 pal[kMaxCreatureBones];
    animPalette(s, a, pal);
    for (size_t b = 0; b < a.bones.size(); ++b)
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col) out[b * 12 + row * 4 + col] = pal[b].m[col * 4 + row];
}
// rows = M * P for every bone (P: 3x4 rows with 0 0 0 1 understood below), in the palette texture's layout.
void composeRows(const mat4& M, const float* P, int nb, float* rows) {
    for (int b = 0; b < nb; ++b) {
        const float* p = P + b * 12;
        float* o = rows + b * 12;
        for (int r = 0; r < 3; ++r) {
            const float m0 = M.m[r], m1 = M.m[4 + r], m2 = M.m[8 + r], m3 = M.m[12 + r];
            o[r * 4 + 0] = m0 * p[0] + m1 * p[4] + m2 * p[8];
            o[r * 4 + 1] = m0 * p[1] + m1 * p[5] + m2 * p[9];
            o[r * 4 + 2] = m0 * p[2] + m1 * p[6] + m2 * p[10];
            o[r * 4 + 3] = m0 * p[3] + m1 * p[7] + m2 * p[11] + m3;
        }
    }
}
}  // namespace

// One creature's palette rows this frame. Near ones (and everything with skinAnimRate 0) are posed from their clips
// every frame. Further ones are posed from their clips only at a key, every 2nd (LOD 1) or 3rd (LOD 2) frame: the pose
// worked out is the one due at the next key (the state run ahead), and the frames in between blend from the pose shown
// at the last key towards it, so the motion keeps time with the clips. A change of clip, a blink or a new creature in
// the slot is posed exactly at once and starts a new key (a few extra poses a second across a crowd).
void Renderer::poseItem(const SkinItem& it, float* rows, float dt) {
    const CreatureAsset& a = *skinGpu_[size_t(it.sp)].src;
    if (it.plant && skinGpu_[size_t(it.sp)].rig.ok) {   // a living plant: its bones from what it is doing, and a tint a bone
        mat4 pal[kMaxCreatureBones];
        plantPose(a, skinGpu_[size_t(it.sp)].rig, *it.plant, pal, rows + kMaxCreatureBones * 12);
        const int nb = int(a.bones.size());
        for (int b = 0; b < nb; ++b) {
            const mat4 M = it.M * pal[b];
            float* r = rows + b * 12;
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 4; ++col) r[row * 4 + col] = M.m[col * 4 + row];
        }
        return;
    }
    if (!it.anim) {   // the world kit: one bone at rest
        static const AnimState rest;
        animPaletteRows(rest, a, it.M, rows);
        return;
    }
    const AnimState& s = *it.anim;
    const int N = skinAnimRate ? (it.lod >= 2 ? 3 : it.lod == 1 ? 2 : 1) : 1;
    PoseCache* C = nullptr;
    if (it.cacheKind >= 0 && it.slot >= 0) {
        std::vector<PoseCache>& v = poseCache_[it.cacheKind];
        if (size_t(it.slot) >= v.size()) v.resize(size_t(it.slot) + 1);
        C = &v[size_t(it.slot)];
    }
    if (N == 1 || !C) {
        ++statSkinPoses;
        animPaletteRows(s, a, it.M, rows);
        if (C) C->seen = 0;   // if it moves out to a lower rate, it starts afresh
        return;
    }
    const int nb = int(a.bones.size());
    const uint32_t F = skinFrame_;
    const vec3 moved = it.pos - C->pos;
    const bool same = C->seen != 0 && C->seen + 1 == F && C->sp == it.sp && dot(moved, moved) < 0.02f * 0.02f;
    C->seen = F; C->sp = it.sp; C->pos = it.pos;
    float* P0 = C->pal[0];
    float* P1 = C->pal[1];
    auto ahead = [&](int frames) {
        AnimState p = s;
        animAdvance(p, a, dt * float(frames), -1);   // no new blink in the look ahead; one that starts re-keys
        paletteRows(p, a, P1);
        ++statSkinPoses;
        C->key = F; C->n = frames;
        C->clip = s.clip; C->prev = s.prev; C->lidClip = s.lidClip; C->lidHold = s.lidHold; C->loop = s.loop; C->t = s.t;
    };
    const bool steady = same && s.clip == C->clip && s.prev == C->prev && s.lidClip == C->lidClip && s.lidHold == C->lidHold &&
                        s.loop == C->loop && s.t >= C->t;
    if (!steady) {
        // New to the slot, or its clips changed: its exact pose now, and the next key a little ahead (for a newcomer
        // staggered, so a crowd that came all at once does not key on the same frames).
        paletteRows(s, a, P0);
        ++statSkinPoses;
        ahead(same ? N : std::max(1, N - it.slot % N));
    } else {
        const int j = int(F - C->key);
        if (j < C->n) {
            float blend[kMaxCreatureBones * 12];
            const float k = float(j) / float(C->n);
            for (int q = 0; q < nb * 12; ++q) blend[q] = P0[q] + (P1[q] - P0[q]) * k;
            composeRows(it.M, blend, nb, rows);
            return;
        }
        // A key: the pose due now was worked out at the last one.
        std::memcpy(P0, P1, sizeof(float) * size_t(nb) * 12);
        ahead(N);
    }
    composeRows(it.M, P0, nb, rows);
}

void Renderer::buildSkinFrame(const Game& g, const FrameViews& fv) {
    statSkinMsLast = statSkinMs; statSkinDrawsLast = statSkinDraws; statSkinTrisLast = statSkinTris;
    statSkinEyeTrisLast = statSkinEyeTris; statSkinShadowTrisLast = statSkinShadowTris;
    statSkinMs = 0; statSkinDraws = 0; statSkinTris = 0; statSkinEyeTris = 0; statSkinShadowTris = 0;
    statSkinPoses = 0; statSkinRows = 0; statSkinCulled = 0; statSkinBlobs = 0; statSkinDemoted = 0; statSkinPoseMs = 0;
    for (int l = 0; l < kSkinLods; ++l) statSkinLod[l] = 0;
    const size_t nbk = skinGpu_.size() * kSkinLods;
    skinSolid_.assign(nbk, {}); skinSpirit_.assign(nbk, {}); skinShadow_.assign(nbk, {});
    blobInst_.clear();
    if (!palTex_ || skinGpu_.empty()) return;
    const double t0 = nowSeconds();
    ++skinFrame_;
    const float dt = skinLastTime_ < 0 ? 1.f / 72 : clampf(g.time - skinLastTime_, 0.f, 0.1f);
    skinLastTime_ = g.time;
    const vec3 eye = (fv.camPos[0] + fv.camPos[1]) * 0.5f;
    const Frustum view[2] = {frustumOf(fv.viewProj[0]), frustumOf(fv.viewProj[1])};
    // Towards the sun, as prepare() lights the scene: a shadow falls from its caster away from it.
    const vec3 sun = g.tablePose.q.rotate(skyAt(g.timeOfDay, g.weather.overcast).sunDir);
    const bool shadows = opt_.shadowSize > 0;
    std::vector<SkinItem>& items = skinItems_;
    items.clear();
    // Everything skinned goes through here: its LOD by distance over size, whether it is in either eye's view, and
    // whether its shadow can fall in view. Something neither in view nor shadowing the view is left out (not posed).
    auto add = [&](int sp, const mat4& M, const AnimState* anim, int cacheKind, int slot, const vec3& pos, float spirit, float grey,
                   float d, int maxLod, const PlantLife* plant = nullptr) {
        if (int(items.size()) >= kSkinMax) return;
        const SkinGpu& sg = skinGpu_[size_t(sp)];
        SkinItem it;
        it.sp = sp; it.M = M; it.anim = anim; it.plant = plant; it.cacheKind = cacheKind; it.slot = slot; it.pos = pos;
        it.spirit = spirit; it.grey = grey; it.dist = d;
        it.lod = std::min(skinLod >= 0 ? skinLod : std::min(d < skinLodNear ? 0 : d < skinLodFar ? 1 : 2, maxLod), sg.lods - 1);
        if (skinCull) {
            // The model's box as a sphere, a fifth larger for limbs that swing out.
            const vec3 c = M.transformPoint((sg.bmin + sg.bmax) * 0.5f);
            const float r = 0.6f * length(sg.bmax - sg.bmin) * length(vec3(M.m[0], M.m[1], M.m[2]));
            it.eye = sphereIn(view[0], c, r) || sphereIn(view[1], c, r);
            // Its shadow runs away from the sun until it meets the ground: long when the sun is low.
            const float len = std::min(2.f * r / std::max(sun.y, 0.25f), 8.f * r);
            const vec3 sc = c - sun * (0.5f * len);
            it.shadow = shadows && (it.eye || sphereIn(view[0], sc, r + 0.5f * len) || sphereIn(view[1], sc, r + 0.5f * len));
            if (!it.eye && cacheKind >= 0) ++statSkinCulled;
            if (!it.eye && !it.shadow) return;
        }
        // Far creatures cast a blob, not their body.
        it.blob = cacheKind >= 0 && skinBlobFrom > 0 && d >= skinBlobFrom;
        items.push_back(it);
    };
    for (size_t i = 0; i < g.visitors.list.size(); ++i) {
        const Visitor& v = g.visitors.list[i];
        if (v.sp >= skinGpu_.size() || !skinGpu_[v.sp].lods || !skinGpu_[v.sp].src) continue;
        const CreatureAsset& a = *skinGpu_[v.sp].src;
        const mat4 M = creatureMatrix(v, a);
        // Detail by how big it is to the eye: distance over its size (Pottle's 4.5 cm is the reference).
        const float sz = std::max(v.size * speciesDef(v.sp).height / 0.045f, 0.5f);
        const float d = length(vec3(M.m[12], M.m[13], M.m[14]) - eye) / sz;
        add(int(v.sp), M, &v.anim, 0, int(i), v.p, v.spirit, v.grey, d, 2);
    }
    // Scuttlebugs, from the crab's model, shrinking into their burrows as they go down.
    const Species crab = speciesByKey("crab");
    if (crab < skinGpu_.size() && skinGpu_[crab].lods && skinGpu_[crab].src && g.critterAnim.size() == g.creatures.list.size())
        for (size_t i = 0; i < g.creatures.list.size(); ++i) {
            const Critter& k = g.creatures.list[i];
            if (k.peek < 0.15f) continue;
            const CreatureAsset& a = *skinGpu_[crab].src;
            const float sc = speciesDef(crab).height * (0.55f + 0.45f * k.peek) / std::max(a.height, 1e-3f);
            const mat4 M = simToWorld_ * mat4::translation(k.p) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, k.yaw)}, {sc, sc, sc}) *
                           mat4::translation({0, -a.minY, 0});
            const float d = length(vec3(M.m[12], M.m[13], M.m[14]) - eye) / 0.8f;
            add(int(crab), M, &g.critterAnim[i], 1, int(i), k.p, 0.f, 0.f, d, 2);
        }
    // The world kit: props, planted trees and moonflowers, and the tray's turning models. One bone each, posed at rest.
    {
        const size_t nsp = g.speciesAssets.size();
        const bool night = g.nightAmount() > 0.5f;
        auto kit = [&](int m, const mat4& base, float h, float grey = 0.f, const PlantLife* life = nullptr) {
            const size_t sp = nsp + size_t(m);
            if (m < 0 || sp >= skinGpu_.size() || !skinGpu_[sp].lods || !skinGpu_[sp].src || h <= 0) return;
            const CreatureAsset& a = *skinGpu_[sp].src;
            const float sc = h / std::max(a.height, 1e-4f);
            const mat4 M = base * mat4::scaling({sc, sc, sc}) * mat4::translation({0, -a.minY, 0});
            const float d = length(vec3(M.m[12], M.m[13], M.m[14]) - eye) / std::max(h / 0.045f, 0.4f);
            add(int(sp), M, nullptr, -1, -1, vec3(M.m[12], M.m[13], M.m[14]), 0.f, grey, d, 2, life);
        };
        for (const Prop& p : g.world.props) {
            const int m = propModel(p);
            if (m < 0) continue;
            if (isMess(p.variant) && p.kind == Prop::Stone) continue;   // (drawn as faceted rock in drawProps)
            if (isMess(p.variant)) kit(m, propMatrix(g, p), worldModelHeight(m) * messScale(p), 2.5f);   // weathered wood
            else kit(m, propMatrix(g, p), worldModelHeight(m));
        }
        if (propPreview_) {
            const int m = propModel(*propPreview_);
            if (m >= 0) kit(m, propMatrix(g, *propPreview_), worldModelHeight(m));
        }
        for (const Game::FilmModel& fm : g.filmModels)   // (film.cpp: models stood up for review)
            kit(fm.model, simToWorld_ * mat4::translation({fm.x, g.sim.sandAt(fm.x, fm.z), fm.z}) *
                              mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, fm.yaw)}), fm.h * fm.vis, 0.f, fm.script > 0 ? &fm.life : nullptr);
        // Mess let go off the plot shrinks away where it was dropped.
        for (const Game::Poof& pf : g.poofs) {
            if (pf.model < 0 || pf.t > 0.25f) continue;
            const float k = 1.f - pf.t / 0.25f;
            kit(pf.model, simToWorld_ * mat4::translation(pf.at - vec3(0, 0.008f * (1.f - k), 0)) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, pf.yaw) * quat::axisAngle({1, 0, 0}, 0.21f * (1.f - k))}),
                worldModelHeight(pf.model) * pf.scale * (0.35f + 0.65f * k), pf.grey);
        }
        for (const Decor& d : g.world.decor) {
            if (d.state == 2) continue;
            float h = 0;
            const int m = decorModel(d, night, h);
            if (m < 0) continue;
            const float y = d.kind == uint8_t(DecorKind::Lotus) ? g.sim.sandAt(d.x, d.z) + g.sim.waterAt(d.x, d.z) - 0.002f : g.world.decorBaseY(g.sim, d);
            // A sick plant droops (leans over, a little lower), so a wilted bed reads at a glance.
            const quat droop = d.health == 1 ? quat::axisAngle({1, 0, 0}, 0.42f) : quat();
            kit(m, simToWorld_ * mat4::translation({d.x, y, d.z}) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, d.yaw) * droop}),
                h * d.fade * (d.health == 1 ? 0.85f : 1.f), d.health == 1 ? 0.6f : 0.f);
        }
        // The Lantern House on the bench, and whoever sleeps on its shelves (a little smaller, facing out).
        if (!opt_.desktopPointer && g.layout == Layout::Garden && g.basketOpen && g.phase == Phase::Playing) {
            const int lh = int(WorldModel::LanternHouse);
            const Pose hp = g.lanternHousePose();
            kit(lh, mat4::translation(hp.p) * mat4::fromPose({vec3(0, 0, 0), hp.q}), worldModelHeight(lh));
            for (size_t r = 0; r < g.visitors.resting.size() && r < size_t(CritterCtx::kHouseSlots); ++r) {
                const Visitor& v = g.visitors.resting[r];
                if (v.sp >= nsp || !skinGpu_[v.sp].lods || !skinGpu_[v.sp].src) continue;
                const CreatureAsset& a = *skinGpu_[v.sp].src;
                const float hgt = std::min(0.022f, speciesDef(v.sp).height * 0.55f);   // a shelf bay is about 3 cm high
                const float sc = hgt / std::max(a.height, 1e-3f);
                const mat4 M = mat4::translation(g.lanternHouseSlot(int(r))) * mat4::fromPose({vec3(0, 0, 0), hp.q}) * mat4::scaling({sc, sc, sc}) *
                               mat4::translation({0, -a.minY, 0});
                const vec3 at(M.m[12], M.m[13], M.m[14]);
                add(int(v.sp), M, &v.anim, 2, int(r), at, 0.f, 0.f, length(at - eye) / 0.6f, 1);
            }
        }
        // Figures (game_kit.cpp): a Nuvlet's face on the guide card, a wish card or an arrival seal; at rest.
        for (const Game::Figure& fg : g.figures) {
            if (opt_.desktopPointer && fg.levelCard) continue;
            if (fg.sp >= nsp || !skinGpu_[fg.sp].lods || !skinGpu_[fg.sp].src || fg.height < 0.002f) continue;
            const CreatureAsset& a = *skinGpu_[fg.sp].src;
            const float sc = fg.height / std::max(a.height, 1e-3f);
            const mat4 M = mat4::translation(fg.pose.p) * mat4::fromPose({vec3(0, 0, 0), fg.pose.q}) * mat4::scaling({sc, sc, sc}) * mat4::translation({0, -a.minY, 0});
            const vec3 at(M.m[12], M.m[13], M.m[14]);
            add(int(fg.sp), M, nullptr, -1, -1, at, 0.f, 0.f, length(at - eye) / 0.6f, 1);
        }
        // Kuro's body (Game::KuroBody, game_kuro_body.cpp): posed exactly every frame, never cached or turned down to
        // a lower detail by the budget (he is seen close, and there is one of him).
        if (!visiting() && g.kuroModelShown()) {
            const size_t ks = nsp + g.worldAssets.size();
            if (ks < skinGpu_.size() && skinGpu_[ks].lods && skinGpu_[ks].src) {
                const mat4 M = g.kuroMatrix();
                const vec3 at(M.m[12], M.m[13], M.m[14]);
                add(int(ks), M, &g.kuroBody.anim, -1, -1, at, 0.f, 0.f, length(at - eye) / std::max(g.kuroBody.scale / 0.045f, 0.4f), 1);
            }
        }
        // The basket at the corner (game_kit.cpp): the woven nest model, made basket-sized.
        if (g.phase == Phase::Playing) {
            const Pose bw = g.basketWorld();
            (void)bw;   // (the basket is a code mesh now: drawProps)
        }
        // The tools: each model turned into its tool's frame (long tools lie along -Z with the head forward; the bucket is
        // modelled open end down like the code mesh), scaled so its longest side matches the code tool's, centred on it.
        for (const Tool& t : g.tools) {
            const int m = toolModelIndex(t.kind);
            if (visiting() || !toolVisible(t) || m < 0 || !toolModelDrawn(g, t) || t.appear <= 0.01f) continue;
            const size_t sp = nsp + size_t(m);
            const CreatureAsset& a = *skinGpu_[sp].src;
            if (a.inToolGripSpace()) {
                // Blender exported these at their working size, relative to the player's grip.
                const mat4 M = toolMatrix(t);
                const AnimState* pose = nullptr;
                if (t.kind == Tool::Bottle) {
                    bottleSqueeze_.clip = a.clip("Squeeze");
                    bottleSqueeze_.loop = false;
                    bottleSqueeze_.t = saturate(t.trigger) * a.duration(bottleSqueeze_.clip);
                    pose = &bottleSqueeze_;
                }
                add(int(sp), M, pose, -1, -1, t.pose.p, 0.f, 0.f, length(t.pose.p - eye), 0);
                continue;
            }
            ToolFit& tf = toolFit_[t.kind & 7];
            if (tf.src != &a) {   // the model's box in the tool frame, worked out once
                if (t.kind == Tool::Bucket) tf.R = quat::axisAngle({1, 0, 0}, kPi);
                else if (t.kind == Tool::Seeds || t.kind == Tool::Sack) tf.R = quat();
                else tf.R = quat::axisAngle({0, 1, 0}, -kPi * 0.5f);
                vec3 mn(1e9f, 1e9f, 1e9f), mx(-1e9f, -1e9f, -1e9f);
                for (const SkinVertex& v : a.verts) {
                    const vec3 p = tf.R.rotate(vec3(v.px, v.py, v.pz));
                    mn = {std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z)};
                    mx = {std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z)};
                }
                tf.ce = (mn + mx) * 0.5f; tf.ext = mx - mn; tf.src = &a;
            }
            const quat R = tf.R;
            const vec3 ce = tf.ce, ext = tf.ext;
            vec3 cmn = toolBoxMin_[t.kind], cmx = toolBoxMax_[t.kind];
            // The code bottle carries a tall marker above its cap; the model fills the bottle itself: from the base of the
            // body (14.5 cm below the grip) to the top of the sprayer, nozzle forward.
            if (t.kind == Tool::Bottle) { cmn = {-0.05f, -0.145f, -0.075f}; cmx = {0.05f, 0.03f, 0.035f}; }
            const vec3 cc = (cmn + cmx) * 0.5f, cext = cmx - cmn;
            const float s = t.kind == Tool::Bottle ? cext.y / std::max(1e-5f, ext.y)
                          : std::max(cext.x, std::max(cext.y, cext.z)) / std::max(1e-5f, std::max(ext.x, std::max(ext.y, ext.z)));
            static bool told[8] = {};
            if (!told[t.kind]) {
                told[t.kind] = true;
                LOGI("Tool %d model: code box %.3f %.3f %.3f, model box %.3f %.3f %.3f, scale %.4f", t.kind, cext.x, cext.y, cext.z, ext.x, ext.y, ext.z, s);
            }
            const mat4 M = toolMatrix(t) * mat4::translation(cc) * mat4::scaling({s, s, s}) * mat4::fromPose({vec3(0, 0, 0), R}) *
                           mat4::translation(vec3(0, 0, 0) - R.conj().rotate(ce));
            // Held close to the eye: the same distance rule as the world models, by the tool's size.
            const vec3 at(M.m[12], M.m[13], M.m[14]);
            add(int(sp), M, nullptr, -1, -1, at, 0.f, 0.f, length(at - eye) / std::max(std::max(cext.x, std::max(cext.y, cext.z)) / 0.045f, 0.4f), 2);
        }
        if (!opt_.desktopPointer) {
            for (const Game::TrayProp& tp : g.propTray) {
                Prop probe{tp.kind};
                const int m = propModel(probe);
                if (m < 0) continue;
                const float h = clampf(worldModelHeight(m) * 0.75f, 0.024f, 0.058f);
                kit(m, mat4::translation(tp.p) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, tp.yaw)}), h);
            }
        }
    }
    const int n = int(items.size());
    if (n == 0) return;
    // The triangle budget: while the creatures in view come to more than it, they go down one LOD each, furthest first.
    // The nearest few, the ones being looked at, keep the detail their distance gives them; past that it is a soft cap.
    if (skinTriBudget > 0 && skinLod < 0) {
        constexpr int kKeepNearest = 8;
        auto tris = [&](const SkinItem& it) { return long(skinGpu_[size_t(it.sp)].lod[it.lod].count / 3); };
        int far[kSkinMax], nf = 0;
        long total = 0;
        for (int k = 0; k < n; ++k)
            if (items[size_t(k)].eye && items[size_t(k)].cacheKind >= 0) { total += tris(items[size_t(k)]); far[nf++] = k; }
        const long budget = long(skinTriBudget) * 1000;
        if (total > budget) {
            std::sort(far, far + nf, [&](int x, int y) { return items[size_t(x)].dist > items[size_t(y)].dist; });
            for (int q = 0; q < nf - kKeepNearest && total > budget; ++q) {
                SkinItem& it = items[size_t(far[q])];
                if (it.lod + 1 >= skinGpu_[size_t(it.sp)].lods) continue;
                total -= tris(it);
                ++it.lod;
                total += tris(it);
                ++statSkinDemoted;
            }
        }
    }
    // Pose everything left, one palette row each.
    palData_.resize(size_t(kSkinMax) * palW_ * 4);
    const double tp = nowSeconds();
    for (int k = 0; k < n; ++k) poseItem(items[size_t(k)], &palData_[size_t(k) * palW_ * 4], dt);
    statSkinPoseMs = float((nowSeconds() - tp) * 1000.0);
    // Blob shadows: a thin disc low on the body, as wide as its footprint and drawn out away from the sun as far as the
    // body's shadow would reach. Low and thin, it shades the ground where the shadow falls and not the creature (a blob
    // that wrapped the body would shadow the body itself). Its ground shadow is the disc seen from the sun.
    for (const SkinItem& it : items) {
        if (!it.blob || !it.shadow || it.spirit > 0.5f) continue;
        const SkinGpu& sg = skinGpu_[size_t(it.sp)];
        const float scale = length(vec3(it.M.m[0], it.M.m[1], it.M.m[2]));
        const vec3 e = (sg.bmax - sg.bmin) * (0.5f * scale);                       // half the box, in metres
        const vec3 up = normalize(vec3(it.M.m[4], it.M.m[5], it.M.m[6]));
        const vec3 foot = it.M.transformPoint(vec3((sg.bmin.x + sg.bmax.x) * 0.5f, sg.bmin.y, (sg.bmin.z + sg.bmax.z) * 0.5f));
        const float H = 2.f * e.y, r = 0.4f * (e.x + e.z);
        const float sy = std::max(dot(sun, up), 0.2f);
        vec3 away = up * dot(sun, up) - sun;                                       // along the ground, away from the sun
        const float al = length(away);
        away = al > 1e-4f ? away / al : cross(up, vec3(1, 0, 0));
        const float reach = std::min(0.75f * H * al / sy, 3.f * H);               // the upper body's shadow, rounded off
        const vec3 side = normalize(cross(up, away));
        const vec3 c = foot + up * (0.12f * H) + away * (0.5f * reach);
        const vec3 X = away * (r + 0.5f * reach), Y = up * (0.04f * H), Z = side * r;
        const float rows[12] = {X.x, Y.x, Z.x, c.x, X.y, Y.y, Z.y, c.y, X.z, Y.z, Z.z, c.z};
        blobInst_.insert(blobInst_.end(), rows, rows + 12);
        ++statSkinBlobs;
    }
    // Nearest first, so those in front hide the ones behind before they are shaded (spirits, being see-through,
    // go furthest first).
    int order[kSkinMax];
    for (int k = 0; k < n; ++k) order[k] = k;
    std::sort(order, order + n, [&](int x, int y) { return items[size_t(x)].dist < items[size_t(y)].dist; });
    // The instance stream, bucket after bucket: per species and LOD, solid, spirits, shadow casters (a shadow can do
    // with one LOD less). A counting sort: one pass to count, one to place.
    skinInst_.clear();
    skinCursor_.resize(nbk);
    auto fill = [&](std::vector<SkinBucket>& b, int kind) {
        int dest[kSkinMax];
        for (int q = 0; q < n; ++q) {
            const SkinItem& it = items[size_t(order[kind == 1 ? n - 1 - q : q])];
            const bool in = kind == 0 ? it.eye && it.spirit <= 0.02f : kind == 1 ? it.eye && it.spirit > 0.02f : it.shadow && !it.blob && it.spirit <= 0.5f;
            const int lod = kind == 2 ? std::min(it.lod + 1, skinGpu_[size_t(it.sp)].lods - 1) : it.lod;
            dest[q] = in ? it.sp * kSkinLods + lod : -1;
            if (in) ++b[size_t(dest[q])].count;
        }
        int run = int(skinInst_.size() / 4);
        for (size_t k = 0; k < nbk; ++k) {
            b[k].first = run;
            skinCursor_[k] = run;
            run += b[k].count;
            if (kind != 2) statSkinLod[k % kSkinLods] += b[k].count;
        }
        skinInst_.resize(size_t(run) * 4);
        for (int q = 0; q < n; ++q) {
            if (dest[q] < 0) continue;
            const int k = order[kind == 1 ? n - 1 - q : q];
            const SkinItem& it = items[size_t(k)];
            float* o = &skinInst_[size_t(skinCursor_[size_t(dest[q])]++) * 4];
            o[0] = float(k); o[1] = it.spirit; o[2] = it.grey; o[3] = it.plant && skinGpu_[size_t(it.sp)].rig.ok ? 1.f : 0.f;
        }
    };
    fill(skinSolid_, 0);
    fill(skinSpirit_, 1);
    fill(skinShadow_, 2);
    glActiveTexture(GL_TEXTURE0 + 11);
    glBindTexture(GL_TEXTURE_2D, palTex_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, palW_, n, GL_RGBA, GL_FLOAT, palData_.data());
    statSkinRows = n;
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_ARRAY_BUFFER, skinInstVbo_);
    glBufferData(GL_ARRAY_BUFFER, skinInst_.size() * sizeof(float), skinInst_.data(), GL_DYNAMIC_DRAW);
    if (!blobInst_.empty() && blobInstVbo_) {
        glBindBuffer(GL_ARRAY_BUFFER, blobInstVbo_);
        glBufferData(GL_ARRAY_BUFFER, blobInst_.size() * sizeof(float), blobInst_.data(), GL_DYNAMIC_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    statSkinMs += float((nowSeconds() - t0) * 1000.0);
}

void Renderer::drawSkinned(const Game& g, SkinPass drawPass) {
    const bool shadow = drawPass == SkinPass::Shadow;
    const bool spirits = drawPass == SkinPass::Spirits;
    const bool glass = drawPass == SkinPass::Glass;
    const std::vector<SkinBucket>& b = shadow ? skinShadow_ : spirits ? skinSpirit_ : skinSolid_;
    int total = 0;
    for (const SkinBucket& k : b) total += k.count;
    const Program& p = shadow ? shSkin_ : skin_;
    if (!total || !p.id || (opt_.debugSkip & 32)) return;
    const double t0 = nowSeconds();
    if (shadow) glUseProgram(p.id); else use(p);
    glActiveTexture(GL_TEXTURE0 + 11); glBindTexture(GL_TEXTURE_2D, palTex_);
    if (!shadow) {
        glUniform4f(p.extra, 1.0f, 1.0f, 0.18f, glass ? -1.f : 0.85f);     // negative clay selects stained glass
        glUniform4f(p.tint, 0.45f, 0.78f, 1.0f, skinFast ? 1.f : 0.f);   // a wandering spirit's cool light; a: the fast path
        if (skinToon_ >= 0) glUniform4f(skinToon_, float(toonLight), toonOutline, 0.f, 0.f);
    }
    glBindBuffer(GL_ARRAY_BUFFER, skinInstVbo_);
    // Toon experiment: with an ink line, a second pass of back faces pushed outwards (solid creatures only).
    const int passes = (drawPass == SkinPass::Solid && toonOutline > 0.f && skinToon_ >= 0) ? 2 : 1;
    const GLboolean cullWas = glIsEnabled(GL_CULL_FACE);
    for (int pass = 0; pass < passes; ++pass) {
    if (pass == 1) {
        glUniform4f(skinToon_, float(toonLight), toonOutline, 1.f, 0.f);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
    }
    const size_t first = glass ? g.speciesAssets.size() + size_t(WorldModel::ToolBottle) : 0;
    const size_t last = glass ? std::min(first + 1, skinGpu_.size()) : skinGpu_.size();
    for (size_t sp = first; sp < last; ++sp) {
        const SkinGpu& sg = skinGpu_[sp];
        int here = 0;
        for (int l = 0; l < kSkinLods && sp * kSkinLods + l < b.size(); ++l) here += b[sp * kSkinLods + l].count;
        if (!here) continue;
        if (!shadow) { glActiveTexture(GL_TEXTURE9); glBindTexture(GL_TEXTURE_2D, skinFast ? sg.tex : sg.texPlain); glActiveTexture(GL_TEXTURE0); }
        for (int l = 0; l < kSkinLods; ++l) {
            const SkinBucket& bk = b[sp * kSkinLods + l];
            const SkinLod& m = sg.lod[l];
            const GLsizei count = shadow ? m.count : glass ? m.glassCount : m.count - m.glassCount;
            if (!bk.count || !m.vao || !count) continue;
            const size_t offset = glass ? size_t(m.count - count) * sizeof(uint16_t) : 0;
            glBindVertexArray(m.vao);
            glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, 16, (void*)(size_t(bk.first) * 16));
            glDrawElementsInstanced(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, reinterpret_cast<const void*>(offset), bk.count);
            ++statSkinDraws;
            statSkinTris += (count / 3) * bk.count;
            (shadow ? statSkinShadowTris : statSkinEyeTris) += (count / 3) * bk.count;
        }
    }
    }
    if (passes == 2) {
        glCullFace(GL_BACK);
        if (!cullWas) glDisable(GL_CULL_FACE);
        glUniform4f(skinToon_, float(toonLight), toonOutline, 0.f, 0.f);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!shadow) use(mesh_);
    statSkinMs += float((nowSeconds() - t0) * 1000.0);
}

// ---------------- Atmosphere: mist and glow ----------------
void Renderer::buildAtmosphere(const Game& g, float night, float lanternLit) {
    glowData_.clear();
    shadeData_.clear();
    mistAmount_ = 0;
    if (g.phase != Phase::Playing) return;
    const SandSim& sim = g.sim;
    // Contact shadows (2026-11-19 polish): a soft dark oval about 70% of the body's width on the ground under each guest,
    // so none of them reads as hovering. Fliers in the air get a smaller, fainter one; wandering spirits none.
    auto shade = [&](vec3 p, float r, float dark) {
        if (dark > 0.01f && r > 0.001f) shadeData_.insert(shadeData_.end(), {p.x, p.y + 0.0018f, p.z, -r, 0.f, 0.f, 0.f, -dark});
    };
    const float dayLight = 1.f - 0.55f * night;
    for (const Visitor& v : g.visitors.list) {
        if (v.spirit > 0.5f) continue;
        const SpeciesDef& in = speciesDef(v.sp);
        const float x = clampf(v.p.x, 0.f, sim.width()), z = clampf(v.p.z, 0.f, sim.depth());
        const bool onSand = v.p.x > 0 && v.p.x < sim.width() && v.p.z > 0 && v.p.z < sim.depth();
        const float ground = onSand ? std::min(v.p.y, sim.surfaceAt(x, z)) : v.p.y;
        const float up = std::max(0.f, v.p.y - ground);
        const float lift = clampf(up / 0.06f, 0.f, 1.f);
        const float r = 0.36f * in.height * v.size * (1.f - 0.35f * lift);
        shade({v.p.x, ground, v.p.z}, r, 0.42f * dayLight * (1.f - 0.6f * lift) * (1.f - 2.f * v.spirit));
    }
    for (const Critter& k : g.creatures.list) shade(k.p, 0.011f * (0.55f + 0.45f * k.peek), 0.38f * dayLight);
    // Mist: most at night, some in rain, a breath of it under heavy cloud. It lies on the average level of the land.
    mistAmount_ = clampf(0.40f * night + 0.26f * g.weather.rain + 0.07f * smoothstep(0.5f, 1.f, g.weather.overcast) * (1.f - night), 0.f, 0.55f);
    if (mistClock_-- <= 0) {
        mistClock_ = 45;
        float sum = 0;
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < 7; ++i) sum += sim.surfaceAt(sim.width() * (i + 0.5f) / 7.f, sim.depth() * (j + 0.5f) / 5.f);
        float mean = sum / 35.f;
        mistBase_ = mistBase_ == 0 ? mean : mistBase_ + (mean - mistBase_) * 0.2f;
    }
    auto glow = [&](vec3 p, float r, vec3 c, float core) { glowData_.insert(glowData_.end(), {p.x, p.y, p.z, r, c.x, c.y, c.z, core}); };
    // Lanterns: a wide soft halo round the flame.
    if (lanternLit > 0.05f)
        for (size_t k = 0; k < g.world.props.size(); ++k) {
            const Prop& p = g.world.props[k];
            if (p.kind != Prop::Torch || p.tilt > 1.f) continue;
            float flick = 0.88f + 0.08f * std::sin(g.time * 13.f + k * 2.f) + 0.04f * std::sin(g.time * 31.f + k);
            const vec3 lamp = lanternAt(p);
            glow(lamp, 0.055f, vec3(1.0f, 0.52f, 0.16f) * (0.30f * lanternLit * flick), 0.f);
            glow(lamp, 0.018f, vec3(1.0f, 0.70f, 0.30f) * (0.45f * lanternLit * flick), 0.f);
        }
    // (2026-11-18, docs/PLAYER_PATH_PLAN.md step 3) Every tool shows where it will touch, before it does.
    {
        const float pulse = 0.80f + 0.20f * std::sin(g.time * 4.f);
        // The held bottle: a dotted blue ring on the ground where a gentle squeeze would land, before a drop falls.
        for (const Tool& t : g.tools) {
            if (t.kind != Tool::Bottle || t.heldBy < 0) continue;
            const float k = smoothstep(0.05f, 1.0f, std::max(t.trigger, 0.25f));
            const float speed = 1.3f + 3.0f * k, spread = 0.32f + (0.035f - 0.32f) * k;
            vec3 p = g.worldToSim(t.pose.transform(ToolGeo::kNozzle));
            vec3 v = normalize(g.worldToSimRot(t.pose.q).rotate(normalize(vec3(0, -0.03f, -1)))) * speed;
            float run = 0;
            bool hit = false;
            for (int i = 0; i < 80 && !hit; ++i) {
                const vec3 np = p + v * 0.008f;
                v.y -= 9.81f * 0.008f;
                run += length(np - p);
                p = np;
                if (!sim.inside(p.x, p.z)) break;
                hit = p.y <= sim.sandAt(p.x, p.z);
            }
            if (!hit) continue;
            const float r = clampf(run * spread * 0.55f, 0.008f, 0.05f);
            for (int q = 0; q < 12; ++q) {
                const float a = 6.2832f * q / 12.f, x = clampf(p.x + std::cos(a) * r, 0.f, sim.width()), z = clampf(p.z + std::sin(a) * r, 0.f, sim.depth());
                glow({x, sim.sandAt(x, z) + 0.003f, z}, 0.0055f, vec3(0.35f, 0.70f, 1.0f) * (0.38f * pulse), 0.3f);
            }
        }
        // A seed held over the garden: a dotted line down to where it will land.
        for (int h = 0; h < 2; ++h) {
            if (g.pinchSeed[h] < 0 || !g.seedAim[h].valid) continue;
            const vec3 from = g.worldToSim(g.pinchSeedAt[h]), to = g.seedAim[h].p;
            const int n = std::max(2, std::min(10, int((from.y - to.y) / 0.008f)));
            for (int q = 1; q < n; ++q) glow(lerp(from, to, float(q) / float(n)), 0.0028f, vec3(1.0f, 0.88f, 0.55f) * 0.30f, 0.5f);
        }
        // The seed dish: the open pouch out of the basket shows a glowing seed at its mouth, ready to be pinched.
        const Tool& pouch = g.tools[Tool::Seeds];
        if (!opt_.desktopPointer && pouch.heldBy < 0 && g.toolOut(Tool::Seeds) && pouch.appear > 0.5f && pouch.species != int(SeedKind::Grass))
            glow(g.worldToSim(pouch.pose.transform({0, 0.052f * pouch.size, 0})), 0.009f, vec3(1.0f, 0.85f, 0.45f) * (0.55f * pulse), 0.7f);
        // A shade-giving prop held over the garden: the circle of shade it would give, on the ground under it.
        for (int h = 0; h < 2; ++h) {
            const int i = g.heldProp[h];
            if (i < 0 || i >= int(g.world.props.size())) continue;
            const Prop& p = g.world.props[size_t(i)];
            const float r = p.kind == Prop::Umbrella ? 0.040f : p.kind == Prop::Hut ? 0.035f : 0.f;
            if (r <= 0 || !sim.inside(p.p.x, p.p.z)) continue;
            for (int q = 0; q < 14; ++q) {
                const float a = 6.2832f * q / 14.f, x = clampf(p.p.x + std::cos(a) * r, 0.f, sim.width()), z = clampf(p.p.z + std::sin(a) * r, 0.f, sim.depth());
                glow({x, sim.sandAt(x, z) + 0.003f, z}, 0.006f, vec3(0.55f, 0.65f, 1.0f) * (0.30f * pulse), 0.3f);
            }
        }
    }
    for (int h = 0; h < 2; ++h) {
        const int hp = g.heldProp[h];
        if (hp < 0 || hp >= int(g.world.props.size()) || !isMess(g.world.props[size_t(hp)].variant)) continue;
        const Prop& p = g.world.props[size_t(hp)];
        const float W = sim.width(), D = sim.depth(), top = g.rimTop() + 0.003f;
        const vec2 e = {clampf(p.p.x, 0.f, W), clampf(p.p.z, 0.f, D)};
        const float dl = e.x, dr = W - e.x, df = e.y, dn = D - e.y, m = std::min(std::min(dl, dr), std::min(df, dn));
        const vec2 edge = m == dl ? vec2{-0.008f, e.y} : m == dr ? vec2{W + 0.008f, e.y} : m == df ? vec2{e.x, -0.008f} : vec2{e.x, D + 0.008f};
        const vec2 along = (m == dl || m == dr) ? vec2{0, 1} : vec2{1, 0};
        const bool past = p.p.x < -0.05f || p.p.z < -0.05f || p.p.x > W + 0.05f || p.p.z > D + 0.05f;
        for (int q = -10; q <= 10; ++q) {
            const vec2 c2 = {edge.x + along.x * 0.012f * float(q), edge.y + along.y * 0.012f * float(q)};
            const vec3 col = past ? vec3(0.60f, 1.0f, 0.62f) : vec3(1.0f, 0.74f, 0.36f);
            glow({c2.x, top, c2.y}, 0.007f, col * ((past ? 0.55f : 0.30f) * (1.f - 0.04f * float(std::abs(q)))), 0.4f);
        }
    }
    // (2026-11-18, step 4) The rim grips: two brass lights on the near rim, left and right of the player. As a free hand
    // comes near one it brightens and a short arc of lights runs sideways along the rim: this turns, this way.
    if (g.phase == Phase::Playing && g.rimGrip < 0 && (!g.levelsOn || g.progress.feature(Feature::Turn))) {   // only once turning opens
        const float W = sim.width(), D = sim.depth(), top = g.rimTop() + 0.004f;
        for (int s = -1; s <= 1; s += 2) {
            vec3 at = g.worldToSim(g.dock().transform({0.22f * float(s), 0, 0}));
            const vec3 edge = {clampf(at.x, 0.f, W), 0, clampf(at.z, 0.f, D)};
            // Just outside the rim, where a hand holds it clear of what grows by the edge.
            vec3 outward = at - edge;
            outward.y = 0;
            const float ol = length(outward);
            outward = ol > 1e-4f ? outward / ol : vec3(0, 0, 1);
            at = edge + outward * 0.018f;
            at.y = top;
            float nearest = 9.f;
            for (int h = 0; h < 2; ++h)
                if (g.handValid[h] && !g.holding(h)) nearest = std::min(nearest, length(g.simToWorld(at) - g.handGrip[h].p));
            const float k = smoothstep(0.16f, 0.05f, nearest);
            glow(at + vec3(0, 0.004f * k, 0), 0.012f + 0.006f * k, vec3(1.0f, 0.78f, 0.38f) * (0.22f + 0.45f * k), 0.35f);
            if (k > 0.05f) {
                // Along the rim, away from the middle of the player's edge.
                const vec3 mid = g.worldToSim(g.dock().p);
                vec3 along = at - vec3(clampf(mid.x, 0.f, W), at.y, clampf(mid.z, 0.f, D));
                along.y = 0;
                const float al = length(along);
                along = al > 1e-4f ? along / al : vec3(1, 0, 0);
                for (int q = 1; q <= 5; ++q) {
                    const float wave = 0.5f + 0.5f * std::sin(g.time * 5.f - float(q) * 0.9f);
                    vec3 p = at + along * (0.022f * float(q));
                    p.x = clampf(p.x, 0.f, W); p.z = clampf(p.z, 0.f, D);
                    glow(p, 0.005f, vec3(1.0f, 0.82f, 0.45f) * (0.40f * k * wave), 0.4f);
                }
            }
        }
    }
    // Lantern Night (game_kit.cpp, step 7). 0-5 s: a warm light gathers at the first resident's home. 5-15 s: five lights,
    // one for each ring, run round the rim. 15-27 s: every lantern rises from its resident (the House's sleepers from its
    // windows) into an arc over the plot, and holds there; at 40 s they fade.
    if (g.finaleT >= 0) {
        const float t = g.finaleT, W = sim.width(), D = sim.depth();
        const float fadeAll = 1.f - smoothstep(40.f, 46.f, t);
        if (!g.visitors.list.empty()) {
            const Visitor& first = g.visitors.list.front();
            const vec3 at = {first.home.x, sim.sandAt(clampf(first.home.x, 0.f, W), clampf(first.home.y, 0.f, D)) + 0.03f, first.home.y};
            const float k = smoothstep(0.f, 5.f, t) * (1.f - smoothstep(14.f, 18.f, t));
            glow(at, 0.03f + 0.04f * k, vec3(1.0f, 0.66f, 0.28f) * (0.55f * k), 0.3f);
        }
        if (t > 5.f && t < 17.f) {
            static const vec3 kRingC[5] = {{1.0f, 0.80f, 0.40f}, {0.45f, 0.75f, 1.0f}, {1.0f, 0.65f, 0.35f}, {0.55f, 1.0f, 0.55f}, {0.95f, 0.70f, 1.0f}};
            const float per = 2.f * (W + D);
            for (int r = 0; r < 5; ++r) {
                float u = std::fmod((t - 5.f) * 0.55f + float(r) * 0.2f, 1.f) * per;
                vec3 p;
                if (u < W) p = {u, 0, 0};
                else if ((u -= W) < D) p = {W, 0, u};
                else if ((u -= D) < W) p = {W - u, 0, D};
                else { u -= W; p = {0, 0, D - u}; }
                p.y = g.rimTop() + 0.012f;
                const float on = smoothstep(5.f, 6.f, t) * (1.f - smoothstep(15.f, 17.f, t));
                glow(p, 0.014f, kRingC[r] * (0.75f * on), 0.5f);
            }
        }
        // (From 15 s the lanterns themselves rise: residentLanterns, drawn with the props, their halos below.)
        (void)fadeAll;
    }
    // The gardener's path (docs/LEVELS.md): the XP arc, a thin brass arc of lights over the basket's rim that fills toward
    // the next level; and on a level-up a ring of light runs once round the rim.
    if (g.levelsOn && g.phase == Phase::Playing && g.layout == Layout::Garden) {
        // (The arc of lights over the basket is gone, 2026-11-28: the level dial beside NOTES says it.)
        if (g.progress.levelUpT >= 0 && g.progress.levelUpT < 2.5f) {
            const float t = g.progress.levelUpT / 2.5f, W = sim.width(), D = sim.depth(), per = 2.f * (W + D);
            for (int r = 0; r < 6; ++r) {
                float u = std::fmod(t * per + float(r) * 0.012f, per);
                vec3 p;
                if (u < W) p = {u, 0, 0};
                else if ((u -= W) < D) p = {W, 0, u};
                else if ((u -= D) < W) p = {W - u, 0, D};
                else { u -= W; p = {0, 0, D - u}; }
                p.y = g.rimTop() + 0.010f;
                glow(p, 0.012f - 0.0012f * float(r), vec3(1.0f, 0.82f, 0.45f) * (0.8f * (1.f - t)), 0.5f);
            }
        }
    }
    // Arrival seals (game_kit.cpp): a soft light round each, and a dotted trail from it to the wisp it announces.
    for (const Game::Seal& sl : g.seals) {
        if (sl.alpha < 0.02f) continue;
        glow(sl.at, 0.040f, vec3(1.0f, 0.82f, 0.45f) * (0.22f * sl.alpha), 0.f);
        for (const Visitor& v : g.visitors.list) {
            if (v.sp != sl.sp) continue;
            const vec3 to = v.p + vec3(0, 0.012f, 0);
            for (int q = 1; q < 9; ++q) {
                const float t = float(q) / 9.f;
                const float wave = 0.5f + 0.5f * std::sin(g.time * 4.f - float(q) * 0.8f);
                glow(lerp(sl.at, to, t) + vec3(0, 0.02f * std::sin(kPi * t), 0), 0.0045f, vec3(1.0f, 0.85f, 0.50f) * (0.35f * wave * sl.alpha), 0.4f);
            }
            break;
        }
    }
    // A newcomer that has just finished blooming: a soft warm pool of light on the ground under it that fades over 8 s,
    // and for the first two seconds a few motes spiralling up off it, so the eye finds the new arrival.
    for (const Visitor& v : g.visitors.list) {
        if (v.fresh < 0) continue;
        const float hgt = speciesDef(v.sp).height * v.size;
        const float k = v.fresh / 8.f, fade = (1.f - k) * (1.f - k) * smoothstep(0.f, 0.4f, v.fresh);
        const float pulse = 0.85f + 0.15f * std::sin(g.time * 3.f);
        const float gx = clampf(v.p.x, 0.f, sim.width()), gz = clampf(v.p.z, 0.f, sim.depth());
        const vec3 at{v.p.x, std::min(v.p.y, sim.surfaceAt(gx, gz)) + 0.002f, v.p.z};
        glow(at, -std::max(0.026f, 1.4f * hgt), vec3(1.0f, 0.80f, 0.45f) * (1.6f * fade * pulse), 0.f);
        if (v.fresh < 2.2f)
            for (int q = 0; q < 6; ++q) {
                const float t = v.fresh / 2.2f, a = float(q) * (2.f * kPi / 6.f) + v.fresh * 2.4f;
                const float r = std::max(0.018f, 0.7f * hgt) * (1.f - 0.4f * t);
                glow(at + vec3(std::cos(a) * r, hgt * (0.2f + 1.3f * t), std::sin(a) * r), 0.0045f,
                     vec3(1.0f, 0.88f, 0.55f) * (0.6f * (1.f - t) * smoothstep(0.f, 0.2f, t)), 0.5f);
            }
    }
    // A sick plant (level 7's bed, a blighted one): a slow cool-violet pulse on the ground round it and a few dull spores
    // drifting up off it, so the plant a sign speaks of is found at a glance even in a full bed.
    for (size_t di = 0; di < g.world.decor.size(); ++di) {
        const Decor& d = g.world.decor[di];
        if (d.state != 0 || d.health != 1) continue;
        const float beat = 0.5f + 0.5f * std::sin(g.time * 2.2f + float(di));
        const float baseY = g.world.decorBaseY(g.sim, d);
        glow({d.x, baseY + 0.002f, d.z}, -0.034f, vec3(0.55f, 0.42f, 0.95f) * (0.55f + 0.45f * beat), 0.f);
        for (int q = 0; q < 6; ++q) {
            float t = g.time * 0.30f + float(q) / 6.f + float(di) * 0.13f;
            t -= std::floor(t);
            const float a = float(q) * 1.9f + float(di) + 1.2f * t;
            glow({d.x + std::cos(a) * 0.010f * (1.f + 1.5f * t), baseY + 0.015f + 0.085f * t, d.z + std::sin(a) * 0.010f * (1.f + 1.5f * t)}, 0.0045f,
                 vec3(0.72f, 0.64f, 1.0f) * (0.80f * std::sin(kPi * t)), 0.5f);
        }
    }
    // A seed in the fingers: the hole it would settle in lights up, green where that ground suits the seed, a dull
    // red where it does not; with no hole under it, a faint mark shows where it would fall. And a seed just covered
    // in ground that suits it gives a small glad light.
    for (int h = 0; h < 2; ++h) {
        if (g.pinchSeed[h] < 0 || !g.seedAim[h].valid) continue;
        const Game::SeedAim& a = g.seedAim[h];
        float pulse = 0.80f + 0.20f * std::sin(g.time * 6.f);
        vec3 c = a.suits ? vec3(0.22f, 1.0f, 0.50f) : vec3(1.0f, 0.30f, 0.16f);
        if (a.inHole || (g.layout == Layout::Garden && a.suits)) glow(a.p + vec3(0, 0.003f, 0), 0.017f, c * (0.42f * pulse), 0.2f);
        else glow(a.p + vec3(0, 0.002f, 0), 0.007f, c * 0.16f, 0.f);
    }
    for (const Game::SeedFlash& f : g.seedFlashes) {
        float k = f.t / 1.3f;
        glow(f.p + vec3(0, 0.010f * k, 0), 0.012f + 0.030f * k, vec3(0.22f, 1.0f, 0.50f) * (0.55f * (1.f - k) * (1.f - k)), 0.f);
    }
    // The Lantern House: a small warm lamp over each sleeper, brighter after dark.
    if (!opt_.desktopPointer && g.layout == Layout::Garden && g.basketOpen)
        for (size_t r = 0; r < g.visitors.resting.size() && r < size_t(CritterCtx::kHouseSlots); ++r) {
            const vec3 at = g.lanternHouseSlot(int(r)) + vec3(0, 0.030f, 0);
            float flick = 0.90f + 0.10f * std::sin(g.time * 3.f + float(r) * 1.7f);
            glow(at, 0.016f, vec3(1.0f, 0.66f, 0.28f) * ((0.10f + 0.30f * night) * flick), 0.f);
        }
    // A hut's doorway spills a little warm light.
    if (lanternLit > 0.05f)
        for (const Prop& p : g.world.props) {
            if (p.kind != Prop::Hut || p.tilt > 1.f) continue;
            float c = std::cos(p.yaw), s = std::sin(p.yaw);
            glow({p.p.x + s * 0.024f, p.p.y + 0.004f, p.p.z + c * 0.024f}, 0.020f, vec3(1.0f, 0.60f, 0.24f) * (0.20f * lanternLit), 0.f);
        }
    // The rim, held to turn the garden: a faint warm light runs round it, brightest under the hand
    // (and fainter still where a free hand could take hold).
    if (g.rimGlow > 0.01f) {
        const float W = sim.width(), D = sim.depth(), y = g.rimTop() + 0.004f;
        const float o = g.slab ? 0.011f : Game::kWallT * 0.5f;
        const float per = 2.f * (W + D + 4.f * o);
        const int n = std::max(8, int(per / 0.045f));
        for (int k = 0; k < n; ++k) {
            float t = per * (k + 0.5f) / n;
            vec3 p;
            const float a = W + 2 * o, b = D + 2 * o;
            if (t < a) p = {-o + t, y, -o};
            else if ((t -= a) < b) p = {W + o, y, -o + t};
            else if ((t -= b) < a) p = {W + o - t, y, D + o};
            else p = {-o, y, D + o - (t - a)};
            vec3 d = p - g.rimGripAt;
            float nearHand = std::exp(-(d.x * d.x + d.z * d.z) / (0.10f * 0.10f));
            glow(p, 0.022f + 0.014f * nearHand, vec3(1.0f, 0.80f, 0.46f) * (g.rimGlow * (0.07f + 0.45f * nearHand)), 0.f);
        }
    }
    // The overgrown start: a light on the big stone (something is alive under it), until it is lifted away.
    // (2026-11-23: it has to read as "the glowing stone" the words name, from across the table: the seam under its
    // front brighter and wider, and a ring of light round it, as the next pieces of mess get.)
    for (const Prop& p : g.world.props) {
        if (p.variant != kBigStoneVariant || p.held) continue;
        const float pulse = 0.65f + 0.35f * std::sin(g.time * 2.0f);
        const float y = sim.sandAt(clampf(p.p.x, 0.f, sim.width()), clampf(p.p.z + 0.028f, 0.f, sim.depth())) + 0.0015f;
        for (int q = -3; q <= 3; ++q)
            glow({p.p.x + 0.0065f * float(q), y, p.p.z + 0.027f - 0.0009f * float(q * q)}, 0.0100f, vec3(1.0f, 0.74f, 0.32f) * (0.62f * pulse * (1.f - 0.09f * float(std::abs(q)))), 0.3f);
        glow({p.p.x, y + 0.004f, p.p.z + 0.030f}, 0.045f, vec3(1.0f, 0.72f, 0.30f) * (0.20f * pulse), 0.f);
        for (int q = 0; q < 20; ++q) {
            const float an = float(q) / 20.f * 6.2832f, r = 0.046f;
            const float x = clampf(p.p.x + std::sin(an) * r, 0.f, sim.width()), z = clampf(p.p.z + std::cos(an) * r, 0.f, sim.depth());
            glow({x, sim.sandAt(x, z) + 0.002f, z}, 0.0050f, vec3(1.0f, 0.76f, 0.36f) * (0.34f * pulse), 0.4f);
        }
    }
    if (g.growT >= 0) {
        // The garden has grown: a ring of warm light runs out from the old rim across the new strip.
        const float k = smoothstep(0.f, 2.5f, g.growT), a = 1.f - smoothstep(2.0f, 4.0f, g.growT);
        const float x0 = g.grownFrom.x * (1.f - k), z0 = g.grownFrom.y * (1.f - k);
        const float x1 = g.grownFrom.z + (sim.width() - g.grownFrom.z) * k, z1 = sim.depth();
        for (int q = 0; q < 40; ++q) {
            const float u = float(q) / 39.f;
            const float xs[3] = {x0 + (x1 - x0) * u, x0, x1};
            const float zs[3] = {z0, z0 + (z1 - z0) * u, z0 + (z1 - z0) * u};
            for (int e = 0; e < 3; ++e) {
                const float x = clampf(xs[e], 0.f, sim.width()), z = clampf(zs[e], 0.f, sim.depth());
                glow({x, sim.sandAt(x, z) + 0.004f, z}, 0.007f, vec3(1.0f, 0.80f, 0.45f) * (0.40f * a), 0.4f);
            }
        }
    }
    // Each resident's paper lantern (residentLanterns; the lantern itself is drawn with the props): a soft halo round
    // it, warmer at night, and over its bed a faint thread of light down to its home, so it reads as that one's
    // lantern. When it first settles, a ring of warm light runs out across the ground and sparks rise into the lantern
    // (the first lantern is the welcome's payoff, docs/LEVELS.md section 3).
    lanterns_.clear();
    if (!(filmClean & 512)) residentLanterns(g, lanterns_);
    for (const ResidentLantern& L : lanterns_) {
        if (L.grow <= 0.01f) continue;
        const float flick = 0.92f + 0.08f * std::sin(g.time * 7.f + L.seed);
        const float hx = L.p.x, hz = L.p.z, base = L.ground, st = L.settled, grow = L.grow;
        const float bx = L.bed.x, bz = L.bed.z;
        glow(L.p, L.rising ? 0.026f : 0.028f, vec3(1.0f, 0.70f, 0.32f) * ((0.24f + 0.28f * night) * flick * grow * L.bright), 0.f);
        if (L.rising) continue;
        const float tassel = L.p.y - 0.022f;   // the thread runs from under its tassel to the ground
        for (int q = 1; !opt_.desktopPointer && q <= 3; ++q)
            glow({hx, tassel - (tassel - base) * float(q) / 4.f, hz}, 0.0022f, vec3(1.0f, 0.80f, 0.45f) * (0.25f * grow), 0.5f);
        if (st < 2.2f) {
            const float r = 0.012f + 0.11f * smoothstep(0.f, 1.4f, st), a = 1.f - smoothstep(0.6f, 1.6f, st);
            for (int q = 0; q < 24; ++q) {
                const float an = float(q) / 24.f * 6.2832f;
                const float x = clampf(bx + std::sin(an) * r, 0.f, sim.width()), z = clampf(bz + std::cos(an) * r, 0.f, sim.depth());
                glow({x, sim.sandAt(x, z) + 0.003f, z}, 0.006f, vec3(1.0f, 0.78f, 0.40f) * (0.40f * a), 0.4f);
            }
            for (int q = 0; q < 8; ++q) {
                const float an = float(q) * 0.785f + hx * 30.f, u = clampf(st / 1.6f - float(q) * 0.06f, 0.f, 1.f);
                const vec3 from = {bx + std::sin(an) * 0.025f, L.bed.y + 0.004f, bz + std::cos(an) * 0.025f};
                const vec3 at = lerp(from, L.p, u * u * (3.f - 2.f * u));
                glow(at, 0.004f, vec3(1.0f, 0.85f, 0.50f) * (0.6f * std::sin(kPi * u)), 0.6f);
            }
        }
    }
    for (const Game::Poof& pf : g.poofs) {
        const float t = pf.t;
        for (int q = 0; q < 5; ++q) {
            const float a = float(q) * 1.2566f + pf.yaw;
            const vec3 v0 = {std::sin(a) * 0.09f, 0.16f, std::cos(a) * 0.09f};
            const vec3 at = pf.at + v0 * t + vec3(0, -0.5f * 0.9f * t * t, 0);
            glow(at, 0.0045f, vec3(0.62f, 0.44f, 0.28f) * (0.30f * (1.f - smoothstep(0.25f, 0.6f, t))), 0.4f);
        }
        for (int q = 0; q < 3; ++q) {
            const float a = float(q) * 2.094f + pf.yaw * 1.7f;
            const vec3 at = pf.at + vec3(std::sin(a) * 0.015f * (1.f + t), 0.012f + 0.05f * t, std::cos(a) * 0.015f * (1.f + t));
            glow(at, 0.004f, vec3(1.0f, 0.80f, 0.40f) * (0.55f * smoothstep(0.f, 0.1f, t) * (1.f - smoothstep(0.6f, 1.1f, t))), 0.6f);
        }
    }
    // A tool a level just opened glows where it stands in the basket, two slow pulses and then a soft light until taken.
    for (int k = 0; k < Game::kTools; ++k) {
        if (g.toolNew[k] < 0 || !toolVisible(g.tools[k])) continue;
        const float t = g.toolNew[k];
        const float pulse = t < 2.4f ? std::max(0.f, std::sin(t / 1.2f * kPi)) : 0.35f + 0.15f * std::sin(g.time * 3.f);
        glow(g.worldToSim(g.tools[k].pose.p), 0.030f, vec3(0.70f, 0.88f, 1.0f) * (0.45f * pulse), 0.f);
    }
    if (g.levelsOn && g.basinAt.x > 0 && g.progress.seed(int(SeedKind::Reed)) && !(g.progress.beats & 2u)) {
        const float pulse = 0.7f + 0.3f * std::sin(g.time * 2.0f);
        for (int q = 0; q < 22; ++q) {
            const float an = float(q) / 22.f * 6.2832f;
            const float x = clampf(g.basinAt.x + std::sin(an) * 0.045f, 0.f, sim.width()), z = clampf(g.basinAt.y + std::cos(an) * 0.045f, 0.f, sim.depth());
            glow({x, sim.sandAt(x, z) + 0.0025f, z}, 0.0045f, vec3(0.55f, 0.85f, 1.0f) * (0.34f * pulse), 0.5f);
        }
    }
    if (g.giftT_ >= 0) {   // the friend's gift: sparkles along the loosened strip
        for (int q = 0; q < 12; ++q) {
            const float u = float(q) / 11.f - 0.5f, a = std::sin(kPi * std::min(1.f, g.giftT_ / 2.f)) * (1.f - smoothstep(3.f, 6.f, g.giftT_));
            const float x = clampf(g.giftAt_.x + u * 0.08f, 0.f, sim.width()), z = g.giftAt_.y;
            glow({x, sim.sandAt(x, z) + 0.004f + 0.006f * std::sin(g.time * 3.f + float(q)), z}, 0.004f, vec3(1.0f, 0.85f, 0.5f) * (0.5f * a), 0.6f);
        }
    }
    // A spot on the ground to put something (2026-11-19 polish): a close-set ring of light, so it reads as one rim and
    // not as loose sparkles, over a faint lit pad of the same colour.
    auto spotRing = [&](vec2 c, float r, vec3 col, float bright) {
        const float gx = clampf(c.x, 0.f, sim.width()), gz = clampf(c.y, 0.f, sim.depth());
        glow({c.x, sim.sandAt(gx, gz) + 0.0022f, c.y}, -r * 1.25f, col * (0.35f * bright), 0.f);
        const int n = std::max(24, int(2.f * kPi * r / 0.0040f));
        for (int q = 0; q < n; ++q) {
            const float an = float(q) / float(n) * 6.2832f;
            const float x = clampf(c.x + std::sin(an) * r, 0.f, sim.width()), z = clampf(c.y + std::cos(an) * r, 0.f, sim.depth());
            glow({x, sim.sandAt(x, z) + 0.0025f, z}, 0.0036f, col * (0.30f * bright), 0.5f);
        }
    };
    // A bloomed guest waiting for its meal: a warm ring beside it, where the meal goes.
    for (const Visitor& v : g.visitors.list) {
        if (g.feedLabel(v).empty()) continue;
        const vec2 fs = Game::feedSpot(v);
        bool loaded = false;   // a scoop with soil in it, in a hand: the ring brightens (that is the way)
        for (const Tool& t : g.tools) loaded |= t.kind == Tool::Scoop && t.heldBy >= 0 && t.load > 1e-7f && t.loadDirt > 0.3f;
        const float pulse = (0.7f + 0.3f * std::sin(g.time * 2.6f)) * (loaded && mealOf(v.sp) == Meal::Soil ? 1.9f : 1.f);
        spotRing(fs, 0.022f, vec3(1.0f, 0.80f, 0.45f), pulse);
    }
    // A fed guest whose home is missing: a teal ring on its other side, where the home goes.
    for (const Visitor& v : g.visitors.list) {
        if (g.homeLabel(v).empty()) continue;
        const vec2 hs = Game::homeSpot(v);
        const float pulse = 0.7f + 0.3f * std::sin(g.time * 2.2f + 1.f);
        spotRing(hs, 0.026f, vec3(0.55f, 1.0f, 0.85f), 0.85f * pulse);
    }
    // A wisp waiting at the edge (Notice) shows where it wants to go: a dotted trace of light from it to that spot and a
    // slow ring there, while its visit wants are not yet met (docs/LEVELS.md section 4.2).
    const int shownTrace = !opt_.desktopPointer && g.levelCardShow > 0.05f ? -1 : g.traceShown();
    for (size_t vi = 0; vi < g.visitors.list.size(); ++vi) {
        const Visitor& v = g.visitors.list[vi];
        if (int(vi) != shownTrace) continue;   // one at a time (docs/LEVELS.md section 3.1)
        const vec2 t2 = v.target;
        if (t2.x <= 0 && t2.y <= 0) continue;
        if (v.glide < 1) continue;   // it draws the way once it is on the rim
        const bool locked = g.traceLocked(v.sp);
        const float dim = locked ? 0.35f : 1.f;
        const vec2 st2 = {clampf(v.p.x, 0.004f, sim.width() - 0.004f), clampf(v.p.z, 0.004f, sim.depth() - 0.004f)};
        const vec3 to = {t2.x, sim.sandAt(t2.x, t2.y) + 0.0025f, t2.y};
        const float len = std::sqrt((t2.x - st2.x) * (t2.x - st2.x) + (t2.y - st2.y) * (t2.y - st2.y));
        const int dots = std::max(3, int(len / 0.016f));
        const float run = std::fmod(g.time * 0.45f, 1.f);
        for (int q = 1; q < dots; ++q) {
            const float u = float(q) / float(dots);
            const vec2 c2 = {st2.x + (t2.x - st2.x) * u, st2.y + (t2.y - st2.y) * u};
            const vec3 at = {c2.x, sim.sandAt(c2.x, c2.y) + 0.0025f, c2.y};   // along the ground, not through the air
            const float bright = 0.45f + 0.55f * std::exp(-((u - run) * (u - run)) / 0.004f);
            glow(at, 0.0046f, vec3(0.80f, 0.90f, 1.0f) * (0.34f * bright * dim), 0.5f);
        }
        const float pulse = 0.7f + 0.3f * std::sin(g.time * 2.2f);
        spotRing(t2, 0.035f, vec3(0.80f, 0.90f, 1.0f), locked ? 0.45f : pulse);
    }
    if (g.levelsOn && g.overgrown && g.progress.level == 1) {
        bool big = false;
        for (const Prop& p : g.world.props) big |= p.variant == kBigStoneVariant;
        if (!big) {
            int a = -1, b2 = -1;   // the two nearest the player's edge (+Z)
            for (size_t i = 0; i < g.world.props.size(); ++i) {
                const Prop& p = g.world.props[i];
                if (!isMess(p.variant) || p.held) continue;
                if (a < 0 || p.p.z > g.world.props[size_t(a)].p.z) { b2 = a; a = int(i); }
                else if (b2 < 0 || p.p.z > g.world.props[size_t(b2)].p.z) b2 = int(i);
            }
            const float pulse = 0.6f + 0.4f * std::sin(g.time * 2.4f);
            for (int idx : {a, b2}) {
                if (idx < 0) continue;
                const Prop& p = g.world.props[size_t(idx)];
                const float r = 0.020f * messScale(p);
                for (int q = 0; q < 14; ++q) {
                    const float an = float(q) / 14.f * 6.2832f;
                    const float x = clampf(p.p.x + std::sin(an) * r, 0.f, sim.width()), z = clampf(p.p.z + std::cos(an) * r, 0.f, sim.depth());
                    glow({x, sim.sandAt(x, z) + 0.002f, z}, 0.0045f, vec3(1.0f, 0.76f, 0.36f) * (0.30f * pulse), 0.4f);
                }
            }
        }
    }
    // Spirits shine a little, and the moment of blooming is a soft warm flare.
    for (const Visitor& v : g.visitors.list) {
        if (v.spirit <= 0.02f) continue;
        vec3 at = {v.p.x, v.p.y + 0.022f * v.size, v.p.z};
        float pulse = 0.85f + 0.15f * std::sin(g.time * 2.3f + v.p.x * 40.f);
        glow(at, 0.040f * v.size, vec3(0.30f, 0.62f, 1.0f) * (0.22f * v.spirit * pulse * (0.45f + 0.55f * std::max(night, 0.3f))), 0.f);
        if (v.blooming) glow(at, 0.055f * v.size, vec3(1.0f, 0.86f, 0.62f) * (0.55f * std::sin(kPi * v.spirit)), 0.f);
    }
    // The lesson's glows: the ring on the soil, the tool to take, the outline to fill, the ring round a still hand.
    for (const Tutorial::Glow& lg : g.lesson.glows) glow(lg.p, lg.r, lg.c, lg.core);
    // Fireflies at night: each keeps to its own corner of the garden, wandering and winking.
    const int flies = int(16.f * night + 0.5f);
    for (int k = 0; k < flies; ++k) {
        float hx = hash2(k, 11), hz = hash2(k, 23), ph = hash2(k, 37) * 6.283f;
        float t = g.time;
        float x = clampf(sim.width() * (0.08f + 0.84f * hx) + 0.045f * std::sin(t * 0.31f + ph), 0.01f, sim.width() - 0.01f);
        float z = clampf(sim.depth() * (0.08f + 0.84f * hz) + 0.045f * std::cos(t * 0.27f + ph * 1.7f), 0.01f, sim.depth() - 0.01f);
        float y = sim.surfaceAt(x, z) + 0.022f + 0.012f * std::sin(t * 0.47f + ph * 2.3f);
        float wink = std::max(0.f, std::sin(t * 1.25f + ph * 3.1f));
        wink = wink * wink * night;
        if (wink < 0.02f) continue;
        glow({x, y, z}, 0.0065f, vec3(1.0f, 0.66f, 0.16f) * (0.42f * wink), 0.35f);
    }
}

void Renderer::drawAtmosphere() {
    glEnable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    if (glow_.id && !shadeData_.empty()) {   // contact shadows first, on the bare ground
        use(glow_);
        glBlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);   // darken what is there; keep its alpha
        glBindVertexArray(glowVao_);
        glBindBuffer(GL_ARRAY_BUFFER, glowVbo_);
        glBufferData(GL_ARRAY_BUFFER, shadeData_.size() * sizeof(float), shadeData_.data(), GL_DYNAMIC_DRAW);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(shadeData_.size() / 8));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    if (mist_.id && mistAmount_ > 0.01f && mistSheets > 0) {
        use(mist_);
        bindSimTextures();
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // premultiplied
        glBindVertexArray(mistVao_);   // no attributes are read: the sheet is made from gl_VertexID
        glUniform4f(mist_.tint, 0.80f, 0.90f, 1.0f, 0.f);
        const float lift[3] = {0.0045f, 0.0105f, 0.0180f}, part[3] = {0.55f, 0.42f, 0.30f};
        for (int k = 0; k < std::min(mistSheets, 3); ++k) {
            glUniform4f(mist_.extra, mistAmount_ * part[k], mistBase_ + lift[k], 0.075f, float(k));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    }
    if (glow_.id && !glowData_.empty()) {
        use(glow_);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);   // light adds; what is behind stays as solid as it was
        glBindVertexArray(glowVao_);
        glBindBuffer(GL_ARRAY_BUFFER, glowVbo_);
        glBufferData(GL_ARRAY_BUFFER, glowData_.size() * sizeof(float), glowData_.data(), GL_DYNAMIC_DRAW);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(glowData_.size() / 8));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    glBindVertexArray(0);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    use(mesh_);
}

// ---------------- Branded UI ----------------
void Renderer::uploadUiAtlas(const UiAtlas& a) {
    uiSrc_ = &a;
    if (!ui_.id) return;
    glGenTextures(1, &uiTex_);
    glBindTexture(GL_TEXTURE_2D, uiTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, a.W, a.H, 0, GL_RGBA, GL_UNSIGNED_BYTE, a.rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    // (2026-11-23) Words read at a slant (a panel close by, seen from one side) stay sharp: anisotropic filtering where
    // the GL has it (EXT_texture_filter_anisotropic; elsewhere the query fails and nothing is set).
    {
        GLint maxAniso = 0;
        glGetIntegerv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &maxAniso);
        if (glGetError() == GL_NO_ERROR && maxAniso > 1)
            glTexParameteri(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, std::min(8, int(maxAniso)));
        while (glGetError() != GL_NO_ERROR) {}
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenVertexArrays(1, &uiVao_);
    glBindVertexArray(uiVao_);
    glGenBuffers(1, &uiVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, uiVbo_);
    const GLsizei st = sizeof(UiVertex);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void*)12);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (void*)20);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (void*)24);
    glBindVertexArray(0);
    LOGI("UI: atlas texture %dx%d uploaded", a.W, a.H);
}

namespace {
// Brand colours (sRGB): mist chalk for text, lantern brass for headings and labels, a dimmer chalk for what is not met or not open.
const vec4 kChalk(0.94f, 0.91f, 0.85f, 1), kBrass(0.91f, 0.75f, 0.46f, 1), kDim(0.58f, 0.60f, 0.60f, 1);   // 2026-11-19: one warm palette for every sign and card (#F0E7D8, #E7BE76)
// The painted words' colours, for words drawn over the art in other languages: cream letters on the bench slate, dark
// ink on the banner scrolls.
const vec4 kLetter(0.87f, 0.85f, 0.79f, 1), kInk(0.15f, 0.12f, 0.10f, 1);   // ink: a warm near-black on the banners' parchment
UiStyle tinted(vec4 c, float alpha) { UiStyle s; s.colour = {c.x, c.y, c.z, c.w * alpha}; return s; }
// A bench button's look. The painted art has older English words on it, so each button is a piece of that art with the
// word taken out (its "_blank" patch) and its label drawn in every language. GUIDE and SETTINGS have no art of their
// own yet: they borrow a button and set a round icon over its picture.
struct BenchLook { const char* base; const char* medal; };
BenchLook benchLook(MenuButton::Action a) {
    switch (a) {
        case MenuButton::Guide: return {"btn_size", "ic_info"};
        case MenuButton::AddProp: return {"btn_prop", nullptr};
        case MenuButton::Places: return {"btn_island", nullptr};
        case MenuButton::Settings: return {"btn_size", "ic_settings"};
        case MenuButton::TurnLeft: case MenuButton::TurnRight: return {"ic_back", nullptr};
    }
    return {"btn_size", nullptr};
}
}  // namespace

// A card of text on a slate panel: the first line is the heading (brass), lines that begin " + " are met wants
// (a tick), " - " unmet ones (dimmed), and a line that is just " ?" is a kind not met yet: a dim mark and a bar where
// its name would be, no words. Everything else is chalk. Left aligned. `alpha` fades the whole card.
vec2 Renderer::cardText(const Pose& frame, const std::string& text, float lineH, bool wide, float alpha) {
    UiBatch& b = uiBatch_;
    std::vector<std::string> lines(1);
    for (char ch : text) { if (ch == '\n') lines.emplace_back(); else lines.back().push_back(ch); }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    if (lines.empty()) return {0, 0};
    const float track = 0.0003f, headH = lineH * 1.3f, indent = lineH * 1.0f, unmetW = lineH * 5.2f;
    float w = b.textSize(lines[0], headH, track * 2).x, h = headH * 1.25f;
    for (size_t k = 1; k < lines.size(); ++k) {
        const std::string& l = lines[k];
        bool want = l.size() > 3 && l[0] == ' ' && (l[1] == '+' || l[1] == '-') && l[2] == ' ';
        if (l == " ?") w = std::max(w, unmetW);
        else w = std::max(w, b.textSize(want ? l.substr(3) : l, lineH, track).x + (want ? indent : 0.f));
        h += l.empty() ? lineH * 0.45f : lineH;
    }
    const float mx = wide ? 0.022f : 0.018f, my = 0.016f;
    vec2 size = {w + 2 * mx, h + 2 * my};
    b.panel(frame, "panel_slate", {0, 0}, size, 0.00040f, tinted({1, 1, 1, 0.97f}, alpha), 0);
    float x = -w * 0.5f, y = h * 0.5f;
    b.text(frame, lines[0], {x, y - headH * 0.5f}, headH, tinted(kBrass, alpha), -1, 0.0008f, track * 2);
    b.rect(frame, {0, y - headH * 1.12f}, {w, 0.0006f}, tinted(kBrass, 0.55f * alpha), 0.0008f);
    y -= headH * 1.25f;
    for (size_t k = 1; k < lines.size(); ++k) {
        const std::string& l = lines[k];
        if (l.empty()) { y -= lineH * 0.45f; continue; }
        bool want = l.size() > 3 && l[0] == ' ' && (l[1] == '+' || l[1] == '-') && l[2] == ' ';
        if (l == " ?") {
            b.sprite(frame, "glow", {x + lineH * 0.5f, y - lineH * 0.5f}, lineH * 1.7f, tinted(kDim, 0.85f * alpha), 0.0008f);
            b.rect(frame, {x + indent * 1.3f + lineH * 1.9f, y - lineH * 0.5f}, {lineH * 3.8f, lineH * 0.24f}, tinted(kDim, 0.38f * alpha), 0.0008f);
        } else if (want) {
            bool met = l[1] == '+';
            if (met) b.sprite(frame, "ic_confirm", {x + lineH * 0.42f, y - lineH * 0.5f}, lineH * 0.82f, tinted({1, 1, 1, 1}, alpha), 0.0008f);
            else b.rect(frame, {x + lineH * 0.42f, y - lineH * 0.5f}, {lineH * 0.22f, lineH * 0.22f}, tinted(kDim, 0.8f * alpha), 0.0008f);
            b.text(frame, l.substr(3), {x + indent, y - lineH * 0.5f}, lineH, tinted(met ? kChalk : kDim, alpha), -1, 0.0008f, track);
        } else {
            b.text(frame, l, {x, y - lineH * 0.5f}, lineH, tinted(kChalk, alpha), -1, 0.0008f, track);
        }
        y -= lineH;
    }
    return size;
}

// A picture card (2026-11-18): the lanterns toward the next place as dots, the Nuvlet's face in a wooden frame (its
// figure stands there, drawn with the creatures), a row of what brings its wisp (the wandering light, then the pictures)
// and a row of what makes it stay (a lantern, then the pictures), each ticked when the garden has it, its name small,
// and on the guide two arrows. `compact` folds it to the face alone (a wish card while the head is low over the bed).
void Renderer::pictureCard(const Game& g, const Pose& f, float s, int kind, float a, bool arrows, float compact) {
    UiBatch& b = uiBatch_;
    if (kind < 0 || kind >= speciesCount() || a < 0.01f) return;
    const Species sp = Species(kind);
    const vec2 face = Game::cardFace();
    const bool lure = size_t(kind) < g.visitors.lureMet.size() && g.visitors.lureMet[size_t(kind)];
    const bool stay = size_t(kind) < g.visitors.stayMet.size() && g.visitors.stayMet[size_t(kind)];
    bool resident = false, here = false;
    for (const Visitor& v : g.visitors.list) if (v.sp == sp) { here = true; resident = resident || v.resident; }
    if (compact > 0.5f) {
        b.panel(f, "panel_wood", {face.x * s * 0.f, face.y * s}, {0.070f * s, 0.074f * s}, 0.00030f * s, tinted({1, 1, 1, 1}, a), 0);
        if (lure && stay) b.sprite(f, "ic_confirm", {0.030f * s, face.y * s + 0.030f * s}, 0.016f * s, tinted({1, 1, 1, 1}, a), 0.0008f);
        return;
    }
    b.panel(f, "panel_slate", {0, 0}, {Game::kGuideW * s, Game::kGuideH * s}, 0.00040f * s, tinted({1, 1, 1, 1.f}, a), 0);
    // The lanterns toward the next place: five dots, as many lit as the way there has gone.
    static const int kRings[] = {0, 1, 5, 15, 28, 42, 60};
    const int lit = g.visitors.lanterns;
    int lo = 0, hi = 1;
    for (int r = 1; r < 7; ++r) if (lit >= kRings[r - 1]) { lo = kRings[r - 1]; hi = kRings[r]; }
    const float frac = hi > lo ? clampf(float(lit - lo) / float(hi - lo), 0.f, 1.f) : 1.f;
    for (int d = 0; d < 5; ++d) {
        const bool on = float(d) < frac * 5.f - 1e-3f;
        b.sprite(f, "glow", {(-0.048f + 0.016f * d) * s, 0.072f * s}, (on ? 0.016f : 0.010f) * s,
                 tinted(on ? vec4(1.0f, 0.80f, 0.40f, 1) : vec4(0.52f, 0.57f, 0.60f, 0.8f), a), 0.0008f);
    }
    b.sprite(f, "pic_come", {0.050f * s, 0.072f * s}, 0.020f * s, tinted({1, 1, 1, 0.9f}, a), 0.0008f);
    // The face, in a wooden frame (the figure stands in front of it).
    b.panel(f, "panel_wood", {face.x * s, face.y * s}, {0.066f * s, 0.072f * s}, 0.00030f * s, tinted({1, 1, 1, 1}, a), 0.0002f);
    // The two rows: to come, to stay.
    auto row = [&](float y, const char* mark, bool met, bool stayRow) {
        const char* pics[3];
        int n = wantPictures(sp, stayRow, pics);
        const char* when = stayRow ? nullptr : whenPicture(sp);
        if (when && n < 3) pics[n++] = when;
        b.sprite(f, mark, {0.008f * s, y * s}, 0.016f * s, tinted({1, 1, 1, met ? 1.f : 0.7f}, a), 0.0008f);
        for (int q = 0; q < n; ++q) {
            const vec2 c{(0.032f + 0.034f * q) * s, y * s};
            b.sprite(f, pics[q], c, 0.032f * s, tinted(met ? vec4(1, 1, 1, 1) : vec4(0.62f, 0.64f, 0.66f, 1), a), 0.0008f);
            if (met) b.sprite(f, "ic_confirm", {c.x + 0.013f * s, c.y + 0.009f * s}, 0.012f * s, tinted({1, 1, 1, 1}, a), 0.0010f);
        }
    };
    row(0.030f, "pic_come", lure || here, false);
    row(-0.016f, "home_lantern", stay || resident, true);
    // A guest here that still has to eat (step 8): a hungry face after the stay row, ticked once it has eaten.
    if (here && !resident && g.visitors.needFood) {
        bool fed = false;
        for (const Visitor& v : g.visitors.list) if (v.sp == sp && v.fed) fed = true;
        const char* pics[3];
        const int n = wantPictures(sp, true, pics);
        const vec2 c{(0.032f + 0.034f * float(n)) * s, -0.016f * s};
        b.sprite(f, "mood_hungry", c, 0.024f * s, tinted(fed ? vec4(1, 1, 1, 1) : vec4(0.80f, 0.80f, 0.80f, 1), a), 0.0008f);
        if (fed) b.sprite(f, "ic_confirm", {c.x + 0.010f * s, c.y + 0.008f * s}, 0.012f * s, tinted({1, 1, 1, 1}, a), 0.0010f);
    }
    // Its name, small: the pictures are enough without it.
    const char* name = tr(speciesDef(sp).text.c_str());
    b.text(f, name, {0, -0.054f * s}, uiText::kNoteLine * 1.7f * s, tinted(kBrass, a), 0, 0.0008f, uiText::kNoteTrack);
    if (arrows) {
        for (int k = 0; k < 2; ++k) {
            const vec2 c = Game::cardArrow(k);
            UiStyle st = tinted({1, 1, 1, 1}, a);
            st.glow = clampf(g.guideArrowHover[k] * 0.9f + g.guideArrowFlash[k], 0.f, 1.f);
            const float d = 0.022f * s;
            b.sprite(f, "ic_back", {c.x * s, c.y * s}, k ? -d : d, st, 0.0008f - g.guideArrowPress[k].sink);
        }
        // A soft pulse round the face: it can be pinched out as a wish card.
        const float pulse = 0.5f + 0.5f * std::sin(g.time * 2.5f);
        b.sprite(f, "glow", {face.x * s, face.y * s}, 0.090f * s, tinted({0.45f, 0.95f, 0.85f, 0.10f + 0.08f * pulse}, a), -0.0004f);
    }
}

void Renderer::buildUi(const Game& g) {
    UiBatch& b = uiBatch_;
    b.clear();
    uiTop_.clear();
    b.atlas = uiSrc_;
    if (!uiSrc_ || !uiTex_) return;
    if (g.phase == Phase::Menu) {
        buildMenuUi(g);
        if (g.xrRestedInput && g.mainMenu.placed && !g.mainMenu.busy())
            b.text(g.mainMenu.book,tr("walk.menuhint"),{0,-.12f},.010f,tinted(kChalk,1),0,.002f,0,.27f);
        uploadUiBatch(); return;
    }   // the garden journal (renderer_menu.cpp)

    if (visiting()) { buildWalkUi(g); uploadUiBatch(); return; }
    // The "!" signs' clock; words gone a while come back as a "!" when they show again.
    signDt_ = signClock_ >= 0 ? clampf(g.time - signClock_, 0.f, 0.1f) : 0.f;
    signClock_ = g.time;
    for (auto it = signTaps_.begin(); it != signTaps_.end();)
        if (g.time - it->second.lastSeen > 20.f || g.time < it->second.lastSeen) it = signTaps_.erase(it); else ++it;

    // The title: the logo and the tagline, over the table that is about to be chosen.
    if (g.titleAlpha > 0.01f && g.titlePoseOk) {
        b.sprite(g.titlePose, "logo", {0, 0.035f}, 0.30f, tinted({1, 1, 1, 1}, g.titleAlpha));
        b.text(g.titlePose, tr("title.tagline"), {0, -0.128f}, uiText::kTitleLine, tinted({0.52f, 0.80f, 0.74f, 1}, g.titleAlpha), 0, 0.001f,
               uiText::kTitleTrack, uiText::kTitleMaxW);
    }
    // The hint: a slate plaque.
    if (!opt_.desktopPointer && g.hintAlpha > 0.01f && !g.hint.empty() && !(filmClean & 1)) {
        const float lh = uiText::kHintLine, track = uiText::kHintTrack;
        vec2 ts = b.textSize(g.hint, lh, track, uiText::kHintMaxW);
        b.panel(g.hintPose, "panel_slate", {0, 0}, {ts.x + 0.040f, ts.y + 0.026f}, 0.00042f, tinted({1, 1, 1, 0.96f}, g.hintAlpha));
        b.text(g.hintPose, g.hint, {0, 0}, lh, tinted(kChalk, g.hintAlpha), 0, 0.0008f, track, uiText::kHintMaxW);
    }
    // The cards: only while the director has them open (the player's press on GUIDE), fading in and out. The guide is
    // a picture card of one Nuvlet (2026-11-18, docs/PLAYER_PATH_PLAN.md step 5); GUIDE again shows the whole list.
    if (g.phase == Phase::Playing) {
        const float ja = (filmClean & 256) ? 0.f : g.cardShow[int(Card::Journal)], ga = (filmClean & 256) ? 0.f : g.cardShow[int(Card::Guide)];
        // Each card as drawn: its half size goes back to the game (its close button sits in the top right corner).
        g.cardHalf[int(Card::Journal)] = g.cardHalf[int(Card::Guide)] = {0, 0};
        if (ja > 0.01f && !g.journal.empty())
        {
            const vec2 cs = cardText(g.journalPose, g.journal, uiText::kJournalLine, false, smoothstep(0.f, 1.f, ja));
            g.cardHalf[int(Card::Journal)] = {cs.x * 0.5f, cs.y * 0.5f};
        }
        if (ga > 0.01f && g.guideCardOn()) {
            pictureCard(g, g.guidePose, 1.f, g.guideKind(), smoothstep(0.f, 1.f, ga), true, 0.f);
            g.cardHalf[int(Card::Guide)] = {Game::kGuideW * 0.5f, Game::kGuideH * 0.5f};
        } else if (ga > 0.01f && !g.visitors.guide.empty()) {
            const vec2 cs = cardText(g.guidePose, g.visitors.guide, uiText::kGuideLine, true, smoothstep(0.f, 1.f, ga));
            g.cardHalf[int(Card::Guide)] = {cs.x * 0.5f, cs.y * 0.5f};
        }
        for (int c = 0; c < 2; ++c) {
            const float ca = g.cardShow[c];
            if (ca <= 0.01f || g.cardHalf[c].x <= 0) continue;
            UiStyle cs = tinted({1, 1, 1, 1}, smoothstep(0.f, 1.f, ca));
            cs.glow = clampf(g.cardCloseHover[c] * 0.9f + g.cardCloseFlash[c], 0.f, 1.f);
            b.sprite(g.cardCloseAt(c), "ic_close", {0, 0}, 0.022f, cs, 0.0006f - std::max(g.cardClosePress[c].sink, 0.003f * g.cardCloseFlash[c]));
        }
        if (g.wish.sp >= 0 && !(filmClean & 256)) pictureCard(g, g.wishPose(), Game::kWishScale, g.wish.sp, smoothstep(0.f, 1.f, g.wish.appear), false, g.wish.compact);
        struct Board { float x, y, z, w, h; };
        std::vector<Board> boards;   // this frame's chips and signs as the player sees them: a later sign steps up clear of them
        // One look for every sign in the garden (2026-11-19 polish): an opaque slate board with a brass edge line, its
        // picture at the left, the words in warm brass (something to do) or chalk (how things stand), large enough to read
        // at arm's length, wrapping onto a second line past about 20 cm.
        // side (2026-11-20, Justin: "the notification text on top of the creatures blocks so they are hard to view"): the
        // board stands beside the thing it is about, toward the garden's middle, at its height, with a dotted leader to
        // it, so the creature itself is never covered.
        auto sign = [&](const Pose& f, const char* pic, const std::string& words, bool action, float sc = 1.f, const vec3* aim = nullptr,
                        bool side = false) {
            if (words.empty() || (filmClean & 2)) return;
            if (pic && !uiSrc_->sprite(pic)) pic = nullptr;
            std::string said = words;
            if (side) {
                // Two short lines (Codex review 2026-11-20): what it wants, then what to do. "TO STAY, POTTLE WANTS SHADE:
                // SET THE UMBRELLA IN THE RING" reads "POTTLE WANTS SHADE" over "SET THE UMBRELLA IN THE RING".
                const std::string stay = "TO STAY, ";
                if (said.compare(0, stay.size(), stay) == 0) said = said.substr(stay.size());
                const size_t colon = said.find(": ");
                if (colon != std::string::npos) said = said.substr(0, colon) + "\n" + said.substr(colon + 2);
            }
            sc *= clampf(length(f.p - uiEye_) / 0.55f, 1.f, 1.6f);   // a far sign grows, so its words never read smaller than a near one's
            const float lh = uiText::kNoteLine * 2.0f * sc, maxW = (side ? 0.17f : 0.17f) * sc;
            const vec2 ts = b.textSize(said, lh, uiText::kNoteTrack, maxW);
            const float pw = pic ? 0.032f * sc : 0.f, pad = 0.008f * sc, gap = pic ? 0.007f * sc : 0.f;
            const float W = pad + pw + gap + ts.x + pad, H = std::max(pw, ts.y) + pad * 1.6f;
            // Near the garden's left or right side the board leans in toward the middle, so it stays in view.
            const float u = clampf(g.worldToSim(f.p).x / std::max(g.sim.width(), 0.01f) * 2.f - 1.f, -1.f, 1.f);
            const float ox = side ? (u > 0 ? -1.f : 1.f) * (W * 0.5f + 0.034f * sc)
                                  : -(u > 0 ? 1.f : -1.f) * clampf((std::fabs(u) - 0.25f) / 0.60f, 0.f, 1.f) * W * 0.5f;
            // Compared as the player sees them (sizes over distance), so boards at different depths do not touch either.
            const vec3 L = f.q.conj().rotate(f.p - uiEye_);
            const float dz = std::max(std::fabs(L.z), 0.10f);
            const float ax = (L.x + ox) / dz, aw = W / dz, ah = H / dz;
            float ay = L.y / dz;
            for (int pass = 0; pass < 6; ++pass) {
                bool moved = false;
                for (const Board& o : boards)
                    if (std::fabs(ax - o.x) < (aw + o.w) * 0.5f + 0.020f && std::fabs(ay - o.y) < (ah + o.h) * 0.5f + 0.012f) {
                        ay = o.y + (ah + o.h) * 0.5f + 0.012f;
                        moved = true;
                    }
                if (!moved) break;
            }
            boards.push_back({ax, ay, dz, aw, ah});
            const float oy = ay * dz - L.y;
            // Drawn over the scene (2026-11-19 polish): a sign floats above the garden, so a parasol or a tree in front
            // must not cut through its words.
            const int v0 = int(b.v.size());
            b.panel(f, "panel_slate", {ox, oy}, {W, H}, 0.00018f * sc, tinted({1, 1, 1, 1.f}, 1.f), -0.0004f);
            b.rect(f, {ox, oy - H * 0.5f + 0.0012f * sc}, {W - 0.010f * sc, 0.0007f * sc}, tinted(kBrass, 0.55f), 0.0002f);
            if (pic) b.sprite(f, pic, {ox - W * 0.5f + pad + pw * 0.5f, oy}, pw, tinted({1, 1, 1, 1}, 1.f), 0.f);
            const vec4 kSignBrass(0.93f, 0.76f, 0.46f, 1), kSignChalk(0.95f, 0.92f, 0.86f, 1);
            b.text(f, said, {ox - W * 0.5f + pad + pw + gap, oy}, lh, tinted(action ? kSignBrass : kSignChalk, 1.f), -1, 0.0008f, uiText::kNoteTrack, maxW);
            if (int(b.v.size()) > v0) uiTop_.push_back({v0, int(b.v.size()) - v0});
            // A sign about one thing on the ground (a sick plant): a dotted line of soft light from its lower edge down
            // to it, drawn in the scene (so whatever stands in front still hides it), drifting toward the thing.
            if (aim) {
                const vec3 t = f.q.conj().rotate(*aim - f.p);
                // From the board's edge nearest the thing (its inner side for a side board, its lower edge otherwise).
                const vec3 s0 = side ? vec3{ox - (ox > 0 ? 1.f : -1.f) * W * 0.5f, oy, 0.f} : vec3{ox - W * 0.25f, oy - H * 0.5f, 0.f};
                for (int q = 1; q < 8; ++q) {
                    float k = (float(q) + std::fmod(g.time * 1.2f, 1.f)) / 8.f;
                    const vec3 p = s0 + (t - s0) * k;
                    if (side) b.sprite(f, "glow", {p.x, p.y}, 0.0110f * sc, tinted({0.92f, 0.97f, 1.0f, 1.0f * std::sin(kPi * k)}, 1.f), p.z);   // cool, against a warm glow
                    else b.sprite(f, "glow", {p.x, p.y}, 0.0090f * sc, tinted({1.0f, 0.86f, 0.55f, 1.0f * std::sin(kPi * k)}, 1.f), p.z);
                }
            }
        };
        // In XR a held stone crosses the rim. The desktop HUD gives the mouse action instead.
        if (!opt_.desktopPointer) {
            for (int h = 0; h < 2; ++h) {
                const int hp = g.heldProp[h];
                if (hp < 0 || hp >= int(g.world.props.size()) || !isMess(g.world.props[size_t(hp)].variant)) continue;
                const Prop& p = g.world.props[size_t(hp)];
                const float W = g.sim.width(), D = g.sim.depth();
                const vec2 e = {clampf(p.p.x, 0.f, W), clampf(p.p.z, 0.f, D)};
                const float dl = e.x, dr = W - e.x, df = e.y, dn = D - e.y, m = std::min(std::min(dl, dr), std::min(df, dn));
                const vec2 edge = m == dl ? vec2{-0.02f, e.y} : m == dr ? vec2{W + 0.02f, e.y} : m == df ? vec2{e.x, -0.02f} : vec2{e.x, D + 0.02f};
                const bool past = p.p.x < -0.05f || p.p.z < -0.05f || p.p.x > W + 0.05f || p.p.z > D + 0.05f;
                const Pose f{g.simToWorld({edge.x, g.rimTop() + 0.055f, edge.y}), g.dock().q};
                sign(f, nullptr, tr(past ? "mess.drop.now" : "mess.drop"), !past, 1.15f);
            }
        }
        // A held obstacle still takes priority, but the Mac HUD's unlock notice doesn't cover the plot.
        const bool signsQuiet = g.signsQuiet(!opt_.desktopPointer);
        // Level 9: where to dig the pond (the basin the garden's growth uncovered), until the first pond holds water.
        if (g.levelsOn && g.basinAt.x > 0 && g.progress.seed(int(SeedKind::Reed)) && !(g.progress.beats & 2u) && !signsQuiet) {
            const float bx = clampf(g.basinAt.x, 0.f, g.sim.width()), bz = clampf(g.basinAt.y, 0.f, g.sim.depth());
            const bool seeping = g.sim.waterAt(bx, bz) > 0.0005f;
            const Pose f{g.simToWorld({bx, g.sim.sandAt(bx, bz) + 0.055f, bz}), g.dock().q};
            if (signTap(g, f, tr(seeping ? "pond.fill" : "pond.dig"))) sign(f, "pic_land", tr(seeping ? "pond.fill" : "pond.dig"), !seeping);
        }
        // The scripted sick bed (level 7): a sign over the plant until the Ladybird has visited.
        bool sickUp = false;   // while it shows, it is the one instruction: a waiting wisp's sign holds back
        if (g.levelsOn && !signsQuiet) {
            const Species lady = speciesByKey("beetle");
            for (const Decor& d : g.world.decor) {
                if (d.state != 0 || d.health != 1 || lady == kNoSpecies) continue;
                const float baseY = g.world.decorBaseY(g.sim, d);
                const Pose f{g.simToWorld({d.x + 0.07f, baseY + 0.075f, d.z}), g.dock().q};   // above and beside it, never over it
                bool coming = false;
                for (const Visitor& v : g.visitors.list) coming |= v.sp == lady && v.state != Visitor::Watch && v.state != Visitor::Leaving;
                const char* pics[3];
                const vec3 plant = g.simToWorld({d.x, baseY + 0.022f, d.z});
                const std::string sickWords = tr(!g.visitors.keepSick ? "sick.water" : coming ? "sick.coming" : "trace.sick");
                if (signTap(g, f, sickWords)) sign(f, wantPictures(lady, false, pics) > 0 ? pics[0] : nullptr, sickWords, !g.visitors.keepSick, 1.f, &plant);
                sickUp = true;
                break;   // one
            }
        }
        // Over a hungry guest's ring: what it eats, and how to give it.
        for (const Visitor& v : g.visitors.list) {
            if (signsQuiet || sickUp) break;   // the sick bed's sign is the one instruction while it shows (NOTES keeps the rest)
            if (v.sp == g.cnote.sp) continue;   // its page is open beside it: that says it
            const bool hungry = !g.feedLabel(v).empty();
            const std::string home = hungry ? std::string() : g.homeLabel(v);
            const std::string friendW = hungry || !home.empty() ? std::string() : g.friendLabel(v);
            std::string words = hungry ? g.feedLabel(v) : !home.empty() ? home : friendW;
            if (words.empty()) continue;
#if defined(__APPLE__)
            if (opt_.desktopPointer) words = macControlPrompt(macGardenInstruction(words), desktopGamepad_);
#endif
            // Beside it, at its height (2026-11-20: over its head, the board hid it): its food's picture, then one line of
            // what to do, and a dotted leader to its middle.
            const float hx = clampf(v.p.x, 0.f, g.sim.width()), hz = clampf(v.p.z, 0.f, g.sim.depth());
            const float ground = std::max(v.p.y, g.sim.sandAt(hx, hz)), ht = speciesDef(v.sp).height * v.size;
            const Pose f{g.simToWorld({v.p.x, ground + ht + 0.012f, v.p.z}), g.dock().q};
            const vec3 body = g.simToWorld({v.p.x, ground + 0.004f, v.p.z});   // the leader ends at its feet
            const Meal meal = mealOf(v.sp);
            const char* pic = meal == Meal::Soil ? "pic_land" : meal == Meal::Seed ? "pic_grow" : meal == Meal::Berry ? "seed_berry" : "mood_hungry";
            if (!uiSrc_->sprite(pic)) pic = "mood_hungry";
            if (!hungry && !home.empty()) {
                const char* pics[3];
                pic = wantPictures(v.sp, true, pics) > 0 ? pics[0] : "home_lantern";
            } else if (!friendW.empty()) {
                pic = "hands_gentle";
            }
            if (signTap(g, f, words)) sign(f, pic, words, true, 1.f, &body, true);
        }
        // A waiting wisp whose want is met but whose time has not come: one line over it ("COMES AT NIGHT").
        if (!signsQuiet)
            for (const Visitor& v : g.visitors.list) {
                if (v.state != Visitor::Watch || v.glide < 1 || v.sp >= g.visitors.lureMet.size() || !g.visitors.lureMet[v.sp]) continue;
                if (v.sp == g.cnote.sp) continue;
                const std::string w = g.waitLabel(v.sp);
                if (w.empty()) continue;
                if (!boards.empty() || g.traceShown() >= 0) break;   // one instruction at a time: a sign asking for something comes first
                bool sealed = false;   // its arrival seal is up: that says it for now
                for (const Game::Seal& sl : g.seals) sealed |= sl.sp == v.sp && sl.alpha > 0.05f;
                if (sealed) continue;
                const char* pic = whenPicture(v.sp);
                const float ht = speciesDef(v.sp).height * v.size;
                const Pose f{g.simToWorld(v.p + vec3(0, ht + 0.012f, 0)), g.dock().q};
                const vec3 body = g.simToWorld(v.p + vec3(0, 0.004f, 0));
                if (signTap(g, f, w)) sign(f, pic, w, false, 0.9f, &body, true);
            }
        // A Scuttlebug with no burrow yet (the older critters, 2026-11-28): what it needs to stay, on a "!" over it.
        if (!signsQuiet && g.layout == Layout::Garden)
            for (const Critter& c : g.creatures.list) {
                if (c.hasHome) continue;
                const Pose f{g.simToWorld(c.p + vec3(0, 0.030f, 0)), g.dock().q};
                const vec3 body = g.simToWorld(c.p + vec3(0, 0.004f, 0));
                const std::string w = trf("home.crab", {tr("species.scuttlebug"), tr("scuttlebug.want.burrow")});
                if (signTap(g, f, w)) sign(f, "need_rock", w, true, 1.f, &body, true);
                break;   // one at a time
            }
        // Under a waiting wisp's ring: what it wants there, as a picture, and the words for what to do.
        const int shownSign = signsQuiet ? -1 : g.traceShown();
        for (size_t vi = 0; vi < g.visitors.list.size(); ++vi) {
            const Visitor& v = g.visitors.list[vi];
            if (int(vi) != shownSign || sickUp) continue;
            if (v.target.x <= 0 && v.target.y <= 0) continue;
            const float tx = clampf(v.target.x, 0.f, g.sim.width()), tz = clampf(v.target.y, 0.f, g.sim.depth());
            const Pose f{g.simToWorld({tx, g.sim.sandAt(tx, tz) + 0.040f, tz}), g.dock().q};
            const char* pics[3];
            const int n = wantPictures(v.sp, false, pics);
            std::string words = g.traceLabel(v.sp);
#if defined(__APPLE__)
            if (opt_.desktopPointer && v.sp == speciesByKey("worm") && words == tr("trace.water"))
                words = tr("mac.trace.water");
#endif
            // Its want's picture at the left, the words after it: brass when it can be done now, chalk when it waits for a level.
            if (signTap(g, f, words)) sign(f, n > 0 ? pics[0] : nullptr, words, !g.traceLocked(v.sp));
        }
        // XP as it comes: a small brass number rising where it happened (docs/LEVELS.md section 2.3).
        for (const Progress::Pop& pp : g.progress.pops) {
            if (pp.t <= 0 || g.lesson.introShow > 0.01f || (filmClean & 8)) continue;   // still waiting its turn; nothing over the intro card
            const float a = smoothstep(0.f, 0.08f, pp.t) * (1.f - smoothstep(1.3f, 1.8f, pp.t));
            const float s = pp.t < 0.10f ? 0.8f + 3.2f * pp.t : pp.t < 0.20f ? 1.12f - 1.2f * (pp.t - 0.10f) : 1.f;
            Pose f{pp.at + g.tablePose.q.rotate({0, 0.020f * smoothstep(0.f, 0.7f, pp.t), 0}) + g.dock().q.rotate({0.040f, 0.010f, 0}), g.dock().q};   // beside what earned it, never over a face
            const std::string txt = "+" + std::to_string(pp.amount) + " XP";
            const float lh = uiText::kNoteLine * 3.0f * s;
            const vec2 ts = b.textSize(txt, lh, uiText::kNoteTrack, 1.f);
            const float cw = ts.x + 0.014f * s, chh = ts.y + 0.009f * s;
            {   // clear of the signs, as the player sees them: the chip is brief, so it moves, never a sign
                const vec3 L = f.q.conj().rotate(f.p - uiEye_);
                const float dz = std::max(std::fabs(L.z), 0.10f), ax = L.x / dz, aw = cw / dz, ah = chh / dz;
                float ay = L.y / dz;
                for (int pass = 0; pass < 4; ++pass) {
                    bool moved = false;
                    for (const Board& o : boards)
                        if (std::fabs(ax - o.x) < (aw + o.w) * 0.5f + 0.010f && std::fabs(ay - o.y) < (ah + o.h) * 0.5f + 0.008f) {
                            ay = o.y - (ah + o.h) * 0.5f - 0.008f;   // below it, nearer what earned it
                            moved = true;
                        }
                    if (!moved) break;
                }
                f.p = f.p + f.q.rotate({0, ay * dz - L.y, 0});
            }
            b.panel(f, "panel_slate", {0, 0}, {cw, chh}, 0.00018f, tinted({1, 1, 1, 1.f}, a), -0.0004f);
            b.rect(f, {0, -chh * 0.5f + 0.0012f}, {cw - 0.010f, 0.0007f}, tinted(kBrass, 0.55f * a), 0.0002f);
            b.text(f, txt, {0, 0}, lh, tinted({0.93f, 0.76f, 0.46f, 1.f}, a), 0, 0.0008f, uiText::kNoteTrack);
        }
        buildLevelPlaque(g);
        buildCornerKnobs(g);
        // The level-up card: the medal (the new level), what it opened, and smaller, what the next level opens.
        if (!opt_.desktopPointer && g.levelCardShow > 0.01f) {
            const float a = smoothstep(0.f, 1.f, g.levelCardShow);
            const Pose& f = g.levelCardPose;
            const float pop = g.cardT_ >= 0 ? 1.f + 0.06f * std::sin(std::min(g.cardT_, 0.25f) / 0.25f * kPi) : 1.f;
            const vec4 cBrass(0.93f, 0.76f, 0.46f, 1), cChalk(0.95f, 0.92f, 0.86f, 1);
            b.panel(f, "panel_slate", {0, 0}, {0.270f * pop, 0.215f * pop}, 0.00040f, tinted({1, 1, 1, 1.f}, a), 0);
            b.rect(f, {0, 0.058f}, {0.200f, 0.0007f}, tinted(kBrass, 0.40f * a), 0.0008f);
            b.text(f, trf("level.up", {std::to_string(g.progress.level)}), {0, 0.080f}, uiText::kNoteLine * 3.4f, tinted(cBrass, a), 0, 0.0008f, uiText::kNoteTrack);
            for (const Game::CardPic& cp : g.levelPics) {
                const char* pic = Game::unlockPicture(cp.u);
                if (cp.u.type != Unlock::Kind && pic && uiSrc_->sprite(pic)) b.sprite(f, pic, cp.c, cp.size, tinted({1, 1, 1, 1}, a), 0.0008f);
                else b.panel(f, "panel_wood", cp.c, {cp.size, cp.size * 1.1f}, 0.00022f, tinted({1, 1, 1, 1}, a), 0.0004f);   // a Nuvlet stands here
                b.text(f, Game::unlockName(cp.u), {cp.c.x, cp.c.y - cp.size * 0.5f - 0.012f}, uiText::kNoteLine * 1.8f, tinted(cChalk, a), 0, 0.0008f,
                       uiText::kNoteTrack, 0.080f);
            }
            const bool kuroFoot = g.kuro.levelFooterFor == g.progress.level && !g.kuro.levelFooterText.empty();
            if (kuroFoot) {
                if (uiSrc_->sprite("jr_paw_full")) b.sprite(f, "jr_paw_full", {-0.116f, -0.031f}, 0.014f, tinted(cBrass, 0.85f * a), 0.0008f);
                const std::string& footer = g.kuro.levelFooterText;
                const float lh = b.fitLine(footer, {0.224f, 0.025f}, uiText::kNoteLine * 2.0f, 0.0002f);
                b.text(f, footer, {0.008f, -0.031f}, lh, tinted({0.97f, 0.88f, 0.68f, 1.f}, a), 0, 0.0008f, 0.0002f, 0.224f);
            } else {
                const std::string doKey = "level.do." + std::to_string(g.progress.level);
                const std::string doText = tr(doKey.c_str());
                if (doText != doKey) b.text(f, doText, {0, -0.030f}, uiText::kNoteLine * 2.3f, tinted(cBrass, a), 0, 0.0008f, uiText::kNoteTrack, 0.25f);
            }
            b.rect(f, {0, -0.047f}, {0.240f, 0.0006f}, tinted(kBrass, 0.45f * a), 0.0008f);
            b.text(f, trf("level.nextn", {std::to_string(g.progress.level + 1)}), {-0.088f, -0.070f}, uiText::kNoteLine * 1.7f, tinted(cChalk, 0.85f * a), 0, 0.0008f,
                   uiText::kNoteTrack, 0.08f);
            for (const Game::CardPic& cp : g.nextPics) {
                const char* pic = Game::unlockPicture(cp.u);
                if (cp.u.type != Unlock::Kind && pic && uiSrc_->sprite(pic)) b.sprite(f, pic, cp.c, cp.size, tinted({0.80f, 0.80f, 0.80f, 1}, a), 0.0008f);
                else b.panel(f, "panel_wood", cp.c, {cp.size, cp.size * 1.1f}, 0.00016f, tinted({1, 1, 1, 1}, a), 0.0004f);
                b.text(f, Game::unlockName(cp.u), {cp.c.x, cp.c.y - cp.size * 0.5f - 0.010f}, uiText::kNoteLine * 1.6f, tinted(cChalk, 0.85f * a), 0, 0.0008f,
                       uiText::kNoteTrack, 0.075f);
            }
        }
        // Lantern Night's credits: a slate card by the basket, 26 s in, for twenty seconds.
        if (g.finaleT > 26.f && !(filmClean & 256)) {
            const float a = smoothstep(26.f, 28.f, g.finaleT) * (1.f - smoothstep(44.f, 47.f, g.finaleT));
            if (a > 0.01f) {
                const std::string credits = std::string(tr("credits.title")) + "\n\n" + tr("credits.thanks") + "\n" + tr("credits.open");
                cardText(g.guidePose, credits, uiText::kGuideLine, true, a);
            }
        }
        // Kuro on the far corner stone (in passthrough; the cozy room draws his 3D sill body) and his parchment card.
        // (With his model in, his 3D body sits there instead: buildSkinFrame.)
        if (g.phase == Phase::Playing && g.kuro.cornerAppear > 0.01f && !g.roomShown() && !g.kuroModelShown() && uiSrc_->sprite("jr_kuro_lie")) {
            const float ca = smoothstep(0.f, 1.f, g.kuro.cornerAppear);
            const float breathe = 1.f + 0.012f * std::sin(g.time * 1.7f);
            const float sitA = smoothstep(0.f, 1.f, g.kuro.sit);
            const float lieA = 1.f - sitA;
            const Pose& kp = g.kuro.catPose;
            b.sprite(kp, "glow", {0.f, 0.025f}, 0.105f, tinted({1.0f, 0.85f, 0.55f, 0.22f}, ca), -0.004f);
            if (lieA > 0.01f) {
                const float kw = 0.088f, kh = kw * 436.f / 686.f;
                b.sprite(kp, "jr_kuro_lie", {0.f, kh * 0.5f * breathe}, kw * (2.f - breathe), tinted({1, 1, 1, 1}, ca * lieA), 0.f);
            }
            if (sitA > 0.01f && uiSrc_->sprite("jr_kuro_sit")) {
                const float kw = 0.072f, kh = kw * 686.f / 540.f;
                b.sprite(kp, "jr_kuro_sit", {0.f, kh * 0.5f * breathe}, kw * (2.f - breathe), tinted({1, 1, 1, 1}, ca * sitA), 0.0005f);
                // Talking: his open-mouthed picture over it as loud as his voice is (only the mouth differs).
                if (g.kuro.mouth > 0.02f && uiSrc_->sprite("jr_kuro_talk"))
                    b.sprite(kp, "jr_kuro_talk", {0.f, kh * 0.5f * breathe}, kw * (2.f - breathe), tinted({1, 1, 1, 1}, ca * sitA * std::min(1.f, g.kuro.mouth * 1.4f)), 0.0007f);
            }
        }
        if (g.kuro.show > 0.01f && !g.kuro.text.empty() && !(filmClean & 4)) {
            const float a = smoothstep(0.f, 1.f, g.kuro.show);
            const float s = g.kuro.cardScale;
            const Pose& cf = g.kuro.cardPose;
            const float W = 0.360f * s, H = 0.082f * s;
            const vec4 cLeather(0.20f, 0.14f, 0.10f, 0.97f), cParch(0.95f, 0.91f, 0.83f, 0.98f), cInk(0.10f, 0.07f, 0.05f, 1.f);
            b.sprite(cf, "glow", {0.f, -0.006f * s}, W * 1.15f, tinted({0.05f, 0.04f, 0.03f, 0.34f}, a), -0.004f);
            b.rect(cf, {0, 0}, {W + 0.007f * s, H + 0.007f * s}, tinted(cLeather, a), -0.0006f);
            b.rect(cf, {0, 0}, {W, H}, tinted(cParch, a), 0.f);
            b.rect(cf, {0, H * 0.5f - 0.004f * s}, {W - 0.016f * s, 0.0009f * s}, tinted(kBrass, 0.72f * a), 0.0004f);
            b.rect(cf, {0, -H * 0.5f + 0.004f * s}, {W - 0.016f * s, 0.0009f * s}, tinted(kBrass, 0.72f * a), 0.0004f);
            if (uiSrc_->sprite("jr_kuro_sit")) {
                b.sprite(cf, "jr_kuro_sit", {-W * 0.5f + 0.026f * s, -0.002f * s}, 0.040f * s, tinted({1, 1, 1, 1}, a), 0.0006f);
                if (g.kuro.mouth > 0.02f && uiSrc_->sprite("jr_kuro_talk"))   // the portrait talks too
                    b.sprite(cf, "jr_kuro_talk", {-W * 0.5f + 0.026f * s, -0.002f * s}, 0.040f * s, tinted({1, 1, 1, 1}, a * std::min(1.f, g.kuro.mouth * 1.4f)), 0.0007f);
            }
            if (uiSrc_->sprite("jr_paw_full"))
                b.sprite(cf, "jr_paw_full", {W * 0.5f - 0.015f * s, -H * 0.5f + 0.014f * s}, 0.013f * s, tinted(kBrass, 0.52f * a), 0.0006f);
            const float textRoomW = W - 0.080f * s, textRoomH = H - 0.020f * s;
#if defined(__APPLE__)
            // Game clears the key when a line ends; the visible card keeps its caption while fading.
            if (opt_.desktopPointer && !g.kuro.key.empty()) desktopKuroKey_ = g.kuro.key;
            const std::string& caption = opt_.desktopPointer
                ? macControlPrompt(macGardenCaption(desktopKuroKey_, g.kuro.text), desktopGamepad_) : g.kuro.text;
#else
            const std::string& caption = g.kuro.text;
#endif
            const float lh = b.fitLine(caption, {textRoomW, textRoomH}, 0.0155f * s, 0.0002f);
            b.text(cf, caption, {0.012f * s, 0.f}, lh, tinted(cInk, a), 0, 0.0008f, 0.0002f, textRoomW);
            // Pokeable close mark (top-right).
            const vec2 closeAt{0.164f * s, 0.027f * s};
            UiStyle closeSt = tinted({0.35f + 0.45f * g.kuro.closeHover, 0.28f + 0.35f * g.kuro.closeHover, 0.22f + 0.20f * g.kuro.closeHover, 0.90f}, a);
            closeSt.glow = g.kuro.closeHover;
            if (uiSrc_->sprite("ic_close")) b.sprite(cf, "ic_close", closeAt, 0.018f * s, closeSt, 0.0010f);
        }
        if (!opt_.desktopPointer && !g.gardenHover.empty()) {
            using namespace uiText;
            const vec3 pos = g.simToWorld(g.gardenHoverAt + vec3(0,.056f,0));
            const Pose card{pos, g.dock().q};
            const float line = kNoteLine*1.65f;
            const vec2 size = b.textSize(g.gardenHover,line,kNoteTrack,.15f);
            b.panel(card,"panel_slate",{0,0},{size.x+.014f,size.y+.008f},.00016f,tinted({1,1,1,1},.94f),0.f);
            b.text(card,g.gardenHover,{0,0},line,tinted(g.gardenHoverThirsty ? vec4(.57f,.85f,1,1) : vec4(1,.97f,.85f,1),1.f),0,.0005f,kNoteTrack,.15f);
        }
        // A seed held over ground that does not suit it: a small picture of the ground it wants, over the spot (step 2).
        for (int h = 0; h < 2; ++h) {
            if (g.pinchSeed[h] < 0 || !g.seedAim[h].valid || g.seedAim[h].suits) continue;
            const char* want = "need_burrow";
            switch (SeedKind(g.pinchSeed[h])) {
                case SeedKind::Cactus: want = "need_nest"; break;
                case SeedKind::Frostbloom: want = "need_snow"; break;
                case SeedKind::Reed: case SeedKind::Bamboo: want = "need_reed"; break;
                case SeedKind::Lotus: case SeedKind::Rice: want = "need_pond"; break;
                default: break;
            }
            const Pose f{g.simToWorld(g.seedAim[h].p + vec3(0, 0.045f, 0)), g.dock().q};
            b.panel(f, "panel_slate", {0, 0}, {0.040f, 0.030f}, 0.00016f, tinted({1, 1, 1, 0.92f}, 1.f), 0.f);
            b.sprite(f, want, {0, 0}, 0.034f, tinted({1, 1, 1, 1}, 1.f), 0.0004f);
            if (g.layout == Layout::Garden && !g.lesson.active()) {
                const char* recipe = tr(seedInfo(g.pinchSeed[h]).needs);
                const float line = uiText::kNoteLine*1.5f;
                const vec2 size = b.textSize(recipe,line,uiText::kNoteTrack,.14f);
                const vec2 label{0,-.020f-size.y*.5f};
                b.panel(f,"panel_slate",label,{size.x+.010f,size.y+.005f},.00015f,tinted({1,1,1,1},.94f));
                b.text(f,recipe,label,line,tinted({1,.93f,.77f,1},1.f),0,.0005f,uiText::kNoteTrack,.14f);
            }
        }
        // Arrival seals: a round frame round the little figure, and what drew it under it.
        for (const Game::Seal& sl : g.seals) {
            if (sl.alpha < 0.02f) continue;
            const Pose f{g.simToWorld(sl.at), g.dock().q};
            b.sprite(f, "glow", {0, 0.004f}, 0.090f, tinted({1.0f, 0.82f, 0.45f, 0.38f}, sl.alpha), -0.004f);
            const char* pics[3];
            const int n = std::min(wantPictures(sl.sp, false, pics), 2);
            if (n > 0) {
                const float pw = 0.030f, W = 0.012f + float(n) * pw + float(n - 1) * 0.004f, H = pw + 0.010f;
                const vec2 c{0, -0.038f};
                b.panel(f, "panel_slate", c, {W, H}, 0.00018f, tinted({1, 1, 1, 1}, sl.alpha), -0.0004f);
                b.rect(f, {c.x, c.y - H * 0.5f + 0.0012f}, {W - 0.010f, 0.0007f}, tinted(kBrass, 0.55f * sl.alpha), 0.0002f);
                for (int q = 0; q < n; ++q)
                    b.sprite(f, pics[q], {c.x + (float(q) - (n - 1) * 0.5f) * (pw + 0.004f), c.y}, pw, tinted({1, 1, 1, 1}, sl.alpha), 0.f);
            }
        }
        // The want bubble: over a Nuvlet the player leans in and looks at.
        // (Not while a sign is up: one thing to read at a time, and the sign says what to do.)
        if (g.bubbleShow > 0.02f && boards.empty() && g.bubbleVisitor >= 0 && g.bubbleVisitor < int(g.visitors.list.size())) {
            const Visitor& v = g.visitors.list[size_t(g.bubbleVisitor)];
            const float a = smoothstep(0.f, 1.f, g.bubbleShow);
            const float hgt = speciesDef(v.sp).height * v.size;
            const Pose f{g.simToWorld(v.p + vec3(0, hgt * 1.25f + 0.028f, 0)), g.dock().q};
            const char* pics[3];
            const bool stayRow = v.spirit < 0.5f;
            const int n = wantPictures(v.sp, stayRow, pics);
            const bool met = size_t(v.sp) < g.visitors.stayMet.size() && g.visitors.stayMet[v.sp];
            const bool hungry = !v.resident && !v.fed && g.visitors.needFood && v.spirit < 0.5f;
            const float w = 0.030f * float(std::max(n, 1) + (hungry ? 1 : 0)) + 0.016f;
            b.panel(f, "panel_slate", {0, 0}, {w, 0.034f}, 0.00020f, tinted({1, 1, 1, 0.95f}, a), 0.f);
            b.sprite(f, "glow", {-0.004f, -0.025f}, 0.008f, tinted({0.9f, 0.9f, 0.9f, 0.8f}, a), 0.0002f);
            b.sprite(f, "glow", {-0.008f, -0.033f}, 0.005f, tinted({0.9f, 0.9f, 0.9f, 0.7f}, a), 0.0002f);
            for (int q = 0; q < n; ++q) {
                const vec2 c{(q - (n - 1) * 0.5f) * 0.030f, 0.f};
                b.sprite(f, pics[q], c, 0.027f, tinted(met || v.resident ? vec4(1, 1, 1, 1) : vec4(0.75f, 0.75f, 0.75f, 1), a), 0.0004f);
                if (met || v.resident) b.sprite(f, "ic_confirm", {c.x + 0.011f, c.y + 0.007f}, 0.009f, tinted({1, 1, 1, 1}, a), 0.0006f);
            }
            if (hungry) b.sprite(f, "mood_hungry", {(n - (n - 1) * 0.5f) * 0.030f, 0.f}, 0.024f, tinted({1, 1, 1, 1}, a), 0.0004f);
        }
    }
    // The basket's handle, its page tabs while it is open, and the two turn arrows (2026-11-18: no bench). Round buttons,
    // each a picture in a brass ring, with its word small under it; the open page's tab lit teal.
    if (!opt_.desktopPointer && g.phase != Phase::Placing && !g.menu.empty() && !(filmClean & 128)) {
        const float appear = clampf(g.wallRise * 1.5f, 0.f, 1.f);
        for (const MenuButton& m : g.menu) {
            if (!m.shown) continue;
            const Pose p = g.menuWorld(m);
            const float press = std::max(m.press.sink, 0.0042f * m.flash);
            const float tabA = m.action == MenuButton::Wrist ? smoothstep(0.f, 1.f, g.wristAppear)
                             : m.action == MenuButton::Notes ? appear
                             : m.action == MenuButton::PropsFan ? smoothstep(0.6f, 1.f, g.fanAppear)
                             : m.action == MenuButton::NotesGuide ? smoothstep(0.5f, 1.f, g.notesAppear)
                             : (m.action == MenuButton::Basket || m.action == MenuButton::TurnLeft || m.action == MenuButton::TurnRight)
                                   ? appear : appear * smoothstep(0.5f, 1.f, g.basketAppear);
            const float dim = m.closed ? 0.46f : 1.f;
            UiStyle st = tinted({dim, dim, dim, 1}, tabA);
            st.sel = m.active ? 1.f : 0.f;
            st.glow = clampf(m.hover * (m.closed ? 0.35f : 0.9f) + m.flash, 0.f, 1.f);
            const float d = 2.f * m.r;
            if (m.action == MenuButton::TurnLeft || m.action == MenuButton::TurnRight) {
                b.sprite(p, "ic_back", {0, 0}, m.action == MenuButton::TurnRight ? -d : d, st, -press);
                continue;
            }
            if (m.action == MenuButton::NotesGuide || m.action == MenuButton::NotesClose) continue;   // drawn with the NOTES list, on top of it
            if (m.action == MenuButton::PropsMore) {   // an arrow pointing on, its word under it
                b.sprite(p, "ic_back", {0, 0}, -d, st, -press);
                b.text(p, m.label, {0, -m.r - 0.006f}, uiText::kNoteLine * 1.3f, tinted(kChalk, tabA), 0, 0.0006f - press, uiText::kNoteTrack);
                continue;
            }
            const char* pic = "ic_info";
            switch (m.action) {
                case MenuButton::Basket: case MenuButton::Wrist: pic = "ic_journal"; break;
                case MenuButton::Move: pic = "hands_gentle"; break;
                case MenuButton::Notes: pic = "jr_ic_notes"; break;   // (2026-11-22: a lantern, under the post's own lantern, read wrong)
                case MenuButton::NotesGuide: pic = "ic_info"; break;
                case MenuButton::PropsMore: pic = "ic_back"; break;
                case MenuButton::PropsFan: pic = "home_hut"; break;
                case MenuButton::Tools: pic = "pic_land"; break;
                case MenuButton::Seeds: pic = "pic_grow"; break;
                case MenuButton::AddProp: pic = "home_hut"; break;
                case MenuButton::Guide: pic = "ic_info"; break;
                case MenuButton::Places: pic = "home_boat"; break;
                case MenuButton::Visit: pic = "pic_come"; break;
                case MenuButton::Settings: pic = "ic_settings"; break;
                default: break;
            }
            if (!uiSrc_->sprite(pic)) pic = "glow";
            if (m.action == MenuButton::Basket || m.action == MenuButton::Wrist) {
                // (2026-11-20) The MENU button: a plain picture button with its word, and a warm halo so it reads from
                // across the table (it was a faint glow on the basket's ear, and Justin found no menu at all).
                b.sprite(p, "glow", {0, 0}, d * 2.0f, tinted({1.0f, 0.86f, 0.55f, 0.22f + 0.40f * st.glow}, tabA), -0.0006f - press);
                // Until the menu has been opened once: what is in it, and (with bare hands) the palm-up way in.
                const bool handsFree = !g.holding(0) && !g.holding(1);
                if (m.action == MenuButton::Basket && !g.menuTaught && !g.lesson.active() && g.lesson.introShow < 0.01f && !g.basketOpen && handsFree &&
                    g.fanAppear < 0.05f &&   // (not while the basket's fan is up: one thing at a time)
                    (!g.levelsOn || g.progress.level >= 2)) {   // level 1 is clearing by hand: nothing in the menu yet
                    using namespace uiText;
                    const float pulse = 0.75f + 0.25f * std::sin(g.time * 3.f);
                    const std::string t = tr(g.handBare[0] || g.handBare[1] ? "menu.teach.hands" : "menu.teach");
                    // Square to the player, beside the button toward the middle (2026-11-22: above it, the lantern post's
                    // lantern hid it; Codex review before that: tilted with the button, it read cramped).
                    const float maxW = 0.150f, lh = kNoteLine * 1.85f;
                    const vec2 ts = b.textSize(t, lh, kNoteTrack, maxW);
                    const float W = ts.x + 0.016f, H = ts.y + 0.012f;
                    const float toMid = g.basketLeft ? -1.f : 1.f;
                    // (2026-11-23) Above the button, reaching toward the middle: beside it, the round turn arrow on the
                    // rim sat over its words, and NOTES' own sign under it; the lantern hangs on the other side.
                    const Pose hp{p.p + g.dock().q.rotate({toMid * (W * 0.5f - 0.024f), m.r * 1.6f + 0.030f + H * 0.5f, 0.006f}),
                                  g.dock().q * quat::axisAngle({1, 0, 0}, -0.15f)};
                    b.sprite(p, "glow", {0, 0}, d * 3.4f, tinted({1.0f, 0.86f, 0.55f, 0.30f * pulse}, tabA), -0.0008f - press);
                    b.panel(hp, "panel_slate", {0, 0}, {W, H}, 0.00016f, tinted({1, 1, 1, 1}, tabA), 0.f);
                    b.rect(hp, {0, -H * 0.5f + 0.0012f}, {W - 0.010f, 0.0007f}, tinted(kBrass, 0.55f * tabA), 0.0002f);
                    b.text(hp, t, {-W * 0.5f + 0.008f, 0.f}, lh, tinted(kBrass, pulse * tabA), -1, 0.0006f, kNoteTrack, maxW);
                }
            }
            if (m.active) b.sprite(p, "glow", {0, 0}, d * 1.9f, tinted({0.45f, 0.95f, 0.85f, 0.40f}, tabA), -0.0006f - press);
            b.sprite(p, pic, {0, 0}, d, st, -press);
            UiStyle ls_ = tinted(m.closed ? vec4(0.80f, 0.78f, 0.73f, 1) : kChalk, tabA);
            ls_.glow = st.glow;
            const float lh = b.fitLine(m.label, {d * 1.6f, uiText::kNoteLine * 1.5f * 1.2f}, uiText::kNoteLine * 1.5f);
            // Its word on a small slate tag (2026-11-19 polish: cream letters alone washed into the pale table).
            const vec2 lts = b.textSize(m.label, lh, uiText::kNoteTrack, 1.f);
            const float tagH = lts.y + 0.0040f + (m.closed ? 0.0072f : 0.f);
            b.panel(p, "panel_slate", {0, -m.r - 0.0065f - (m.closed ? 0.0036f : 0.f)}, {lts.x + 0.0080f, tagH}, 0.00012f,
                    tinted({1, 1, 1, 0.96f}, tabA), 0.0003f - press);
            b.text(p, m.label, {0, -m.r - 0.0065f}, lh, ls_, 0, 0.0006f - press, uiText::kNoteTrack);
            if (m.closed)
                b.text(p, tr("places.closed"), {0, -m.r - 0.0140f}, uiText::kNoteLine, tinted(kBrass, tabA), 0, 0.0006f - press, uiText::kNoteTrack, d * 2.f);
        }
    }
    // The prop shelf (2026-11-20): a slate board behind the three props, a tile under each that lights when a hand can
    // take it, and its name.
    // The prop shop (2026-11-27): a slate board beside the basket with the points to spend, six props a page on tiles
    // with their names and prices (dimmed if the points do not reach), the chosen one outlined, BUY under it, arrows
    // either side and a close button.
    if (!opt_.desktopPointer && g.phase == Phase::Playing && g.shopOpen && !(filmClean & 128)) {
        using namespace uiText;
        const Pose& f = g.propShelfPose;
        const vec2 S = Game::kShopSize;
        b.panel(f, "panel_wood", {0, 0}, {S.x, S.y}, 0.00034f, tinted({1, 1, 1, 1}, 1.f), -0.0008f);
        const std::string head = trf("shop.title", {std::to_string(g.lanternPoints)});
        b.text(f, head, {-0.010f, S.y * 0.5f - 0.020f}, b.fitLine(head, {S.x - 0.060f, kNoteLine * 1.8f}, kNoteLine * 1.8f), tinted(kLetter, 1.f), 0, 0.0004f, kNoteTrack, S.x - 0.060f);
        const int n = int(g.propTray.size());
        for (int k = 0; k < n; ++k) {
            const Game::TrayProp& tp = g.propTray[size_t(k)];
            const vec2 c = Game::shopTileAt(k);
            const int price = tp.kind == Prop::Cucumber ? 0 : Game::propPrice(tp.kind);
            const bool afford = price <= g.lanternPoints;
            const bool chosen = g.shopPick == int(tp.kind);
            const float hov = std::max(tp.hover, g.shopTileHover[k]);
            const vec2 T = Game::kShopTile;
            const float lw = chosen ? 0.0026f : hov > 0 ? 0.0020f : 0.0010f;
            const vec4 edge = chosen ? vec4(1.0f, 0.86f, 0.50f, 1) : hov > 0 ? vec4(1.0f, 0.92f, 0.70f, 1) : vec4(kBrass.x, kBrass.y, kBrass.z, 0.55f);
            const float dimTile = afford ? 1.18f : 0.70f;
            const float press = g.shopTilePress[k].sink;
            b.panel(f, "panel_slate", c, T, 0.00014f, tinted({dimTile, dimTile, dimTile * 1.03f, 1}, 1.f), -0.0005f - press);
            b.rect(f, {c.x, c.y + T.y * 0.5f}, {T.x, lw}, tinted(edge, 1.f), -0.0004f - press);
            b.rect(f, {c.x, c.y - T.y * 0.5f}, {T.x, lw}, tinted(edge, 1.f), -0.0004f - press);
            b.rect(f, {c.x - T.x * 0.5f, c.y}, {lw, T.y}, tinted(edge, 1.f), -0.0004f - press);
            b.rect(f, {c.x + T.x * 0.5f, c.y}, {lw, T.y}, tinted(edge, 1.f), -0.0004f - press);
            if (chosen || hov > 0) b.sprite(f, "glow", c, 0.090f, tinted({1.0f, 0.86f, 0.55f, chosen ? 0.40f : 0.25f}, 1.f), -0.00045f - press);
            const std::string name = Game::unlockName({Unlock::Prop, int(tp.kind)});
            b.text(f, name, {c.x, c.y + T.y * 0.5f - 0.011f}, b.fitLine(name, {T.x - 0.008f, kNoteLine * 1.3f}, kNoteLine * 1.3f),
                   tinted(afford ? kLetter : kChalk, afford ? 1.f : 0.7f), 0, 0.0004f - press, kNoteTrack, T.x - 0.008f);
            const std::string cost = price ? trf("shop.price", {std::to_string(price)}) : std::string(tr("shop.free"));
            b.panel(f, "panel_slate", {c.x, c.y - T.y * 0.5f + 0.010f}, {0.044f, 0.014f}, 0.00010f,
                    tinted(afford ? vec4(1.0f, 0.95f, 0.80f, 1) : vec4(0.7f, 0.6f, 0.6f, 1), 1.f), 0.f - press);
            b.text(f, cost, {c.x, c.y - T.y * 0.5f + 0.010f}, kNoteLine * 1.2f, tinted(afford ? kBrass : vec4(0.95f, 0.65f, 0.55f, 1), 1.f), 0, 0.0004f - press, kNoteTrack);
        }
        // The arrows, the page, BUY and the close button.
        if (g.propPages > 1) {
            for (int a = 0; a < 2; ++a) {
                const vec2 c = Game::shopArrowAt(a);
                UiStyle st = tinted({1, 1, 1, 1}, 1.f);
                st.glow = clampf(g.shopArrowHover[a] * 0.9f, 0.f, 1.f);
                b.panel(f, "panel_slate", c, {0.034f, 0.034f}, 0.00012f, st, 0.0008f - g.shopArrowPress[a].sink);
                b.sprite(f, "ic_back", c, a ? -0.022f : 0.022f, tinted({1, 1, 1, 1}, 1.f), 0.0012f - g.shopArrowPress[a].sink);
            }
            const std::string pg = trf("tag.count", {std::to_string(g.propPage + 1), std::to_string(g.propPages)});
            b.text(f, pg, {0.f, -S.y * 0.5f + 0.010f}, kNoteLine * 1.1f, tinted(kChalk, 0.85f), 0, 0.0004f, kNoteTrack);
        }
        if (g.shopPick >= 0) {
            const vec2 c = Game::shopBuyAt();
            const int price = g.shopPick == Prop::Cucumber ? 0 : Game::propPrice(g.shopPick);
            const bool afford = price <= g.lanternPoints;
            UiStyle st = tinted(afford ? vec4(1, 1, 1, 1) : vec4(0.6f, 0.6f, 0.6f, 1), 1.f);
            st.glow = clampf(g.shopBuyHover * 0.9f + g.shopBuyFlash, 0.f, 1.f);
            st.sel = afford ? 1.f : 0.f;
            const float press = std::max(g.shopBuyPress.sink, 0.003f * g.shopBuyFlash);
            b.panel(f, "panel_slate", c, Game::kShopBuy, 0.00014f, st, 0.0010f - press);
            const std::string buy = price ? trf("shop.buy", {std::to_string(price)}) : std::string(tr("shop.take"));
            b.text(f, buy, c, b.fitLine(buy, {Game::kShopBuy.x - 0.010f, kNoteLine * 1.5f}, kNoteLine * 1.5f), tinted(kLetter, 1.f), 0, 0.0014f - press, kNoteTrack);
        } else {
            const std::string hint = tr(g.handBare[0] || g.handBare[1] ? "shop.hint" : "shop.hint.pad");
            b.text(f, hint, Game::shopBuyAt(), b.fitLine(hint, {0.170f, kNoteLine * 2.6f}, kNoteLine * 1.3f), tinted(kChalk, 0.9f), 0, 0.0006f, kNoteTrack, 0.170f);
        }
        if (g.shopNoteT > 0 && !g.shopNote.empty()) {
            const float a = std::min(1.f, g.shopNoteT);
            const vec2 c{0.f, -S.y * 0.5f - 0.020f};
            const vec2 ts = b.textSize(g.shopNote, kNoteLine * 1.4f, kNoteTrack, S.x);
            b.panel(f, "panel_slate", c, {ts.x + 0.014f, ts.y + 0.010f}, 0.00012f, tinted({1, 1, 1, 1}, a), 0.f);
            b.text(f, g.shopNote, c, kNoteLine * 1.4f, tinted(kLetter, a), 0, 0.0004f, kNoteTrack, S.x);
        }
        {
            const vec2 c = Game::shopCloseAt();
            UiStyle st = tinted({1, 1, 1, 1}, 1.f);
            st.glow = clampf(g.shopCloseHover * 0.9f, 0.f, 1.f);
            b.sprite(f, "ic_close", c, 0.024f, st, 0.0010f - g.shopClosePress.sink);
        }
    } else if (!opt_.desktopPointer && g.phase == Phase::Playing && !g.propTray.empty() && !(filmClean & 128)) {
        using namespace uiText;
        const Pose& f = g.propShelfPose;
        const float a = smoothstep(0.f, 0.5f, g.propTrayT);
        const int n = int(g.propTray.size());
        b.panel(f, "panel_slate", {0.f, 0.012f}, {float(n) * 0.078f + 0.018f, 0.112f}, 0.00030f, tinted({1, 1, 1, 1}, a), -0.0006f);
        for (int k = 0; k < n; ++k) {
            const Game::TrayProp& tp = g.propTray[size_t(k)];
            const vec3 L = f.inverseTransform(tp.p);
            const vec2 c{L.x, L.y};
            // Its own tile (Codex review: one long slate gave no edge to aim for): a lighter panel with a brass outline
            // that brightens and thickens when a hand can take it.
            const float tw = 0.070f, th = 0.082f, ty = c.y + 0.016f, lw = tp.hover > 0 ? 0.0022f : 0.0010f;
            const vec4 edge = tp.hover > 0 ? vec4(1.0f, 0.86f, 0.50f, 1) : vec4(kBrass.x, kBrass.y, kBrass.z, 0.55f);
            b.panel(f, "panel_slate", {c.x, ty}, {tw, th}, 0.00014f, tinted({1.18f, 1.18f, 1.22f, 1}, a), -0.0005f);
            b.rect(f, {c.x, ty + th * 0.5f}, {tw, lw}, tinted(edge, a), -0.0004f);
            b.rect(f, {c.x, ty - th * 0.5f}, {tw, lw}, tinted(edge, a), -0.0004f);
            b.rect(f, {c.x - tw * 0.5f, ty}, {lw, th}, tinted(edge, a), -0.0004f);
            b.rect(f, {c.x + tw * 0.5f, ty}, {lw, th}, tinted(edge, a), -0.0004f);
            if (tp.hover > 0) b.sprite(f, "glow", {c.x, ty}, 0.095f, tinted({1.0f, 0.86f, 0.55f, 0.45f}, a), -0.00045f);
            // Its name on a small tag in front of its feet (on the board behind, the prop itself hid it).
            const Pose ft{f.transform(vec3(0, 0, L.z + 0.016f)), f.q};
            std::string name = Game::unlockName({Unlock::Prop, int(tp.kind)});
            if (g.layout == Layout::Garden && !g.trayLimited && !g.lesson.active() && tp.kind != Prop::Cucumber)
                name += " · " + std::to_string(Game::propPrice(tp.kind));
            const float lh = b.fitLine(name, {0.068f, kNoteLine * 1.5f}, kNoteLine * 1.5f);
            const vec2 ts = b.textSize(name, lh, kNoteTrack, 1.f);
            b.panel(ft, "panel_slate", {c.x, c.y - 0.010f}, {ts.x + 0.010f, ts.y + 0.006f}, 0.00012f,
                    tinted(tp.hover > 0 ? vec4(1.0f, 0.92f, 0.75f, 1) : vec4(1, 1, 1, 1), a), 0.f);
            b.text(ft, name, {c.x, c.y - 0.010f}, lh, tinted(tp.hover > 0 ? kLetter : kChalk, a), 0, 0.0004f, kNoteTrack);
        }
        const std::string heading = g.layout == Layout::Garden && !g.trayLimited && !g.lesson.active()
            ? trf("garden.shop.balance",{std::to_string(g.lanternPoints)})
            : tr(g.handBare[0] || g.handBare[1] ? "props.take.hands" : "props.take.controllers");
        b.text(f, heading, {0.f, 0.012f + 0.056f - 0.008f},
               kNoteLine * 1.45f, tinted(kBrass, 0.95f * a), 0, 0.0002f, kNoteTrack);
    }
    // The basket's fan (2026-11-22, Game::updateFan): each tool's name on a parchment tag under it (lit when a hand can
    // take it), NEW on one never taken, a warm glow behind the one to take; the basket's glow and its hint while it is
    // being taught; and the lantern post's light.
    if (!opt_.desktopPointer && g.phase == Phase::Playing && !(filmClean & 128)) {
        using namespace uiText;
        const quat fanQ = g.dock().q * g.fanFaceLocal();   // the fan stands square to the player (Game::fanFaceLocal)
        const quat face = fanQ * quat::axisAngle({1, 0, 0}, -0.20f);
        const float fa = smoothstep(0.3f, 1.f, g.fanAppear);
        if (fa > 0.01f) {
            int i = 0;
            for (int k = 0; k < Game::kTools; ++k) {
                if (!(g.fanTools & (1 << k))) continue;
                const int si = i++;
                const vec3 slot = g.dock().transform(g.fanSlotLocal(si, g.fanCount));
                const Tool& t = g.tools[size_t(k)];
                if (t.heldBy >= 0) continue;
                const bool lit = g.hoverTool[0] == k || g.hoverTool[1] == k;
                if (k == g.fanGlow)
                    b.sprite({slot, face}, "glow", {0.f, 0.f}, 0.10f, tinted({1.0f, 0.82f, 0.48f, (0.30f + 0.15f * std::sin(g.time * 3.f)) * fa}, 1.f), -0.020f);
                // Its name in big letters, two words on two lines (SPRAY / BOTTLE), so that neighbours' tags stay apart.
                const std::string name = Game::unlockName({Unlock::Tool, k});
                const float lh = kNoteLine * 2.3f, maxW = 0.060f;
                const vec2 ts = b.textSize(name, lh, kNoteTrack, maxW);
                const vec2 sz{ts.x + 0.012f, ts.y + 0.007f};
                // Hung under it (its top edge 5 cm under the tool's middle), nudged toward the arc's middle, away from the
                // next one down the arc.
                const Pose tagAt{slot + fanQ.rotate({0.020f * std::sin(g.fanSlotRoll(si, g.fanCount)), -0.050f - sz.y * 0.5f, 0.014f}), face};
                if (lit) b.sprite(tagAt, "glow", {0, 0}, sz.x + 0.040f, tinted({1.0f, 0.86f, 0.55f, 0.55f}, fa), -0.0004f);
                b.rect(tagAt, {0, 0}, sz, tinted(lit ? vec4(1.0f, 0.94f, 0.80f, 1) : vec4(0.96f, 0.91f, 0.80f, 1), fa), 0.f);
                b.rect(tagAt, {0, sz.y * 0.5f}, {sz.x, 0.0007f}, tinted({0.40f, 0.29f, 0.19f, 0.5f}, fa), 0.0002f);
                b.rect(tagAt, {0, -sz.y * 0.5f}, {sz.x, 0.0007f}, tinted({0.40f, 0.29f, 0.19f, 0.5f}, fa), 0.0002f);
                b.text(tagAt, name, {0, 0}, lh, tinted({0.22f, 0.15f, 0.10f, 1}, fa), 0, 0.0004f, kNoteTrack, maxW);
                if (!(g.toolsTaken & (1 << k))) {
                    const vec2 nc{sz.x * 0.5f - 0.009f, sz.y * 0.5f + 0.003f};   // on its top corner, not out past its side
                    b.panel(tagAt, "panel_slate", nc, {0.024f, 0.0115f}, 0.00010f, tinted({1, 1, 1, 1}, fa), 0.0004f);
                    b.text(tagAt, tr("seed.new"), nc, kNoteLine * 1.25f, tinted(kBrass, fa), 0, 0.0008f, kNoteTrack);
                }
            }
        }
        // Teaching: a slate in front of the basket says what to do (the basket's own edges glow where it is drawn). While the
        // fan is up, its light rises out of the basket (not while the ghost hand is there: it would cut the light).
        const float ta = smoothstep(0.f, 1.f, g.basketTeachA);
        if (fa > 0.01f && g.basketGhostA < 0.05f)
            for (int k = 0; k < 3; ++k) {
                const Pose at{g.basketWorld().transform({0.f, 0.060f + 0.045f * float(k), -0.010f}), face};
                b.sprite(at, "glow", {0, 0}, 0.17f - 0.035f * float(k), tinted({1.0f, 0.82f, 0.50f, (0.24f - 0.06f * float(k)) * fa}, 1.f), -0.010f);
            }
        if (!opt_.desktopPointer && ta > 0.01f && !g.basketTeach.empty()) {
            const float toMid = g.basketLeft ? 1.f : -1.f;
            const Pose hp{g.dock().transform(g.basketLocal().transform({toMid * 0.100f, 0.022f, 0.110f})), g.dock().q * quat::axisAngle({1, 0, 0}, -0.65f)};
            const float lh = kNoteLine * 1.85f, maxW = 0.110f;
            const vec2 ts = b.textSize(g.basketTeach, lh, kNoteTrack, maxW);
            const vec2 sz{ts.x + 0.018f, ts.y + 0.012f};
            b.panel(hp, "panel_slate", {0, 0}, sz, 0.00016f, tinted({1, 1, 1, 1}, ta), 0.f);
            b.rect(hp, {0, -sz.y * 0.5f + 0.0012f}, {sz.x - 0.010f, 0.0007f}, tinted(kBrass, 0.55f * ta), 0.0002f);
            b.text(hp, g.basketTeach, {0, 0}, lh, tinted(kChalk, ta), 0, 0.0006f, kNoteTrack, maxW);
        }
        // The lantern post's light, warm, round its lantern.
        const Pose lamp{(g.dock() * g.postLocal()).transform({(g.basketLeft ? 1.f : -1.f) * kLanternAt.x * kPostScale, kLanternAt.y * kPostScale, 0.f}), face};
        if (g.layout != Layout::Garden || g.basketOpen || g.notesOpen) b.sprite(lamp, "glow", {0, 0}, 0.10f, tinted({1.0f, 0.78f, 0.40f, 0.34f + 0.06f * std::sin(g.time * 1.3f)}, 1.f), 0.f);
    }
    // The tag beside a held pouch or ground bag (2026-11-27): its picture and name in the middle, a large arrow at each
    // end to step either way, which one of how many; under it, until it has been used well twice, the three steps of
    // using it with the one to do now lit, and for a seed the ground it wants.
    if (!opt_.desktopPointer && g.phase == Phase::Playing && g.seedTagOn && g.tagTool >= 0 && !(filmClean & 128)) {
        using namespace uiText;
        const Pose& f = g.seedTagPose;
        const vec2 sz = Game::kTag;
        const bool pouch = g.tagTool == Tool::Seeds;
        const Tool& t = g.tools[size_t(g.tagTool)];
        static const char* const kSeedPic[kSeedKinds] = {"seed_grass", "seed_sunbell", "seed_berry", "seed_cactus", "seed_frost", "seed_reed"};
        const char* pic = pouch ? (t.species < 6 ? kSeedPic[t.species] : "pic_grow") : "tool_sack";
        if (!uiSrc_->sprite(pic)) pic = "pic_grow";
        b.panel(f, "panel_slate", {0, 0}, sz, 0.00020f, tinted({1, 1, 1, 1}, 1.f), 0);
        const float pw = 0.030f;
        const float x0 = -sz.x * 0.5f + 0.006f;
        if (pouch) b.sprite(f, pic, {x0 + pw * 0.5f, 0.f}, pw, tinted({1, 1, 1, 1}, 1.f), 0.0006f);
        else {
            // The ground's own colour in a round swatch.
            static const vec4 kGround[5] = {{.86f, .76f, .52f, 1}, {.96f, .98f, 1.f, 1}, {.36f, .24f, .15f, 1}, {.40f, .70f, .36f, 1}, {.22f, .50f, .25f, 1}};
            const int m = std::max(0, std::min(4, t.species));
            b.sprite(f, "white", {x0 + pw * 0.5f, 0.f}, pw * 0.78f, tinted(kGround[m], 1.f), 0.0006f);
        }
        std::string name = pouch ? std::string(tr(seedInfo(t.species).name)) : MacGardenInput::packetName(kSeedKinds + t.species);
        for (char& c : name) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        const float tw = sz.x - pw - 0.020f;
        const float lh = b.fitLine(name, {tw, kNoteLine * 1.9f}, kNoteLine * 1.9f);
        b.text(f, name, {x0 + pw + 0.006f, 0.004f}, lh, tinted(kLetter, 1.f), -1, 0.0008f, kNoteTrack, tw);
        const std::string count = trf("tag.count", {std::to_string(g.tagIndex + 1), std::to_string(g.tagCount)});
        b.text(f, count, {x0 + pw + 0.006f, -0.013f}, kNoteLine * 1.05f, tinted(kChalk, 0.85f), -1, 0.0008f, kNoteTrack, tw);
        if (pouch && g.seedNewWaiting) {
            const float pulse = 0.7f + 0.3f * std::sin(g.time * 4.f);
            const vec2 nc{sz.x * 0.5f - 0.018f, sz.y * 0.5f + 0.002f};
            b.sprite(f, "glow", nc, 0.034f, tinted({1.0f, 0.70f, 0.35f, 0.55f * pulse}, 1.f), 0.0011f);
            b.panel(f, "panel_slate", nc, {0.030f, 0.0135f}, 0.00010f, tinted({1, 1, 1, 1}, 1.f), 0.0012f);
            b.text(f, tr("seed.new"), nc, kNoteLine * 1.45f, tinted(kBrass, 1.f), 0, 0.0016f, kNoteTrack);
        }
        // The two arrows: round, big enough for a whole fingertip, lit while a finger is near.
        if (g.tagCount > 1)
            for (int k = 0; k < 2; ++k) {
                const vec2 c = Game::tagArrowAt(k);
                UiStyle st = tinted({1, 1, 1, 1}, 1.f);
                st.glow = clampf(g.tagArrowHover[k] * 0.9f + g.tagArrowFlash[k], 0.f, 1.f);
                const float press = std::max(g.tagArrowPress[k].sink, 0.003f * g.tagArrowFlash[k]);
                const float d = 2.f * Game::kTagArrowR;
                b.sprite(f, "glow", c, d * 1.7f, tinted({1.0f, 0.86f, 0.55f, 0.18f + 0.40f * st.glow}, 1.f), 0.0004f - press);
                b.panel(f, "panel_slate", c, {d, d}, 0.00012f, st, 0.0008f - press);
                b.sprite(f, "ic_back", c, k ? -d * 0.62f : d * 0.62f, tinted({1, 1, 1, 1}, 1.f), 0.0012f - press);
            }
        if (g.tagTips) {
            const vec2 tc = Game::tagTipsAt(), ts = Game::kTagTips;
            b.panel(f, "panel_slate", tc, ts, 0.00018f, tinted({0.92f, 0.92f, 0.95f, 1}, 1.f), -0.0002f);
            const bool pads = !g.handBare[t.heldBy];
            const char* keys[3] = {pouch ? "tip.pouch.1" : "tip.sack.1",
                                   pouch ? (pads ? "tip.pouch.2.pad" : "tip.pouch.2") : (pads ? "tip.sack.2.pad" : "tip.sack.2"),
                                   pouch ? "tip.pouch.3" : "tip.sack.3"};
            for (int k = 0; k < 3; ++k) {
                const bool lit = g.tagStep == k + 1;
                const float y = tc.y + ts.y * 0.5f - 0.010f - 0.0145f * float(k);
                const std::string line = tr(keys[k]);
                const float h = b.fitLine(line, {ts.x - 0.016f, kNoteLine * 1.25f}, kNoteLine * 1.25f);
                if (lit) b.sprite(f, "glow", {tc.x - ts.x * 0.5f + 0.006f, y}, 0.012f, tinted({1.0f, 0.86f, 0.55f, 0.9f}, 1.f), 0.0004f);
                b.text(f, line, {tc.x - ts.x * 0.5f + 0.012f, y}, h, lit ? tinted(kLetter, 1.f) : tinted(kChalk, 0.75f), -1, 0.0006f, kNoteTrack, ts.x - 0.016f);
            }
            if (pouch) {
                const std::string needs = tr(seedInfo(t.species).needs);
                const float y = tc.y - ts.y * 0.5f + 0.008f;
                b.text(f, needs, {tc.x, y}, b.fitLine(needs, {ts.x - 0.012f, kNoteLine * 1.2f}, kNoteLine * 1.2f), tinted(kBrass, 1.f), 0, 0.0006f, kNoteTrack, ts.x - 0.012f);
            }
        }
    }
    if (g.phase == Phase::Playing && !(filmClean & 16)) buildCreatureNoteUi(g);   // a Nuvlet's name tag and its page (renderer_note.cpp)
    buildRoomUi(g);   // the cozy room: letters in the rain on the glass, the lanterns' light (renderer_room.cpp)
    // NOTES (2026-11-20): the unread count on its button, the newest note beside it for a few seconds, a one-time hint
    // that alerts are kept here, and the open list.
    if (!opt_.desktopPointer && g.phase == Phase::Playing && !(filmClean & 128)) {
        using namespace uiText;
        const MenuButton* nb = nullptr;
        for (const MenuButton& m : g.menu) if (m.action == MenuButton::Notes) nb = &m;
        if (nb && nb->shown) {
            const Pose p = g.menuWorld(*nb);
            const float r = nb->r;
            const int unread = g.notesUnread();
            if (unread > 0) {
                const vec2 c{r * 0.78f, r * 0.78f};
                b.sprite(p, "glow", c, 0.020f, tinted({1.0f, 0.62f, 0.30f, 0.85f}, 1.f), 0.0010f);
                b.panel(p, "panel_slate", c, {0.0135f, 0.0120f}, 0.00010f, tinted({1, 1, 1, 1}, 1.f), 0.0012f);
                b.text(p, unread > 9 ? std::string("9+") : std::to_string(unread), c, kNoteLine * 1.2f, tinted(kBrass, 1.f), 0, 0.0016f, kNoteTrack);
            }
            // A new note: the button glows and swells a moment (its words are already up in the garden, on the sign or
            // banner that made it, so they are not said twice here).
            const float na = smoothstep(0.f, 0.6f, g.noteNewT) * (1.f - g.notesAppear);
            if (na > 0.01f) {
                const float ping = 0.6f + 0.4f * std::sin(g.time * 6.f);
                b.sprite(p, "glow", {0, 0}, r * (3.2f + 0.6f * ping), tinted({1.0f, 0.80f, 0.45f, 0.55f * na * ping}, 1.f), -0.0008f);
            }   // (2026-11-28: the "MISSED IT? ALERTS ARE KEPT HERE" hint under NOTES is gone, at Justin's word)
        }
        if (g.notesAppear > 0.01f) {
            const float a = smoothstep(0.f, 1.f, g.notesAppear);
            const Pose f = g.notesPanelPose();
            const vec2 sz = Game::kNotesPanel;
            const float m = 0.012f, left = -sz.x * 0.5f + m, top = sz.y * 0.5f - m;
            // A hand at it (or carrying it): a warm edge, so it reads as something to take hold of.
            if (g.notesHandNear > 0.01f)
                b.sprite(f, "glow", {0, 0}, sz.x * 1.6f, tinted({1.0f, 0.82f, 0.50f, 0.28f * g.notesHandNear}, a), -0.0010f);
            b.panel(f, "panel_slate", {0, 0}, sz, 0.00040f, tinted({1, 1, 1, 1}, a), 0);
            const std::string title = g.notesFilter == kNoSpecies ? std::string(tr("notes.title"))
                                                                  : trf("notes.about", {tr(speciesDef(g.notesFilter).text.c_str())});
            b.text(f, title, {left, top - 0.009f}, b.fitLine(title, {sz.x - 2 * m - 0.030f, kSetHeadLine * 1.3f}, kSetHeadLine), tinted(kBrass, a), -1,
                   0.0008f, 0.0006f);
            // A grip at the top middle: three short bars.
            for (int q = -1; q <= 1; ++q)
                b.rect(f, {0.f, top + 0.003f + float(q) * 0.0028f}, {0.026f, 0.0011f}, tinted(kBrass, (0.45f + 0.45f * g.notesHandNear) * a), 0.0008f);
            b.rect(f, {0, top - 0.020f}, {sz.x - 2 * m, 0.0006f}, tinted(kBrass, 0.55f * a), 0.0008f);
            // The notes it shows: all of them, or one Nuvlet's (SEE ALL NOTES on its page), newest first.
            std::vector<const Game::Note*> shown;
            for (int k = int(g.notes.size()) - 1; k >= 0; --k)
                if (g.notesFilter == kNoSpecies || g.notes[size_t(k)].who == g.notesFilter) shown.push_back(&g.notes[size_t(k)]);
            const int n = int(shown.size());
            if (n == 0) b.text(f, tr(g.notesFilter == kNoSpecies ? "notes.empty" : "cn.nonotes"), {left, top - 0.040f}, kNoteLine * 1.6f, tinted(kChalk, a), -1,
                               0.0008f, kNoteTrack, sz.x - 2 * m);
            // Newest first, each a picture and up to two lines, a faint rule between.
            const float rowH = 0.0265f, pic = 0.018f, lh = kNoteLine * 1.55f;
            for (int k = 0; k < std::min(n, Game::kNotesShown); ++k) {
                const Game::Note& x = *shown[size_t(k)];
                const float y = top - 0.036f - rowH * float(k);
                const char* pc = x.pic.empty() || !uiSrc_->sprite(x.pic.c_str()) ? "ic_info" : x.pic.c_str();
                b.sprite(f, pc, {left + pic * 0.5f, y}, pic, tinted({1, 1, 1, 1}, a), 0.0008f);
                const float tw = sz.x - 2 * m - pic - 0.020f;
                const float rl = b.fitLine(x.text, {tw, lh * 2.15f}, lh);   // two lines at most
                b.text(f, x.text, {left + pic + 0.007f, y}, rl, tinted(x.unread ? kLetter : kChalk, a * (x.unread ? 1.f : 0.80f)), -1, 0.0008f, kNoteTrack, tw);
                if (k > 0) b.rect(f, {0.f, y + rowH * 0.5f}, {sz.x - 2 * m, 0.0004f}, tinted(kBrass, 0.22f * a), 0.0006f);
                if (x.unread) b.sprite(f, "glow", {sz.x * 0.5f - m - 0.003f, y}, 0.010f, tinted({1.0f, 0.70f, 0.35f, 0.9f}, a), 0.0010f);
            }
            b.text(f, tr("notes.move"), {left, -sz.y * 0.5f + 0.014f}, kNoteLine * 1.2f, tinted(kChalk, 0.7f * a), -1, 0.0008f, kNoteTrack, sz.x * 0.52f);
            // Its close button, top right.
            for (const MenuButton& m : g.menu) {
                if (m.action != MenuButton::NotesClose || !m.shown) continue;
                UiStyle st = tinted({1, 1, 1, 1}, a);
                st.glow = clampf(m.hover * 0.9f + m.flash, 0.f, 1.f);
                b.sprite(g.menuWorld(m), "ic_close", {0, 0}, 2.f * m.r, st, 0.0010f - std::max(m.press.sink, 0.0042f * m.flash));
            }
            // Its GUIDE button, bottom right.
            for (const MenuButton& m : g.menu) {
                if (m.action != MenuButton::NotesGuide || !m.shown) continue;
                const Pose p = g.menuWorld(m);
                // OPEN GUIDE: a labelled button across the panel's foot (Codex review: a small round one was missed).
                const float press = std::max(m.press.sink, 0.0042f * m.flash);
                UiStyle st = tinted({1, 1, 1, 1}, a);
                st.glow = clampf(m.hover * 0.9f + m.flash, 0.f, 1.f);
                const vec2 bs{Game::kButtonW * 1.25f, Game::kButtonH};
                b.panel(p, "panel_slate", {0, 0}, bs, 0.00014f, st, 0.0010f - press);
                b.sprite(p, "ic_info", {-bs.x * 0.5f + 0.012f, 0.f}, 0.018f, tinted({1, 1, 1, 1}, a), 0.0014f - press);
                b.text(p, tr("notes.guide"), {0.007f, 0.f}, kNoteLine * 1.6f, tinted(kLetter, a), 0, 0.0014f - press, kNoteTrack);
            }
        }
    }
    // The settings panel: a slate card over the bench. A heading and the close button, then each setting's name on the
    // left and its choices on the right, the current one teal (the bench's chosen-button look).
    if (!opt_.desktopPointer && g.phase == Phase::Playing && g.settingsAppear > 0.01f) {
        using namespace uiText;
        const float a = smoothstep(0.f, 1.f, g.settingsAppear);
        const Pose& f = g.settingsPose;
        const vec2 sz = g.settingsSize;
        const float top = sz.y * 0.5f - kSetMargin, left = -sz.x * 0.5f + kSetMargin;
        b.panel(f, "panel_slate", {0, 0}, sz, 0.00040f, tinted({1, 1, 1, 1.f}, a), 0);
        b.text(f, tr("settings.title"), {left, g.settingsCloseAt.y}, kSetHeadLine, tinted(kBrass, a), -1, 0.0008f, 0.0006f);
        b.rect(f, {0, top - kSetHeadH + 0.006f}, {sz.x - 2 * kSetMargin, 0.0006f}, tinted(kBrass, 0.55f * a), 0.0008f);
        UiStyle cs = tinted({1, 1, 1, 1}, a);
        cs.glow = clampf(g.settingsCloseHover * 0.9f + g.settingsCloseFlash, 0.f, 1.f);
        b.sprite(f, "ic_close", g.settingsCloseAt, kSetCloseW, cs, 0.0010f - std::max(g.settingsClosePress.sink, 0.003f * g.settingsCloseFlash));
        for (const Game::SettingRow& r : g.settingsRows) {
            b.text(f, tr(r.labelKey), {left, r.y}, kSetLine, tinted(kChalk, a), -1, 0.0008f, kCardTrack, 0);
            for (const Game::SettingChoice& ch : r.choices) {
                UiStyle st = tinted({1, 1, 1, 1}, a);
                st.sel = ch.on ? 1.f : 0.f;
                st.glow = clampf(ch.hover * 0.9f + ch.flash, 0.f, 1.f);
                const float press = std::max(ch.press.sink, 0.003f * ch.flash);
                b.panel(f, "panel_slate", ch.c, {r.chipW, kSetChipH}, 0.00016f, st, 0.0010f - press);
                const char* words = ch.textLang ? trIn(ch.textLang, ch.textKey) : nullptr;
                if (!words) words = tr(ch.textKey);
                UiStyle ts = tinted(ch.on ? kLetter : kChalk, a);
                ts.glow = st.glow;
                b.text(f, words, ch.c, kSetLine, ts, 0, 0.0016f - press, 0, r.chipW - 0.010f);
            }
        }
    }
    // The PLACES board: the same slate card. The line that says the garden is kept, the places (the one you are at
    // teal), TIDE by the sea, and, once a place is chosen, the question with GO and STAY.
    if (g.phase == Phase::Playing && g.placesAppear > 0.01f) {
        using namespace uiText;
        const float a = smoothstep(0.f, 1.f, g.placesAppear);
        const Pose& f = g.placesPose;
        const vec2 sz = g.placesSize;
        const float top = sz.y * 0.5f - kSetMargin, left = -sz.x * 0.5f + kSetMargin;
        b.panel(f, "panel_slate", {0, 0}, sz, 0.00040f, tinted({1, 1, 1, 1.f}, a), 0);
        b.text(f, tr("places.title"), {left, g.placesCloseAt.y}, kSetHeadLine, tinted(kBrass, a), -1, 0.0008f, 0.0006f);
        b.rect(f, {0, top - kSetHeadH + 0.006f}, {sz.x - 2 * kSetMargin, 0.0006f}, tinted(kBrass, 0.55f * a), 0.0008f);
        UiStyle cs = tinted({1, 1, 1, 1}, a);
        cs.glow = clampf(g.placesCloseHover * 0.9f + g.placesCloseFlash, 0.f, 1.f);
        b.sprite(f, "ic_close", g.placesCloseAt, kSetCloseW, cs, 0.0010f - 0.003f * g.placesCloseFlash);
        b.text(f, tr("places.kept"), {0, g.placesKeptY}, kPlaceNoteLine, tinted({0.52f, 0.80f, 0.74f, 1}, a), 0, 0.0008f, kCardTrack, kPlaceLineMaxW);
        if (g.placesAsk >= 0) b.text(f, g.placesQuestion, {0, g.placesAskY}, kSetLine, tinted(kChalk, a), 0, 0.0008f, kCardTrack, kPlaceLineMaxW);
        for (const Game::PlaceChip& ch : g.placeChips) {
            if (!ch.shown) continue;
            UiStyle st = tinted({1, 1, 1, 1}, a);
            st.sel = ch.on ? 1.f : 0.f;
            st.glow = clampf(ch.hover * 0.9f + ch.flash, 0.f, 1.f);
            const float press = std::max(ch.press.sink, 0.003f * ch.flash);   // sinks with the fingertip (game/press.h)
            b.panel(f, "panel_slate", ch.c, {kPlaceChipW, kPlaceChipH}, 0.00016f, st, 0.0010f - press);
            UiStyle ts = tinted(ch.on ? kLetter : kChalk, a);
            ts.glow = st.glow;
            const char* words = tr(ch.textKey);
            b.text(f, words, ch.c, b.fitLine(words, {kPlaceChipTextMaxW, kSetLine * 1.2f}, kSetLine), ts, 0, 0.0016f - press);
        }
    }
    // The First Lantern's intro card (game/tutorial.h): three pictures with their words, BEGIN, and a smaller I KNOW
    // THE WAY.
    if (!opt_.desktopPointer && g.phase == Phase::Playing && g.lesson.introShow > 0.01f) {
        const Tutorial& L = g.lesson;
        const float a = smoothstep(0.f, 1.f, L.introShow);
        const Pose& f = L.introPose;
        b.panel(f, "panel_slate", {0, 0}, L.introSize, 0.00040f, tinted({1, 1, 1, 1.f}, a), 0);
        static const char* const kPics[3] = {"pic_land", "pic_grow", "pic_come"};
        static const char* const kStand[3] = {"hands_dig", "hint_tip_pouch", "glow"};   // (an atlas without the pictures)
        static const char* const kWords[3] = {"lesson.intro.land", "lesson.intro.grow", "lesson.intro.come"};
        for (int k = 0; k < 3; ++k) {
            const char* pic = uiSrc_->sprite(kPics[k]) ? kPics[k] : kStand[k];
            b.sprite(f, pic, {L.introPicX[k], L.introPicY}, uiText::kIntroPicW, tinted({1, 1, 1, 1}, a), 0.0008f);
            const char* w = tr(kWords[k]);
            b.text(f, w, {L.introPicX[k], L.introWordY}, b.fitLine(w, {uiText::kIntroWordMaxW, uiText::kIntroLine * 1.2f}, uiText::kIntroLine, uiText::kCardTrack),
                   tinted(kChalk, a), 0, 0.0008f, uiText::kCardTrack);
        }
        b.rect(f, {0, L.introWordY - 0.022f}, {L.introSize.x - 2 * uiText::kSetMargin, 0.0006f}, tinted(kBrass, 0.45f * a), 0.0008f);
        auto chip = [&](vec2 c, vec2 half, float hover, float flash, const Press& pr, const char* key, float line, bool main) {
            UiStyle st = tinted({1, 1, 1, 1}, a);
            st.sel = main ? 1.f : 0.f;
            st.glow = clampf(hover * 0.9f + flash, 0.f, 1.f);
            const float press = std::max(pr.sink, 0.003f * flash);
            b.panel(f, "panel_slate", c, {half.x * 2, half.y * 2}, 0.00016f, st, 0.0010f - press);
            UiStyle ts = tinted(main ? kLetter : kChalk, a);
            ts.glow = st.glow;
            const char* w = tr(key);
            b.text(f, w, c, b.fitLine(w, {half.x * 2 - 0.010f, line * 1.2f}, line), ts, 0, 0.0016f - press);
        };
        chip(L.beginAt, L.beginHalf, L.beginHover, L.beginFlash, L.beginPress(), "lesson.intro.begin", uiText::kIntroButtonLine, true);
        chip(L.skipAt, L.skipHalf, L.skipHover, L.skipFlash, L.skipPress(), "lesson.intro.skip", uiText::kIntroSkipLine, false);
    }
    // The banner (one at a time: the director's): it rises a little, holds, and fades. Its words always name who, so
    // they are drawn, never painted: over the banner's art where there is art, on a plain wooden board where not.
    if (const Director::Banner* bn = (filmClean & 32) ? nullptr : g.director.banner()) {
        const float life = g.director.rules.bannerLife;
        float a = smoothstep(0.f, 0.35f, bn->t) * (1.f - smoothstep(life - 0.9f, life, bn->t));
        float rise = 0.014f * smoothstep(0.f, 1.2f, bn->t);
        Pose p = g.dock() * Pose{vec3(0, 0.285f + rise, -0.16f), quat::axisAngle({1, 0, 0}, -0.18f)};
        b.sprite(p, "glow", {0, 0}, 0.26f, tinted({1.0f, 0.78f, 0.40f, 0.22f}, a), -0.002f);
        const std::string blank = bn->art + "_blank";
        vec2 lc, ls;
        if (!bn->art.empty() && uiSrc_->sprite(bn->art.c_str()) && uiSrc_->sprite(blank.c_str())) {
            b.sprite(p, bn->art.c_str(), {0, 0}, uiText::kToastW, tinted({1, 1, 1, 1}, a));
            b.spritePart(p, bn->art.c_str(), blank.c_str(), {0, 0}, uiText::kToastW, tinted({1, 1, 1, 1}, a), 0.0002f, &lc, &ls);
            // The words may run a little past the painted words' patch (the scroll is wider than they were): two lines,
            // not three squeezed small.
            const vec2 room{ls.x * 1.06f, ls.y * 1.25f};
            float lh = b.fitLine(bn->text, room, uiText::kToastLine);
            const int written = 1 + int(std::count(bn->text.begin(), bn->text.end(), '\n'));
            for (int k = 0, lines = 0; k < 10; ++k, lh *= 0.94f) {   // each written line kept to one line where it can be
                b.textSize(bn->text, lh, 0, room.x, &lines);
                if (lines <= written || lh < uiText::kToastLine * 0.55f) break;
            }
            b.text(p, bn->text, lc, lh, tinted(kInk, a), 0, 0.0006f, 0, room.x);
        } else {
            const float track = 0.0005f;
            vec2 ts = b.textSize(bn->text, uiText::kBoardLine, track, uiText::kBoardMaxW);
            b.panel(p, "panel_wood", {0, 0}, {ts.x + 0.056f, ts.y + 0.038f}, 0.00040f, tinted({1, 1, 1, 1}, a));
            b.text(p, bn->text, {0, 0.0012f}, uiText::kBoardLine, tinted(kLetter, a), 0, 0.0008f, track, uiText::kBoardMaxW);
        }
    }

    if (gardenWalk && gardenWalk->ready) buildWalkUi(g);
    uploadUiBatch();
}

void Renderer::uploadUiBatch() {
    const UiBatch& b = uiBatch_;
    if (b.v.empty()) return;
    glBindBuffer(GL_ARRAY_BUFFER, uiVbo_);
    if (b.v.size() > uiCapacity_) {
        uiCapacity_ = b.v.size() * 3 / 2 + 256;
        glBufferData(GL_ARRAY_BUFFER, uiCapacity_ * sizeof(UiVertex), nullptr, GL_DYNAMIC_DRAW);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, b.v.size() * sizeof(UiVertex), b.v.data());
}

void Renderer::drawUi() {
    if (uiBatch_.v.empty()) return;
    use(ui_);
    glActiveTexture(GL_TEXTURE10); glBindTexture(GL_TEXTURE_2D, uiTex_); glActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // premultiplied
    glDepthMask(GL_FALSE);
    glBindVertexArray(uiVao_);
    // Everything in the world as it stands, then the signs over it (in the order they were laid out).
    int at = 0;
    for (const auto& r : uiTop_) {
        if (r.first > at) glDrawArrays(GL_TRIANGLES, at, GLsizei(r.first - at));
        at = r.first + r.second;
    }
    if (int(uiBatch_.v.size()) > at) glDrawArrays(GL_TRIANGLES, at, GLsizei(int(uiBatch_.v.size()) - at));
    if (!uiTop_.empty()) {
        glDisable(GL_DEPTH_TEST);
        for (const auto& r : uiTop_) glDrawArrays(GL_TRIANGLES, r.first, GLsizei(r.second));
        glEnable(GL_DEPTH_TEST);   // (the world is drawn with it on)
    }
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

bool Renderer::visiting() const {
    return gardenWalk && gardenWalk->stop != GardenWalk::Table;
}

// The level dial (2026-11-27, Justin: "show what level the garden is and your experience bar somewhere with little
// markers on how you can level up"; 2026-11-28: "really small and likely a dial next to the menu and notes"): beside
// NOTES on the lantern post, the level in a ring of lights that fill toward the next. Looked at, a card over it gives
// the coins, the XP to go and five markers (new Nuvlets, residents, ground surfaces, water, props), each with its count
// and what it pays; one not open yet says its level.
void Renderer::buildLevelPlaque(const Game& g) {
    if (opt_.desktopPointer || !g.levelsOn || g.phase != Phase::Playing || g.layout != Layout::Garden || g.lesson.active() || (filmClean & 128)) return;
    using namespace uiText;
    UiBatch& b = uiBatch_;
    const float appear = clampf(g.wallRise * 1.5f, 0.f, 1.f);
    if (appear < 0.02f) return;
    const Progress& pr = g.progress;
    const vec4 cBrass(0.93f, 0.76f, 0.46f, 1), cChalk(0.95f, 0.92f, 0.86f, 1);
    {
        const Pose d = g.levelDialWorld();
        const float R = Game::kLevelDialR, fill = pr.toNext(), look = g.levelDialLook;
        b.sprite(d, "glow", {0, 0}, R * 3.4f, tinted({1.0f, 0.86f, 0.55f, 0.16f + 0.30f * look}, appear), -0.0010f);
        b.sprite(d, "glow", {0, 0}, R * 2.5f, tinted({0.05f, 0.045f, 0.04f, 0.92f}, appear), -0.0008f);   // its dark face
        constexpr int kTicks = 24;
        for (int q = 0; q < kTicks; ++q) {
            const float u = (float(q) + 0.5f) / float(kTicks), a = kPi * 0.5f - 2.f * kPi * u;   // clockwise from the top
            const bool lit = u <= fill;
            b.sprite(d, "glow", {std::cos(a) * R, std::sin(a) * R}, lit ? 0.0048f : 0.0036f,
                     tinted(lit ? vec4(1.0f, 0.80f, 0.42f, 1.f) : vec4(0.55f, 0.55f, 0.58f, 0.55f), appear), 0.0002f);
        }
        b.text(d, std::to_string(pr.level), {0, 0.0004f}, kNoteLine * (pr.level >= 10 ? 2.0f : 2.4f), tinted(cBrass, appear), 0, 0.0006f, 0);
        const std::string word = tr("plaque.dial");
        const float lh = kNoteLine * 1.3f;
        const vec2 ts = b.textSize(word, lh, kNoteTrack, 1.f);
        b.panel(d, "panel_slate", {0, -R - 0.0075f}, {ts.x + 0.0080f, ts.y + 0.0040f}, 0.00012f, tinted({1, 1, 1, 0.96f}, appear), 0.0003f);
        b.text(d, word, {0, -R - 0.0075f}, lh, tinted(kChalk, appear), 0, 0.0006f, kNoteTrack);
    }
    const float a = smoothstep(0.05f, 0.9f, g.levelDialLook) * appear;
    if (a < 0.02f) return;
    const Pose f = g.levelCardWorld();
    const vec2 S = Game::kLevelCard;
    b.panel(f, "panel_wood", {0, 0}, S, 0.00022f, tinted({1, 1, 1, 1}, a), -0.0006f);
    const float L = -S.x * 0.5f + 0.010f, Rt = S.x * 0.5f - 0.010f;
    const std::string level = trf("plaque.level", {std::to_string(pr.level)});
    b.text(f, level, {L, 0.030f}, b.fitLine(level, {0.100f, kNoteLine * 1.9f}, kNoteLine * 1.9f), tinted(cBrass, a), -1, 0.0004f, kNoteTrack);
    const std::string coins = trf("plaque.coins", {std::to_string(g.lanternPoints)});
    b.text(f, coins, {Rt, 0.030f}, kNoteLine * 1.3f, tinted(cChalk, a), 1, 0.0004f, kNoteTrack);
    const float fill = pr.toNext(), bw = Rt - L, by = 0.017f;
    b.rect(f, {0, by}, {bw, 0.0060f}, tinted({0.10f, 0.08f, 0.07f, 0.85f}, a), 0.0003f);
    if (fill > 0.002f) b.rect(f, {L + bw * fill * 0.5f, by}, {bw * fill, 0.0044f}, tinted(cBrass, a), 0.0005f);
    const int need = std::max(0, Progress::xpFor(pr.level + 1) - pr.xp);
    const std::string xp = trf("plaque.xp", {std::to_string(need), std::to_string(pr.level + 1)});
    b.text(f, xp, {0, 0.007f}, b.fitLine(xp, {bw, kNoteLine * 1.0f}, kNoteLine * 1.0f), tinted(cChalk, 0.85f * a), 0, 0.0004f, kNoteTrack);
    int noticed = 0, settled = 0;
    for (uint8_t v : pr.noticed) noticed += v ? 1 : 0;
    for (uint8_t v : pr.settled) settled += v ? 1 : 0;
    const int sackLevel = Progress::toolLevel(Tool::Sack, true);
    struct Marker { const char* pic; const char* name; std::string count; int xp; int lockedUntil; bool done; };
    const Marker marks[5] = {
        {"pic_come", "plaque.nuvlets", std::to_string(noticed), 40, 0, false},
        {"home_hut", "plaque.residents", std::to_string(settled), 250, 0, false},
        {"tool_sack", "plaque.surfaces", std::to_string(pr.surfacesCount()) + "/" + std::to_string(int(GroundMaterial::Count)), Progress::kSurfaceXp,
         pr.level < sackLevel ? sackLevel : 0, pr.surfacesCount() >= int(GroundMaterial::Count)},
        {"need_pond", "plaque.water", std::to_string(pr.waterCount()) + "/" + std::to_string(Progress::kWaterMarks), Progress::kWaterXp[0], 0,
         pr.waterCount() >= Progress::kWaterMarks},
        {"home_umbrella", "plaque.props", std::to_string(pr.propKindsCount()), Progress::kPropKindXp, pr.level < 2 ? 2 : 0, false},
    };
    const float step = (S.x - 0.016f) / 5.f;
    for (int k = 0; k < 5; ++k) {
        const Marker& m = marks[k];
        const float x = -S.x * 0.5f + 0.008f + step * (float(k) + 0.5f);
        const float dim = m.lockedUntil ? 0.40f : m.done ? 0.65f : 1.f;
        if (uiSrc_->sprite(m.pic)) b.sprite(f, m.pic, {x - 0.005f, -0.010f}, 0.013f, tinted({1, 1, 1, 1}, dim * a), 0.0004f);
        b.text(f, m.count, {x + 0.0035f, -0.010f}, kNoteLine * 1.0f, tinted(cBrass, dim * a), -1, 0.0005f, 0);
        const std::string name = tr(m.name);
        b.text(f, name, {x, -0.023f}, b.fitLine(name, {step - 0.003f, kNoteLine * 0.9f}, kNoteLine * 0.9f), tinted(cChalk, dim * a), 0, 0.0004f, 0);
        const std::string pays = m.lockedUntil ? trf("plaque.at", {std::to_string(m.lockedUntil)})
                               : m.done ? std::string(tr("plaque.done")) : trf("plaque.pays", {std::to_string(m.xp)});
        b.text(f, pays, {x, -0.032f}, b.fitLine(pays, {step - 0.003f, kNoteLine * 0.85f}, kNoteLine * 0.85f), tinted(cBrass, dim * a), 0, 0.0004f, 0);
    }
}

// The two corner knobs (2026-11-28): a small brass light at each near corner of the plot, brighter with a hand near;
// pinched, the table comes with the hand.
void Renderer::buildCornerKnobs(const Game& g) {
    if (opt_.desktopPointer || g.phase != Phase::Playing || g.pointerGardenTools || (filmClean & 128)) return;
    UiBatch& b = uiBatch_;
    const float appear = clampf(g.wallRise * 1.5f, 0.f, 1.f);
    for (int side = -1; side <= 1; side += 2) {
        const Pose c = g.cornerWorld(side);
        const bool dragging = (g.cornerDrag >= 0 && g.cornerSide == side) || (g.cornerDrag2 >= 0 && g.cornerSide == -side);
        const float k = dragging ? 1.f : g.cornerHover[side > 0 ? 1 : 0];
        b.sprite(c, "glow", {0, 0}, 0.018f + 0.020f * k, tinted({1.0f, 0.82f, 0.45f, 0.30f + 0.55f * k}, appear), 0.f);
        b.sprite(c, "glow", {0, 0}, 0.0065f, tinted({1.0f, 0.92f, 0.72f, 0.9f}, appear), 0.0002f);
        if (k > 0.05f) {
            for (int q = 0; q < 4; ++q) {   // four little lights: it moves any way
                const float ang = kPi * 0.5f * float(q);
                b.sprite(c, "glow", {std::cos(ang) * 0.016f, std::sin(ang) * 0.016f}, 0.0042f, tinted({1.0f, 0.86f, 0.55f, 0.8f * k}, appear), 0.0002f);
            }
            if (!dragging) b.text(c, tr("corner.drag"), {0, -0.026f}, uiText::kNoteLine * 1.2f, tinted(kBrass, k * appear), 0, 0.0006f, uiText::kNoteTrack);
        }
    }
}

// A task sign in the garden as a small "!" (2026-11-28, Justin): touched with a fingertip (or a controller), or looked at
// for a moment, the sign itself shows for six seconds, and then it goes (NOTES keeps its words). The same words come
// back as a "!" only after they have been gone a while. The Mac and the First Lantern keep their signs up.
bool Renderer::signTap(const Game& g, const Pose& f, const std::string& key) {
    if (opt_.desktopPointer || g.lesson.active() || key.empty()) return true;
    SignTap& s = signTaps_[key];
    s.lastSeen = g.time;
    if (s.read) return false;
    if (s.openT > 0) {
        s.openT -= signDt_;
        if (s.openT <= 0) s.read = true;
        return !s.read;
    }
    const vec3 to = f.p - uiEye_;
    const bool looked = length(to) > 0.05f && dot(normalize(to), uiFwd_) > std::cos(5.5f * kPi / 180.f);
    s.look = looked ? s.look + signDt_ : 0.f;
    bool touched = false;
    for (int h = 0; h < 2; ++h) {
        if (g.handSkel[h].valid) touched |= length(g.handSkel[h].p[HJ_IndexTip] - f.p) < 0.025f;
        else if (g.handValid[h]) touched |= length(g.handGrip[h].p - f.p) < 0.030f;
    }
    if (touched || s.look > 0.6f) {
        s.openT = 6.f;
        return true;
    }
    UiBatch& b = uiBatch_;
    const float pulse = 0.75f + 0.25f * std::sin(g.time * 3.f + float(key.size()));
    const float sc = clampf(length(to) / 0.55f, 1.f, 1.6f);
    b.sprite(f, "glow", {0, 0}, 0.034f * sc, tinted({1.0f, 0.82f, 0.42f, 0.35f * pulse + 0.4f * std::min(1.f, s.look / 0.6f)}, 1.f), -0.0004f);
    b.panel(f, "panel_slate", {0, 0}, {0.016f * sc, 0.020f * sc}, 0.00010f * sc, tinted({1, 1, 1, 1}, 1.f), -0.0002f);
    b.text(f, "!", {0, 0.0004f * sc}, uiText::kNoteLine * 2.6f * sc, tinted({0.98f, 0.80f, 0.45f, 1.f}, 1.f), 0, 0.0006f, 0);
    return false;
}

void Renderer::buildWalkUi(const Game& g) {
    static const char* keys[] = {"home",  "bed",  "pottle", "pond", "map",      "sow",  "water",
                                 "clear", "next", "place",  "rest", "dwelloff", "refit", "closenote", "kit", "basket", "packets", "props",
                                 "previtem", "nextitem", "chooseitem", "back", "movegarden", "bringhere", "left", "right", "nearer", "farther", "raise", "lower", "done",
                                 "closemenu", "coach", "tools", "pet", "feed", "menuchip"};
    static_assert(sizeof(keys) / sizeof(keys[0]) == GardenWalk::ButtonCount);
    const GardenWalk& w = *gardenWalk;
    auto& batch = uiBatch_;
    const int start = int(batch.v.size());
    const float u = 1.f / w.scale();
    const auto chalk = tinted({1, .96f, .81f, 1}, 1);
    // The board behind whatever is up on it, sized to what is shown (2026-11-27: nothing is drawn while the menu is shut).
    {
        float x0 = 1, x1 = -1, y0 = 1, y1 = -1;
        int n = 0;
        for (int id = 0; id < GardenWalk::ButtonCount; ++id) {
            if (id == GardenWalk::MenuChip || !w.visible(id)) continue;
            const vec3 o = w.board.inverseTransform(w.marker(id).p);
            x0 = std::min(x0, o.x - .072f); x1 = std::max(x1, o.x + .072f);
            y0 = std::min(y0, o.y - .032f); y1 = std::max(y1, o.y + .032f);
            ++n;
        }
        const bool card = w.inspecting != kNoSpecies || (w.kitPage != GardenWalk::KitPage::Closed && w.kitPage != GardenWalk::KitPage::Position);
        if (card) y1 += .110f;
        if (w.menuShown()) y1 += .030f;   // its heading
        // The menu's first page also says the garden's level, the XP to go and the coins (a bar under it).
        const bool levelLine = g.levelsOn && w.menuOpen && !w.open && w.kitPage == GardenWalk::KitPage::Closed && w.inspecting == kNoSpecies;
        if (levelLine) y1 += .030f;
        if (n > 0 && (w.menuShown() || w.inspecting != kNoSpecies)) {
            const float hx = std::max(std::fabs(x0), std::fabs(x1));   // centred on the board, whatever is up
            x0 = -hx; x1 = hx;
            const Pose bp = w.view(w.board * Pose{{0.f, (y0 + y1) * .5f, -.004f}, quat()});
            batch.panel(bp, "panel_wood", {0, 0}, {(x1 - x0 + .024f) * u, (y1 - y0 + .024f) * u}, .00034f * u, tinted({1, 1, 1, 1}, 1));
            if (w.menuShown()) {
                const char* head = w.open ? (!w.floorAvailable ? "walk.needfloor" : "walk.maptitle")
                                 : w.kitPage == GardenWalk::KitPage::Position ? "walk.movetitle"
                                 : w.kitPage != GardenWalk::KitPage::Closed ? "walk.kit" : "walk.menutitle";
                const Pose hp = w.view(w.board * Pose{{0, y1 - .012f, 0}, quat()});
                const std::string t = tr(head);
                batch.text(hp, t, {0, 0}, batch.fitLine(t, {(x1 - x0) * u, .026f * u}, .015f * u), tinted({1, .91f, .62f, 1}, 1), 0, .002f * u, 0, (x1 - x0) * u);
                if (levelLine) {
                    const Progress& pr = g.progress;
                    const std::string lv = trf("walk.levelline", {std::to_string(pr.level), std::to_string(std::max(0, Progress::xpFor(pr.level + 1) - pr.xp)),
                                                                  std::to_string(g.lanternPoints)});
                    const Pose lp = w.view(w.board * Pose{{0, y1 - .034f, 0}, quat()});
                    batch.text(lp, lv, {0, 0}, batch.fitLine(lv, {(x1 - x0) * u, .018f * u}, .0105f * u), chalk, 0, .002f * u, 0, (x1 - x0) * u);
                    const float bw = (x1 - x0 - .020f) * u, fill = pr.toNext();
                    batch.rect(lp, {0, -.011f * u}, {bw, .004f * u}, tinted({.10f, .08f, .07f, .85f}, 1), .002f * u);
                    if (fill > .002f) batch.rect(lp, {-bw * .5f + bw * fill * .5f, -.011f * u}, {bw * fill, .003f * u}, tinted({.93f, .76f, .46f, 1}, 1), .0025f * u);
                }
            }
        }
    }
    for (int id = 0; id < GardenWalk::ButtonCount; ++id) {
        if (!w.visible(id))
            continue;
        const auto p = w.view(w.marker(id));
        const char* key = keys[id];
        if (id == GardenWalk::Map && w.open) key = "mapback";
        if (id == GardenWalk::Rest && w.resting) key = "resume";
        if (id == GardenWalk::Refit && w.stop == GardenWalk::Table) key = "refittable";
        if (id == GardenWalk::DwellCare && g.dwellCare) key = "dwellon";
        if (id == GardenWalk::ChooseItem && w.kitPage == GardenWalk::KitPage::Tools) key = "usetool";
        if (id == GardenWalk::ChooseItem && w.kitPage == GardenWalk::KitPage::Materials) key = "usematerial";
        const bool active = id == w.highlight || id == w.aimedButton;
        auto style = tinted({1, 1, 1, 1}, 1);
        style.glow = active ? .65f : 0;
        if (id == GardenWalk::MenuChip) {
            // The wrist button: small and round, its word under it; it lights while it is looked at or touched.
            const float a = smoothstep(.6f, 1.f, w.chipAppear);
            batch.sprite(p, "glow", {0, 0}, .060f * u, tinted({1.0f, .86f, .55f, .25f + .45f * style.glow}, a), -.0006f * u);
            UiStyle st = tinted({1, 1, 1, 1}, a);
            st.glow = style.glow;
            batch.sprite(p, "ic_journal", {0, 0}, .032f * u, st, 0);
            batch.text(p, tr("walk.menuchip"), {0, -.026f * u}, .0105f * u, tinted({1, .96f, .81f, 1}, a), 0, .001f * u);
            if (active && w.progress() > .01f) {
                const float width = .034f * u * w.progress();
                batch.panel(p, "panel_wood", {-.017f * u + width * .5f, -.036f * u}, {width, .003f * u}, .00004f * u, tinted({1, .91f, .53f, 1}, a), .003f * u);
            }
            continue;
        }
        batch.panel(p, "panel_slate", {0, 0}, {.135f * u, .054f * u}, .00025f * u, style, .001f * u);
        std::string label = tr((std::string("walk.") + key).c_str());
        if (id == GardenWalk::Sow)
            label = trf("walk.sowpacket", {tr(seedInfo(w.packet).name)});
        if (id == GardenWalk::ChooseItem && w.kitPage == GardenWalk::KitPage::Props)
            label = tr("walk.placeprop");
        float height = .0215f * u;
        const float width = batch.textSize(label, height, 0).x;
        if (width > .121f * u)
            height *= .121f * u / width;
        batch.text(p, label, {0, 0}, height, chalk, 0, .002f * u, 0);
        if (active && w.progress() > .01f) {
            const float width = .107f * u * w.progress();
            batch.panel(p, "panel_wood", {-.0535f * u + width * .5f, -.022f * u}, {width, .004f * u}, .00004f * u,
                        tinted({1, .91f, .53f, 1}, 1), .003f * u);
        }
    }
    if ((w.kitPage != GardenWalk::KitPage::Closed && w.kitPage != GardenWalk::KitPage::Position) || w.placingProp >= 0) {
        Pose card = w.view(w.board * Pose{{0, w.placingProp >= 0 ? -.07f : (w.kitPage == GardenWalk::KitPage::Contents ? .118f : .088f), 0}, quat()});
        std::string title, detail;
        if (w.placingProp >= 0) {
            title = Game::unlockName({Unlock::Prop, w.placingProp});
            detail = tr("walk.placehelp");
        } else if (w.kitPage == GardenWalk::KitPage::Contents) {
            title = tr("walk.kit");
            detail = tr(w.stop == GardenWalk::Table ? "walk.kithelp" : "walk.kithelp.visit");
        } else if (w.kitPage == GardenWalk::KitPage::Packets) {
            const auto& info = seedInfo(w.item);
            title = tr(info.name);
            detail = tr(info.needs);
        } else if (w.kitPage == GardenWalk::KitPage::Tools) {
            title = w.item == 0 ? std::string(tr("walk.hand")) : Game::unlockName({Unlock::Tool, w.item - 1});
            detail = tr((std::string("walk.toolhelp.") + std::to_string(w.item)).c_str());
        } else if (w.kitPage == GardenWalk::KitPage::Materials) {
            title = MacGardenInput::packetName(kSeedKinds + w.item);
            detail = tr("walk.materialhelp");
        } else {
            const int prop = w.item;
            title = Game::unlockName({Unlock::Prop,prop});
            detail = trf("walk.price",{std::to_string(Game::propPrice(prop)),std::to_string(g.lanternPoints)});
        }
        if (!w.kitMessage.empty()) detail = w.kitMessage;
        batch.panel(card,"panel_slate",{0,0},{.295f*u,.088f*u},.0003f*u,tinted({1,1,1,1},1));
        batch.text(card,title,{0,.016f*u},batch.fitLine(title,{.27f*u,.030f*u},.019f*u),chalk,0,.002f*u,0,.27f*u);
        batch.text(card,detail,{0,-.018f*u},batch.fitLine(detail,{.27f*u,.040f*u},.0135f*u),tinted({.91f,.94f,.85f,1},1),0,.002f*u,0,.27f*u);
    }
    if (w.inspecting != kNoSpecies) {
        const Species sp = w.inspecting;
        Pose card = w.view(w.board * Pose{{0, .118f, 0}, quat()});
        batch.panel(card, "panel_slate", {0,0}, {.28f*u,.13f*u}, .0003f*u, tinted({1.25f,1.2f,1.1f,1},1));
        batch.text(card, tr(speciesDef(sp).text.c_str()), {0,.040f*u}, .020f*u, chalk, 0,.002f*u);
        std::string entry;
        for (auto it = g.notes.rbegin(); it != g.notes.rend(); ++it)
            if (it->who == sp) { entry = it->text; break; }
        const Visitor* vis = nullptr;
        for (const auto& v : g.visitors.list) if (v.sp == sp && !v.gone) { vis = &v; break; }
        if (entry.empty()) {
            entry = tr("cn.visiting");
            if (vis) {
                entry = g.feedLabel(*vis);
                if (entry.empty()) entry = tr(vis->resident ? "cn.lives" : "cn.visiting");
            }
        }
        if (vis && vis->petCool > 5.f) entry = tr("walk.petted");
        else if (w.petting == sp) entry = tr("walk.petting");
        const float size = batch.fitLine(entry,{.255f*u,.060f*u},.0145f*u);
        batch.text(card,entry,{0,-.012f*u},size,tinted({.93f,.95f,.88f,1},1),0,.002f*u,0,.255f*u);
    } else if (w.aimedSpecies != kNoSpecies && visiting() && !w.menuShown()) {
        const auto& sd = speciesDef(w.aimedSpecies);
        const Pose label{g.simToWorld(w.aimedAt + vec3{0,sd.height + .009f,0}), w.view(w.board).q};
        std::string name = w.aimedLantern ? trf("garden.lamp.owner",{tr(sd.text.c_str())}) : tr(sd.text.c_str());
        if (!w.aimedLantern && w.currentTool() == 0) name += "\n" + std::string(tr("walk.pethint"));
        batch.text(label,name,{0,0},.016f*u,chalk,0,.001f*u,0,.30f*u);
    }
    if (w.aimedPlant > 0 && visiting() && !w.menuShown() && w.inspecting == kNoSpecies && w.pointerHint.empty()) {
        const auto& info = seedInfo(w.aimedPlant);
        const auto& at = w.aimedAt;
        const auto need = g.world.plantNeedAt(g.sim,info.plant,at.x,at.z);
        const char* status = need == PlantNeed::Water ? "garden.crop.thirsty" :
            need == PlantNeed::Light || need == PlantNeed::Ground ? info.needs :
            info.plant == DecorKind::Cactus ? "garden.crop.dry" : info.plant == DecorKind::Frostbloom ? "garden.crop.snow" : "garden.crop.watered";
        const Pose label{g.simToWorld(at+vec3{0,.012f,0}), w.view(w.board).q};
        batch.text(label,tr(status),{0,0},.016f*u,chalk,0,.001f*u,0,.25f*u);
    }
    // What the tool in use does where the player looks: its name and the cultivator's hint, just over the ring.
    if (visiting() && w.pointerActive && !w.menuShown() && w.inspecting == kNoSpecies && w.aimedSpecies == kNoSpecies) {
        // Sized for how far off it is (the ring may be a few strides away): about as large to the eye as a label at
        // arm's length, turned to face the player.
        const Pose eye = w.view(Pose{w.board.p - w.board.q.rotate({0, -.150f, -.42f}), w.board.q});
        const float far = clampf(length(w.pointerCursor - eye.p) * w.scale() / .55f, 1.f, 4.f);
        vec3 toEye = eye.p - w.pointerCursor;
        const float yaw = std::atan2(toEye.x, toEye.z);
        const Pose label{w.pointerCursor + vec3{0, .050f * u * far, 0}, quat::axisAngle({0, 1, 0}, yaw)};
        const std::string tool = w.currentTool() == 0 ? std::string(tr("walk.hand")) : Game::unlockName({Unlock::Tool, w.currentTool() - 1});
        std::string text = tool;
        if (!w.pointerHint.empty()) text += "\n" + w.pointerHint;
        const vec2 ts = batch.textSize(text, .0125f * u * far, .0012f * u, .30f * u * far);
        batch.panel(label, "panel_slate", {0, 0}, {ts.x + .012f * u * far, ts.y + .008f * u * far}, .00018f * u * far, tinted({1, 1, 1, .85f}, 1), -.0005f * u);
        batch.text(label, text, {0, 0}, .0125f * u * far, tinted({1, .96f, .81f, 1}, 1), 0, .0012f * u, 0, .30f * u * far);
    }
    // The movement coach: what each move is and a tick once it has been done; low and to the side of the way ahead.
    if (visiting() && w.coachOn && !w.menuShown()) {
        // Low and to the side of the turning hand: read with a glance down, out of the way ahead (the ghost hand shows the
        // walking hand on the other side).
        const float side = g.basketLeft ? 1.f : -1.f;
        const Pose card = w.view(w.board * Pose{{side * .185f, -.115f, .06f}, quat::axisAngle({0, 1, 0}, -side * .38f)});
        const float k = .80f * u;   // the card's scale (metres on the board, at the player's scale)
        const bool pads = w.coachControllers;
        const char* lines[4] = {pads ? "walk.coach.pad.forward" : "walk.coach.forward", pads ? "walk.coach.pad.back" : "walk.coach.back",
                                pads ? "walk.coach.pad.side" : "walk.coach.side", pads ? "walk.coach.pad.turn" : "walk.coach.turn"};
        const uint8_t bits[4] = {Game::kWalkForward, Game::kWalkBack, Game::kWalkSide, Game::kWalkTurn};
        batch.panel(card, "panel_wood", {0, 0}, {.32f * k, .205f * k}, .00034f * k, tinted({1, 1, 1, 1}, 1));
        const std::string title = tr(w.coachDone > 0 ? "walk.coach.done" : "walk.coach.title");
        batch.text(card, title, {0, .082f * k}, .0175f * k, tinted({1, .91f, .62f, 1}, 1), 0, .002f * k);
        for (int i = 0; i < 4; ++i) {
            const bool done = (g.walkTaught & bits[i]) != 0;
            const float y = (.045f - .036f * float(i)) * k;
            batch.sprite(card, done ? "ic_confirm" : "glow", {-.150f * k, y}, (done ? .016f : .010f) * k,
                         tinted(done ? vec4(1, 1, 1, 1) : vec4(1, .9f, .7f, .6f), 1), .001f * k);
            const std::string t = tr(lines[i]);
            batch.text(card, t, {-.136f * k, y}, batch.fitLine(t, {.29f * k, .020f * k}, .0128f * k),
                       done ? tinted({.75f, .85f, .70f, 1}, 1) : chalk, -1, .002f * k, 0, .29f * k);
        }
        const std::string foot = tr(pads ? "walk.coach.pad.menu" : "walk.coach.menu");
        batch.text(card, foot, {0, -.090f * k}, batch.fitLine(foot, {.31f * k, .018f * k}, .0115f * k), tinted({.91f, .94f, .85f, .9f}, 1), 0, .002f * k, 0, .31f * k);
    }
    if (int(batch.v.size()) > start)
        uiTop_.push_back({start, int(batch.v.size()) - start});
}

void Renderer::drawWalkMap(const Game& g) {
    use(mesh_);
    const vec4 unlit{1.f, 1.f, 0, 0};
    const GardenWalk& w = *gardenWalk;
    if (visiting() && !w.menuShown() && !w.resting && w.inspecting == kNoSpecies) {
        // Where the tool in hand works (the pointer's own spot), else the soil looked at.
        vec3 p;
        bool show = false;
        if (w.pointerActive) { p = g.worldToSim(w.pointerCursor); show = true; }
        else if (w.aimedSoil) { p = w.aimedAt; show = true; }
        if (show) {
            p.y = g.sim.surfaceAt(p.x,p.z) + .0006f;
            const float r = w.pointerActive ? clampf(w.pointer.cursorRadius / .0156f, .6f, 3.f) * .18f : .18f;
            drawMesh(ring_, mat4::translation(g.simToWorld(p)) * mat4::scaling({r, r, r}), 2,
                     w.currentTool() == 0 ? vec4{.70f,.82f,.52f,1} : vec4{1.f,.86f,.50f,1}, unlit);
        }
    }
    if (!w.resting && w.stop == GardenWalk::Bed && w.kitPage == GardenWalk::KitPage::Closed && w.placingProp < 0 && w.seedAvailable()) {
        const auto seed = w.seedPosition(g);
        const Rgba c = seedInfo(w.packet).colour;
        drawMesh(sphere_, mat4::translation(seed) * mat4::scaling({.23f,.31f,.20f}), 0,
                 {c.r/255.f,c.g/255.f,c.b/255.f,1}, unlit);
        vec3 soil =
            g.simToWorld({w.bed.x, g.sim.sandAt(w.bed.x, w.bed.y) + .001f, w.bed.y});
        drawMesh(ring_, mat4::translation(soil) * mat4::scaling({.32f, .32f, .32f}), 2, {.77f, .63f, .27f, 1}, unlit);
    }
}
