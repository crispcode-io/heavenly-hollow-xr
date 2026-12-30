#include "game/meshes.h"
#include <cstring>
#include <functional>

namespace {
void pushV(MeshData& m, vec3 p, vec3 n, Rgba c) { m.v.push_back({p.x, p.y, p.z, n.x, n.y, n.z, c.r, c.g, c.b, c.a}); }
void quad(MeshData& m, vec3 a, vec3 b, vec3 c, vec3 d, vec3 n, Rgba col) {
    uint32_t base = uint32_t(m.v.size());
    pushV(m, a, n, col); pushV(m, b, n, col); pushV(m, c, n, col); pushV(m, d, n, col);
    m.i.insert(m.i.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}
Rgba shadeC(Rgba c, float k) {
    auto f = [&](uint8_t v) { return uint8_t(clampf(v * k, 0.f, 255.f)); };
    return {f(c.r), f(c.g), f(c.b), c.a};
}
// Lathe around +Y. profile: (radius, y) pairs from bottom to top.
void appendLathe(MeshData& m, const std::vector<vec2>& prof, int seg, Rgba c) {
    int np = int(prof.size());
    std::vector<vec2> nrm(np);
    for (int k = 0; k < np; ++k) {
        vec2 a = prof[k > 0 ? k - 1 : k], b = prof[k < np - 1 ? k + 1 : k];
        float dr = b.x - a.x, dy = b.y - a.y;
        float l = std::sqrt(dr * dr + dy * dy) + 1e-9f;
        nrm[k] = {dy / l, -dr / l};
    }
    uint32_t base = uint32_t(m.v.size());
    for (int k = 0; k < np; ++k)
        for (int s = 0; s <= seg; ++s) {
            float a = 2 * kPi * s / seg, ca = std::cos(a), sa = std::sin(a);
            pushV(m, {prof[k].x * ca, prof[k].y, prof[k].x * sa}, normalize(vec3(nrm[k].x * ca, nrm[k].y, nrm[k].x * sa)), c);
        }
    for (int k = 0; k < np - 1; ++k)
        for (int s = 0; s < seg; ++s) {
            uint32_t a = base + k * (seg + 1) + s, b = a + 1, d = a + (seg + 1), e = d + 1;
            m.i.insert(m.i.end(), {a, d, b, b, d, e});
        }
}
// Cylinder along Z from z0 to z1 (z1 < z0 for forward), centred at (cx, cy).
void appendCylZ(MeshData& m, float cx, float cy, float z0, float z1, float r0, float r1, int seg, Rgba c, bool caps) {
    uint32_t base = uint32_t(m.v.size());
    for (int k = 0; k < 2; ++k)
        for (int s = 0; s <= seg; ++s) {
            float a = 2 * kPi * s / seg, ca = std::cos(a), sa = std::sin(a);
            float r = k ? r1 : r0, z = k ? z1 : z0;
            pushV(m, {cx + r * ca, cy + r * sa, z}, {ca, sa, 0}, c);
        }
    for (int s = 0; s < seg; ++s) {
        uint32_t a = base + s, b = a + 1, d = a + seg + 1, e = d + 1;
        m.i.insert(m.i.end(), {a, b, d, b, e, d});
    }
    if (caps) {
        for (int k = 0; k < 2; ++k) {
            float z = k ? z1 : z0, r = k ? r1 : r0;
            vec3 n = {0, 0, (k ? (z1 < z0 ? -1.f : 1.f) : (z1 < z0 ? 1.f : -1.f))};
            uint32_t ctr = uint32_t(m.v.size());
            pushV(m, {cx, cy, z}, n, c);
            for (int s = 0; s <= seg; ++s) {
                float a = 2 * kPi * s / seg;
                pushV(m, {cx + r * std::cos(a), cy + r * std::sin(a), z}, n, c);
            }
            for (int s = 0; s < seg; ++s) m.i.insert(m.i.end(), {ctr, ctr + 1 + s, ctr + 2 + s});
        }
    }
}

// Classic 5x7 font, ASCII 32..90, column-major bytes (LSB = top row).
const uint8_t kFont[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12}, {0x23, 0x13, 0x08, 0x64, 0x62},
    {0x36, 0x49, 0x55, 0x22, 0x50}, {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x08, 0x2A, 0x1C, 0x2A, 0x08}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x50, 0x30, 0x00, 0x00}, {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x00, 0x08, 0x14, 0x22, 0x41}, {0x14, 0x14, 0x14, 0x14, 0x14},
    {0x41, 0x22, 0x14, 0x08, 0x00}, {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x01, 0x01},
    {0x3E, 0x41, 0x41, 0x51, 0x32}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x04, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x03, 0x04, 0x78, 0x04, 0x03}, {0x61, 0x51, 0x49, 0x45, 0x43},
};
}  // namespace

void appendBox(MeshData& m, vec3 a, vec3 b, Rgba c) {
    quad(m, {a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}, {0, 0, 1}, c);
    quad(m, {b.x, a.y, a.z}, {a.x, a.y, a.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z}, {0, 0, -1}, c);
    quad(m, {b.x, a.y, b.z}, {b.x, a.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {1, 0, 0}, c);
    quad(m, {a.x, a.y, a.z}, {a.x, a.y, b.z}, {a.x, b.y, b.z}, {a.x, b.y, a.z}, {-1, 0, 0}, c);
    quad(m, {a.x, b.y, b.z}, {b.x, b.y, b.z}, {b.x, b.y, a.z}, {a.x, b.y, a.z}, {0, 1, 0}, c);
    quad(m, {a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}, {0, -1, 0}, c);
}

MeshData makeFrame(float W, float D, float t, float H, float floorT) {
    MeshData m;
    float hw = W * 0.5f, hd = D * 0.5f, y0 = -floorT;
    Rgba wood = rgb(0.74f, 0.53f, 0.33f);
    // Long front/back boards run the full outer width; side boards sit between them.
    appendBox(m, {-hw - t, y0, -hd - t}, {hw + t, H, -hd}, shadeC(wood, 0.95f));
    appendBox(m, {-hw - t, y0, hd}, {hw + t, H, hd + t}, shadeC(wood, 1.03f));
    appendBox(m, {-hw - t, y0, -hd}, {-hw, H, hd}, shadeC(wood, 0.98f));
    appendBox(m, {hw, y0, -hd}, {hw + t, H, hd}, wood);
    // Cap rail with a small overhang.
    float o = 0.006f, ci = 0.003f, ct = 0.009f;
    Rgba cap = rgb(0.80f, 0.60f, 0.40f);
    appendBox(m, {-hw - t - o, H, -hd - t - o}, {hw + t + o, H + ct, -hd + ci}, cap);
    appendBox(m, {-hw - t - o, H, hd - ci}, {hw + t + o, H + ct, hd + t + o}, cap);
    appendBox(m, {-hw - t - o, H, -hd + ci}, {-hw + ci, H + ct, hd - ci}, cap);
    appendBox(m, {hw - ci, H, -hd + ci}, {hw + t + o, H + ct, hd - ci}, cap);
    return m;
}

MeshData makeFloorBoard(float W, float D, float floorT) {
    MeshData m;
    appendBox(m, {-W * 0.5f, -floorT, -D * 0.5f}, {W * 0.5f, 0, D * 0.5f}, rgb(0.62f, 0.45f, 0.28f));
    return m;
}

MeshData makeContactShadow(float W, float D, float t, float y, float spread) {
    MeshData m;
    float ax = W * 0.5f + t, az = D * 0.5f + t, bx = ax + spread, bz = az + spread;
    Rgba in = {0, 0, 0, 150}, out = {0, 0, 0, 0};
    vec3 n = {0, 1, 0};
    pushV(m, {-ax, y, -az}, n, in); pushV(m, {ax, y, -az}, n, in); pushV(m, {ax, y, az}, n, in); pushV(m, {-ax, y, az}, n, in);
    pushV(m, {-bx, y, -bz}, n, out); pushV(m, {bx, y, -bz}, n, out); pushV(m, {bx, y, bz}, n, out); pushV(m, {-bx, y, bz}, n, out);
    m.i = {0, 2, 1, 0, 3, 2};
    for (uint32_t k = 0; k < 4; ++k) {
        uint32_t a = k, b = (k + 1) % 4;
        m.i.insert(m.i.end(), {a, b, b + 4, a, b + 4, a + 4});
    }
    // Flip to face up (counter-clockwise seen from above).
    for (size_t k = 0; k < m.i.size(); k += 3) std::swap(m.i[k + 1], m.i[k + 2]);
    return m;
}

MeshData makeScoop() {
    using namespace ToolGeo;
    MeshData m;
    Rgba handle = rgb(0.72f, 0.58f, 0.30f), bowl = rgb(0.66f, 0.27f, 0.22f);
    appendCylZ(m, 0, 0, 0.045f, kBowlBack + 0.002f, kHandleR, kHandleR * 0.8f, 14, handle, true);
    // Bowl shell: lower half of a cylinder; drawn two-sided.
    const int NT = 18, NZ = 8;
    uint32_t base = uint32_t(m.v.size());
    for (int k = 0; k <= NZ; ++k)
        for (int s = 0; s <= NT; ++s) {
            float th = kPi + kPi * s / NT;
            float z = kBowlBack + (kBowlFront - kBowlBack) * k / NZ;
            float flare = 1.f + 0.06f * float(k) / NZ;  // lip widens slightly
            float r = kBowlR * flare;
            pushV(m, {r * std::cos(th), kBowlYc + r * std::sin(th), z}, {std::cos(th), std::sin(th), 0}, bowl);
        }
    for (int k = 0; k < NZ; ++k)
        for (int s = 0; s < NT; ++s) {
            uint32_t a = base + k * (NT + 1) + s, b = a + 1, d = a + NT + 1, e = d + 1;
            m.i.insert(m.i.end(), {a, b, d, b, e, d});
        }
    // Back plate (half disc).
    uint32_t ctr = uint32_t(m.v.size());
    pushV(m, {0, kBowlYc, kBowlBack}, {0, 0, 1}, shadeC(bowl, 0.9f));
    for (int s = 0; s <= NT; ++s) {
        float th = kPi + kPi * s / NT;
        pushV(m, {kBowlR * std::cos(th), kBowlYc + kBowlR * std::sin(th), kBowlBack}, {0, 0, 1}, shadeC(bowl, 0.9f));
    }
    for (int s = 0; s < NT; ++s) m.i.insert(m.i.end(), {ctr, ctr + 2 + s, ctr + 1 + s});
    // Rim rails along the top edges, so the shell reads as having thickness.
    for (int side = -1; side <= 1; side += 2) {
        float x0 = side * kBowlR, x1 = side * kBowlR * 1.06f;
        appendBox(m, {std::min(x0, x1) - 0.0015f, kBowlYc - 0.002f, kBowlFront},
                  {std::max(x0, x1) + 0.0015f, kBowlYc + 0.0015f, kBowlBack}, shadeC(bowl, 1.05f));
    }
    return m;
}

MeshData makeLoadDome() {
    MeshData m;
    const int N = 14;
    Rgba sand = rgb(0.82f, 0.70f, 0.50f);
    uint32_t base = 0;
    auto hgt = [](float x, float z) {
        float a = std::max(0.f, 1.f - x * x), b = std::max(0.f, 1.f - z * z * z * z);
        return std::sqrt(a) * std::pow(b, 0.35f);
    };
    for (int j = 0; j <= N; ++j)
        for (int i = 0; i <= N; ++i) {
            float x = -1 + 2.f * i / N, z = -1 + 2.f * j / N;
            float y = hgt(x, z);
            float e = 0.02f;
            vec3 n = normalize(vec3(-(hgt(x + e, z) - hgt(x - e, z)) / (2 * e), 1.f, -(hgt(x, z + e) - hgt(x, z - e)) / (2 * e)));
            pushV(m, {x, y, z}, n, sand);
        }
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            uint32_t a = base + j * (N + 1) + i, b = a + 1, d = a + N + 1, e = d + 1;
            m.i.insert(m.i.end(), {a, d, b, b, d, e});
        }
    return m;
}

MeshData makeBottle() {
    using namespace ToolGeo;
    MeshData m;
    Rgba body = rgb(0.16f, 0.45f, 0.42f), white = rgb(0.80f, 0.83f, 0.80f), label = rgb(0.76f, 0.63f, 0.30f);
    appendLathe(m, {{0.f, kBottleBottom}, {0.029f, kBottleBottom}, {0.034f, kBottleBottom + 0.004f}, {kBottleR, kBottleBottom + 0.012f},
                    {kBottleR, -0.145f}},
                22, body);
    appendLathe(m, {{kBottleR + 0.0006f, -0.145f}, {kBottleR + 0.0006f, -0.098f}}, 22, label);
    appendLathe(m, {{kBottleR, -0.098f}, {kBottleR, -0.075f}, {0.031f, kBottleShoulder - 0.005f}, {0.020f, -0.040f}, {0.015f, -0.033f}},
                22, body);
    appendLathe(m, {{0.016f, -0.034f}, {0.016f, 0.001f}, {0.f, 0.001f}}, 16, white);
    appendBox(m, {-0.014f, 0.0f, -0.058f}, {0.014f, 0.036f, 0.022f}, white);
    appendBox(m, {-0.012f, 0.036f, -0.050f}, {0.012f, 0.042f, 0.012f}, shadeC(white, 0.93f));
    appendCylZ(m, 0, kNozzle.y, -0.058f, kNozzle.z, 0.0065f, 0.0055f, 12, rgb(0.62f, 0.25f, 0.20f), true);
    return m;
}

MeshData makeTrigger() {
    MeshData m;
    // Pivot at the origin; the renderer places it at (0, 0, -0.03) under the head.
    appendBox(m, {-0.0065f, -0.034f, -0.006f}, {0.0065f, 0.0f, 0.003f}, rgb(0.80f, 0.83f, 0.80f));
    return m;
}

MeshData makeFlag() {
    MeshData m;
    appendBox(m, {-0.0015f, 0.f, -0.0015f}, {0.0015f, 0.105f, 0.0015f}, rgb(0.92f, 0.90f, 0.86f));
    Rgba red = rgb(0.90f, 0.18f, 0.14f);
    uint32_t b = uint32_t(m.v.size());
    pushV(m, {0.0015f, 0.103f, 0.f}, {0, 0, 1}, red);
    pushV(m, {0.0015f, 0.072f, 0.f}, {0, 0, 1}, red);
    pushV(m, {0.046f, 0.088f, 0.f}, {0, 0, 1}, red);
    m.i.insert(m.i.end(), {b, b + 1, b + 2});
    return m;
}

MeshData makeSphere(float r, int seg, Rgba c) {
    MeshData m;
    int rings = seg / 2;
    for (int k = 0; k <= rings; ++k)
        for (int s = 0; s <= seg; ++s) {
            float th = kPi * k / rings, ph = 2 * kPi * s / seg;
            vec3 n = {std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)};
            pushV(m, n * r, n, c);
        }
    for (int k = 0; k < rings; ++k)
        for (int s = 0; s < seg; ++s) {
            uint32_t a = k * (seg + 1) + s, b = a + 1, d = a + seg + 1, e = d + 1;
            m.i.insert(m.i.end(), {a, b, d, b, e, d});
        }
    return m;
}

MeshData makeRing(float r, float thick, int seg, Rgba c) {
    MeshData m;
    const int tube = 8;
    for (int s = 0; s <= seg; ++s)
        for (int t = 0; t <= tube; ++t) {
            float a = 2 * kPi * s / seg, b = 2 * kPi * t / tube;
            vec3 ctr = {r * std::cos(a), 0, r * std::sin(a)};
            vec3 n = {std::cos(b) * std::cos(a), std::sin(b), std::cos(b) * std::sin(a)};
            pushV(m, ctr + n * thick, n, c);
        }
    for (int s = 0; s < seg; ++s)
        for (int t = 0; t < tube; ++t) {
            uint32_t a = s * (tube + 1) + t, b = a + 1, d = a + tube + 1, e = d + 1;
            m.i.insert(m.i.end(), {a, d, b, b, d, e});
        }
    return m;
}

MeshData makeTable(float w, float d, float topY, float floorY) {
    MeshData m;
    Rgba top = rgb(0.72f, 0.58f, 0.44f), leg = rgb(0.45f, 0.35f, 0.26f);
    appendBox(m, {-w / 2, topY - 0.03f, -d / 2}, {w / 2, topY, d / 2}, top);
    float lx = w / 2 - 0.06f, lz = d / 2 - 0.06f;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sz = -1; sz <= 1; sz += 2)
            appendBox(m, {sx * lx - 0.025f, floorY, sz * lz - 0.025f}, {sx * lx + 0.025f, topY - 0.03f, sz * lz + 0.025f}, leg);
    return m;
}

MeshData makeFloorPlane(float half, float y) {
    MeshData m;
    Rgba c = rgb(0.62f, 0.56f, 0.48f);
    quad(m, {-half, y, half}, {half, y, half}, {half, y, -half}, {-half, y, -half}, {0, 1, 0}, c);
    return m;
}

MeshData makeText(const std::string& text, float px, Rgba fg, Rgba panel) {
    MeshData m;
    int lines = 1, cols = 0, cur = 0;
    for (char ch : text) {
        if (ch == '\n') { ++lines; cur = 0; continue; }
        cols = std::max(cols, ++cur);
    }
    float wPx = cols * 6.f - 1, hPx = lines * 10.f - 3;
    float pad = 3.f;
    float x0 = -wPx * 0.5f * px, y0 = hPx * 0.5f * px;
    vec3 n = {0, 0, 1};
    if (panel.a > 0)
        quad(m, {x0 - pad * px, -y0 - pad * px, -0.0008f}, {-x0 + pad * px, -y0 - pad * px, -0.0008f},
             {-x0 + pad * px, y0 + pad * px, -0.0008f}, {x0 - pad * px, y0 + pad * px, -0.0008f}, n, panel);
    // Center each line.
    std::vector<std::string> rows(1);
    for (char ch : text) {
        if (ch == '\n') rows.emplace_back();
        else rows.back().push_back(ch);
    }
    for (size_t r = 0; r < rows.size(); ++r) {
        float lw = rows[r].size() * 6.f - 1;
        float lx = -lw * 0.5f * px;
        float ly = y0 - r * 10.f * px;
        for (size_t k = 0; k < rows[r].size(); ++k) {
            int ch = rows[r][k];
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            if (ch < 32 || ch > 90) ch = '?';
            const uint8_t* g = kFont[ch - 32];
            for (int col = 0; col < 5; ++col)
                for (int row = 0; row < 7; ++row) {
                    if (!(g[col] >> row & 1)) continue;
                    float x = lx + (k * 6 + col) * px, y = ly - row * px;
                    quad(m, {x, y - px, 0}, {x + px, y - px, 0}, {x + px, y, 0}, {x, y, 0}, n, fg);
                }
        }
    }
    return m;
}

// =============================================================================================
// Environment
// =============================================================================================
namespace {
Rgba mixC(Rgba a, Rgba b, float t) {
    t = clampf(t, 0.f, 1.f);
    return {uint8_t(a.r + (b.r - a.r) * t), uint8_t(a.g + (b.g - a.g) * t), uint8_t(a.b + (b.b - a.b) * t),
            uint8_t(a.a + (b.a - a.a) * t)};
}
float noise3(vec3 p) { return 0.5f * (valueNoise(p.x + p.z * 1.31f, p.y - p.z * 0.73f) + valueNoise(p.z + 3.7f, p.x * 0.81f + p.y * 1.17f)); }

void icosphere(int subdiv, std::vector<vec3>& v, std::vector<uint32_t>& f) {
    const float t = (1.f + std::sqrt(5.f)) * 0.5f;
    v = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
         {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    for (vec3& p : v) p = normalize(p);
    f = {0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
         3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9, 4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1};
    for (int s = 0; s < subdiv; ++s) {
        std::vector<uint32_t> nf;
        std::vector<std::pair<uint64_t, uint32_t>> cache;
        auto mid = [&](uint32_t a, uint32_t b) {
            uint64_t key = a < b ? (uint64_t(a) << 32 | b) : (uint64_t(b) << 32 | a);
            for (auto& kv : cache) if (kv.first == key) return kv.second;
            v.push_back(normalize((v[a] + v[b]) * 0.5f));
            cache.push_back({key, uint32_t(v.size() - 1)});
            return uint32_t(v.size() - 1);
        };
        for (size_t k = 0; k < f.size(); k += 3) {
            uint32_t a = f[k], b = f[k + 1], c = f[k + 2];
            uint32_t ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
            nf.insert(nf.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        f.swap(nf);
    }
}

// A tapered, curving blade: base at `base`, leaning along dir (xz unit vector).
void appendBlade(MeshData& m, vec3 base, vec2 dir, float h, float w, float lean, Rgba c0, Rgba c1, int segs) {
    vec3 side = {-dir.y, 0, dir.x};
    uint32_t b0 = uint32_t(m.v.size());
    auto at = [&](float t) {
        return base + vec3(dir.x, 0, dir.y) * (lean * h * std::pow(t, 1.6f)) + vec3(0, h * t * (1.f - 0.18f * t * lean), 0);
    };
    for (int s = 0; s <= segs; ++s) {
        float t = float(s) / segs;
        vec3 p = at(t), pn = at(std::min(1.f, t + 0.05f)), pp = at(std::max(0.f, t - 0.05f));
        vec3 tan = normalize(pn - pp + vec3(0, 1e-5f, 0));
        vec3 n = normalize(cross(side, tan));
        if (n.y < 0) n = -n;
        n = normalize(n + vec3(0, 0.6f, 0));
        float ww = w * (1.f - t);
        Rgba c = mixC(c0, c1, t);
        pushV(m, p - side * ww, n, c);
        pushV(m, p + side * ww, n, c);
    }
    for (int s = 0; s < segs; ++s) {
        uint32_t a = b0 + s * 2;
        m.i.insert(m.i.end(), {a, a + 1, a + 2, a + 1, a + 3, a + 2});
    }
}
// Smooth tube between two points (coral branches, poles).
void appendTube(MeshData& m, vec3 a, vec3 b, float ra, float rb, int seg, Rgba ca, Rgba cb) {
    vec3 ax = normalize(b - a);
    vec3 u = normalize(cross(ax, std::fabs(ax.y) < 0.9f ? vec3(0, 1, 0) : vec3(1, 0, 0)));
    vec3 v = cross(ax, u);
    uint32_t base = uint32_t(m.v.size());
    for (int k = 0; k < 2; ++k)
        for (int s = 0; s <= seg; ++s) {
            float th = 2 * kPi * s / seg;
            vec3 n = u * std::cos(th) + v * std::sin(th);
            pushV(m, (k ? b : a) + n * (k ? rb : ra), n, k ? cb : ca);
        }
    for (int s = 0; s < seg; ++s) {
        uint32_t p = base + s, q = p + 1, r = p + seg + 1, t = r + 1;
        m.i.insert(m.i.end(), {p, r, q, q, r, t});
    }
}
void appendBlob(MeshData& m, vec3 c, vec3 r, int subdiv, uint32_t seed, float bump, Rgba col, float topLight) {
    std::vector<vec3> v;
    std::vector<uint32_t> f;
    icosphere(subdiv, v, f);
    for (vec3& p : v) {
        float n = noise3(p * 2.1f + vec3(float(seed % 97), float(seed % 31), 0.f));
        p = p * (1.f + bump * (n - 0.5f));
        p = {p.x * r.x, p.y * r.y, p.z * r.z};
        p = p + c;
    }
    for (size_t k = 0; k < f.size(); k += 3) {
        vec3 a = v[f[k]], b = v[f[k + 1]], d = v[f[k + 2]];
        vec3 n = normalize(cross(b - a, d - a));
        float h = hash2(int(k), int(seed));
        appendTriFlat(m, a, b, d, shadeC(col, (0.88f + 0.22f * h) * (1.f + topLight * n.y)));
    }
}
}  // namespace

void appendTriFlat(MeshData& m, vec3 a, vec3 b, vec3 c, Rgba col) {
    vec3 n = normalize(cross(b - a, c - a));
    uint32_t base = uint32_t(m.v.size());
    pushV(m, a, n, col); pushV(m, b, n, col); pushV(m, c, n, col);
    m.i.insert(m.i.end(), {base, base + 1, base + 2});
}

MeshData makeGrassClump(uint32_t seed) {
    MeshData m;
    Rng r(seed * 7919u + 3);
    int n = 9 + int(r.uniform() * 5);
    Rgba base = rgb(0.20f, 0.32f, 0.16f);
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi);
        vec2 d = {std::cos(a), std::sin(a)};
        float off = r.range(0.f, 0.0035f);
        Rgba tip = r.uniform() < 0.5f ? rgb(0.66f, 0.64f, 0.30f) : rgb(0.36f, 0.50f, 0.23f);
        appendBlade(m, {d.x * off, 0, d.y * off}, d, r.range(0.020f, 0.040f), r.range(0.0014f, 0.0024f), r.range(0.25f, 0.7f),
                    base, tip, 3);
    }
    return m;
}

MeshData makeMeadowTuft(uint32_t seed) {
    MeshData m;
    Rng r(seed * 2246822519u + 7);
    int n = 5 + int(r.uniform() * 3);
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi);
        vec2 d = {std::cos(a), std::sin(a)};
        float off = r.range(0.f, 0.003f);
        Rgba tip = r.uniform() < 0.5f ? rgb(0.31f, 0.46f, 0.21f) : rgb(0.23f, 0.40f, 0.19f);
        appendBlade(m, {d.x * off, 0, d.y * off}, d, r.range(0.016f, 0.028f), r.range(0.0013f, 0.0020f), r.range(0.2f, 0.6f),
                    rgb(0.10f, 0.26f, 0.13f), tip, 2);
    }
    return m;
}

MeshData makeShrub(uint32_t seed, Rgba flower, int flowers) {
    MeshData m;
    Rng r(seed * 104729u + 11);
    struct Lump { vec3 c; float rad; };
    std::vector<Lump> lumps;
    int n = 5 + int(r.uniform() * 3);
    Rgba greens[3] = {rgb(0.20f, 0.31f, 0.13f), rgb(0.27f, 0.37f, 0.16f), rgb(0.35f, 0.43f, 0.20f)};
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi), d = r.range(0.f, 0.009f);
        float rad = r.range(0.0050f, 0.0078f);
        vec3 c = {std::cos(a) * d, rad * 0.8f + r.range(0.f, 0.008f) * (1.f - d / 0.012f), std::sin(a) * d};
        lumps.push_back({c, rad});
        appendBlob(m, c, {rad, rad * 0.85f, rad}, 1, uint32_t(r.next()), 0.45f, greens[k % 3], 0.25f);
    }
    for (int k = 0; k < flowers; ++k) {
        const Lump& L = lumps[size_t(r.uniform() * lumps.size()) % lumps.size()];
        float a = r.range(0, 2 * kPi), el = r.range(0.3f, 1.2f);
        vec3 dir = {std::cos(a) * std::cos(el), std::sin(el), std::sin(a) * std::cos(el)};
        vec3 c = L.c + dir * (L.rad * 1.02f);
        vec3 u = normalize(cross(dir, vec3(0.3f, 0.1f, 0.9f))), v = cross(dir, u);
        float pr = r.range(0.0014f, 0.0022f);
        for (int p = 0; p < 5; ++p) {
            float t0 = 2 * kPi * p / 5, t1 = t0 + 2 * kPi / 10, t2 = t0 + 2 * kPi / 5;
            vec3 a0 = c + (u * std::cos(t0) + v * std::sin(t0)) * pr * 0.35f;
            vec3 tip = c + (u * std::cos(t1) + v * std::sin(t1)) * pr + dir * 0.0004f;
            vec3 a1 = c + (u * std::cos(t2) + v * std::sin(t2)) * pr * 0.35f;
            appendTriFlat(m, c + dir * 0.0006f, a0, tip, flower);
            appendTriFlat(m, c + dir * 0.0006f, tip, a1, flower);
        }
    }
    return m;
}

MeshData makeSeagrass(uint32_t seed) {
    MeshData m;
    Rng r(seed * 15485863u + 5);
    int n = 6 + int(r.uniform() * 4);
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi);
        vec2 d = {std::cos(a), std::sin(a)};
        float off = r.range(0.f, 0.003f);
        appendBlade(m, {d.x * off, 0, d.y * off}, d, r.range(0.018f, 0.042f), r.range(0.0011f, 0.0018f), r.range(0.1f, 0.35f),
                    rgb(0.10f, 0.30f, 0.20f), rgb(0.30f, 0.58f, 0.34f), 4);
    }
    return m;
}

MeshData makeCoral(uint32_t seed, Rgba base, Rgba tip) {
    MeshData m;
    Rng r(seed * 32452843u + 9);
    std::function<void(vec3, vec3, float, float, int)> branch = [&](vec3 p, vec3 d, float len, float rad, int depth) {
        vec3 e = p + d * len;
        appendTube(m, p, e, rad, rad * 0.75f, 5, mixC(base, tip, depth / 3.f), mixC(base, tip, (depth + 1) / 3.f));
        if (depth >= 3) {
            appendBlob(m, e, {rad * 1.1f, rad * 1.1f, rad * 1.1f}, 0, uint32_t(r.next()), 0.f, tip, 0.f);
            return;
        }
        int kids = 2 + (r.uniform() < 0.4f ? 1 : 0);
        for (int k = 0; k < kids; ++k) {
            vec3 j = {r.range(-1.f, 1.f), r.range(-0.2f, 0.6f), r.range(-1.f, 1.f)};
            vec3 nd = normalize(d + j * 0.65f + vec3(0, 0.35f, 0));
            branch(e, nd, len * r.range(0.62f, 0.82f), rad * 0.72f, depth + 1);
        }
    };
    int trunks = 2 + int(r.uniform() * 2);
    for (int k = 0; k < trunks; ++k) {
        vec3 d = normalize(vec3(r.range(-0.5f, 0.5f), 1.f, r.range(-0.5f, 0.5f)));
        branch({r.range(-0.002f, 0.002f), -0.001f, r.range(-0.002f, 0.002f)}, d, r.range(0.007f, 0.011f), 0.0017f, 0);
    }
    return m;
}

MeshData makeShell(Rgba c) {
    MeshData m;
    const int ribs = 10;
    const float R = 0.0075f;
    vec3 hinge = {0, 0.0012f, -0.0035f};
    Rgba light = shadeC(c, 1.12f), dark = shadeC(c, 0.82f);
    std::vector<vec3> mid, rim;
    for (int k = 0; k <= ribs * 2; ++k) {
        float a = -1.25f + 2.5f * k / (ribs * 2);
        bool ridge = (k & 1) == 0;
        mid.push_back({std::sin(a) * R * 0.55f, ridge ? 0.0026f : 0.0018f, std::cos(a) * R * 0.55f - 0.0035f});
        rim.push_back({std::sin(a) * R, ridge ? 0.0011f : 0.0005f, std::cos(a) * R - 0.0035f});
    }
    for (size_t k = 0; k + 1 < mid.size(); ++k) {
        appendTriFlat(m, hinge, mid[k + 1], mid[k], dark);
        appendTriFlat(m, mid[k], mid[k + 1], rim[k], (k & 1) ? c : light);
        appendTriFlat(m, mid[k + 1], rim[k + 1], rim[k], (k & 1) ? light : c);
    }
    appendTriFlat(m, hinge, {-0.0025f, 0.0008f, -0.0042f}, {0, 0.001f, -0.0047f}, dark);
    appendTriFlat(m, hinge, {0, 0.001f, -0.0047f}, {0.0025f, 0.0008f, -0.0042f}, dark);
    return m;
}

MeshData makeStarfish(Rgba c) {
    MeshData m;
    vec3 top = {0, 0.0026f, 0};
    for (int k = 0; k < 5; ++k) {
        float a = 2 * kPi * k / 5, al = a - kPi / 5, ar = a + kPi / 5;
        vec3 tip = {std::cos(a) * 0.0095f, 0.0006f, std::sin(a) * 0.0095f};
        vec3 mid = {std::cos(a) * 0.005f, 0.0019f, std::sin(a) * 0.005f};
        vec3 l = {std::cos(al) * 0.0027f, 0.0015f, std::sin(al) * 0.0027f};
        vec3 r = {std::cos(ar) * 0.0027f, 0.0015f, std::sin(ar) * 0.0027f};
        Rgba c2 = shadeC(c, 1.08f);
        appendTriFlat(m, top, mid, l, c);
        appendTriFlat(m, top, r, mid, c2);
        appendTriFlat(m, l, mid, tip, shadeC(c, 0.95f));
        appendTriFlat(m, mid, r, tip, c2);
    }
    return m;
}

MeshData makeRock(uint32_t seed, vec3 radii) {
    MeshData m;
    std::vector<vec3> v;
    std::vector<uint32_t> f;
    icosphere(radii.x > 0.04f ? 2 : 1, v, f);
    float so = float(seed % 1013) * 0.37f;
    for (vec3& p : v) {
        float n = noise3(p * 1.7f + vec3(so, 0.3f * so, 0)) - 0.5f;
        float n2 = noise3(p * 4.1f + vec3(0, so, 1.3f)) - 0.5f;
        p = p * (1.f + 0.42f * n + 0.14f * n2);
        if (p.y < -0.35f) p.y = -0.35f + (p.y + 0.35f) * 0.25f;
        p = {p.x * radii.x, p.y * radii.y, p.z * radii.z};
    }
    Rgba base = hash2(int(seed % 100000), 3) < 0.5f ? rgb(0.64f, 0.58f, 0.52f) : rgb(0.58f, 0.53f, 0.49f);
    for (size_t k = 0; k < f.size(); k += 3) {
        vec3 a = v[f[k]], b = v[f[k + 1]], c = v[f[k + 2]];
        vec3 n = normalize(cross(b - a, c - a));
        float h = hash2(int(k) + int(seed % 7777), int(seed % 100000));
        appendTriFlat(m, a, b, c, shadeC(base, (0.82f + 0.30f * h) * (1.f + 0.10f * n.y)));
    }
    return m;
}

MeshData makeBasket() {
    MeshData m;
    const int seg = 48, rings = 7;
    const float H = 0.040f, R0 = 0.044f, R1 = 0.053f, wall = 0.0035f;
    auto rad = [&](float y) { const float t = y / H; return R0 + (R1 - R0) * t + 0.002f * std::sin(t * kPi); };   // a gentle belly
    const Rgba light = rgb(0.83f, 0.67f, 0.44f), dark = rgb(0.72f, 0.53f, 0.30f), inside = rgb(0.54f, 0.38f, 0.22f);   // #D3AB70, #B7874D, #896139
    // The woven wall: each cell an over or under strand, the over ones standing a little proud and lighter.
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < seg; ++s) {
            const float y0 = H * r / rings, y1 = H * (r + 1) / rings;
            const float t0 = 2 * kPi * s / seg, t1 = 2 * kPi * (s + 1) / seg, tm = 0.5f * (t0 + t1);
            const bool over = ((s / 3) + r) % 2 == 0;   // strands three cells long
            const float out = over ? 0.0013f : 0.f;
            const float j = 0.92f + 0.16f * float((s * 37 + r * 91) % 7) / 6.f;
            const Rgba c = shadeC(over ? light : dark, j);
            auto P = [&](float t, float y) { const float rr = rad(y) + out; return vec3(std::cos(t) * rr, y, std::sin(t) * rr); };
            const vec3 n = normalize(vec3(std::cos(tm), 0.12f, std::sin(tm)));
            quad(m, P(t0, y0), P(t0, y1), P(t1, y1), P(t1, y0), n, c);
            if (over) {   // the strand's top and bottom edges and its ends, so it reads as a rounded strip with no gaps
                const vec3 a = P(t0, y1), b = P(t1, y1), a0 = P(t0, y0), b0 = P(t1, y0);
                const vec3 a2 = {std::cos(t0) * rad(y1), y1, std::sin(t0) * rad(y1)}, b2 = {std::cos(t1) * rad(y1), y1, std::sin(t1) * rad(y1)};
                const vec3 c2 = {std::cos(t0) * rad(y0), y0, std::sin(t0) * rad(y0)}, d2 = {std::cos(t1) * rad(y0), y0, std::sin(t1) * rad(y0)};
                quad(m, a2, a, b, b2, {0, 1, 0}, shadeC(c, 1.04f));
                quad(m, d2, b0, a0, c2, {0, -1, 0}, shadeC(c, 0.85f));
                if ((s % 3) == 0) quad(m, c2, a0, a, a2, normalize(vec3(-std::sin(t0), 0, std::cos(t0)) * -1.f), shadeC(c, 0.9f));
                if ((s % 3) == 2) quad(m, b2, b, b0, d2, normalize(vec3(-std::sin(t1), 0, std::cos(t1))), shadeC(c, 0.9f));
            }
            // The inside wall, darker, facing in.
            auto Q = [&](float t, float y) { const float rr = rad(y) - wall; return vec3(std::cos(t) * rr, y, std::sin(t) * rr); };
            const vec3 ni = {-std::cos(tm), 0, -std::sin(tm)};
            quad(m, Q(t0, y0), Q(t1, y0), Q(t1, y1), Q(t0, y1), ni, shadeC(inside, 0.94f + 0.12f * float((s * 13 + r * 7) % 5) / 4.f));
        }
    // The floor inside and the base underneath.
    const float fy = 0.004f;
    for (int s = 0; s < seg; ++s) {
        const float t0 = 2 * kPi * s / seg, t1 = 2 * kPi * (s + 1) / seg;
        const float ri = rad(fy) - wall, rb = rad(0);
        const vec3 c0 = {0, fy, 0}, a = {std::cos(t0) * ri, fy, std::sin(t0) * ri}, b = {std::cos(t1) * ri, fy, std::sin(t1) * ri};
        const Rgba linen = rgb(0.70f, 0.65f, 0.56f);
        quad(m, c0, b, a, c0, {0, 1, 0}, linen);
        const vec3 a2 = {std::cos(t0) * (ri - 0.0005f), fy + 0.009f, std::sin(t0) * (ri - 0.0005f)}, b2 = {std::cos(t1) * (ri - 0.0005f), fy + 0.009f, std::sin(t1) * (ri - 0.0005f)};
        quad(m, a, b, b2, a2, normalize(vec3(-std::cos(t0), 0.4f, -std::sin(t0))), shadeC(linen, 0.9f));
        const vec3 u = {0, 0, 0}, ua = {std::cos(t0) * rb, 0, std::sin(t0) * rb}, ub = {std::cos(t1) * rb, 0, std::sin(t1) * rb};
        quad(m, u, ua, ub, u, {0, -1, 0}, dark);
    }
    // A brass band two thirds up.
    const float by = H * 0.68f;
    for (int s = 0; s < seg; ++s) {
        const float t0 = 2 * kPi * s / seg, t1 = 2 * kPi * (s + 1) / seg, tm = 0.5f * (t0 + t1);
        const float rb = rad(by) + 0.0017f;
        const vec3 a = {std::cos(t0) * rb, by - 0.0022f, std::sin(t0) * rb}, b = {std::cos(t1) * rb, by - 0.0022f, std::sin(t1) * rb};
        const vec3 a1 = a + vec3(0, 0.0044f, 0), b1 = b + vec3(0, 0.0044f, 0);
        quad(m, a, a1, b1, b, {std::cos(tm), 0, std::sin(tm)}, shadeC(rgb(0.78f, 0.62f, 0.30f), (s % 3) ? 1.f : 1.12f));
    }
    // The rolled rim: a twisted tube of the two wicker tones.
    const int tubeSeg = 8;
    const float tr = 0.0042f, rc = rad(H) - wall * 0.5f;
    for (int s = 0; s < seg; ++s)
        for (int k = 0; k < tubeSeg; ++k) {
            const float t0 = 2 * kPi * s / seg, t1 = 2 * kPi * (s + 1) / seg;
            const float p0 = 2 * kPi * k / tubeSeg, p1 = 2 * kPi * (k + 1) / tubeSeg, pm = 0.5f * (p0 + p1), tm = 0.5f * (t0 + t1);
            auto T = [&](float t, float p) {
                const float rr = rc + std::cos(p) * tr;
                return vec3(std::cos(t) * rr, H + std::sin(p) * tr, std::sin(t) * rr);
            };
            const vec3 n = normalize(vec3(std::cos(tm) * std::cos(pm), std::sin(pm), std::sin(tm) * std::cos(pm)));
            const bool twist = ((s + k) / 2) % 2 == 0;
            quad(m, T(t0, p0), T(t0, p1), T(t1, p1), T(t1, p0), n, twist ? light : shadeC(dark, 1.1f));
        }
    // Two woven ear handles standing on the rim, left and right (the one on the inner side is the basket's button).
    for (int side = -1; side <= 1; side += 2) {
        const float x = float(side) * rc, zc = 0.018f;   // its feet in the rim
        const int n = 12;
        for (int k = 0; k < n; ++k) {
            const float a0 = kPi * k / n, a1 = kPi * (k + 1) / n;
            const vec3 p0 = {x + float(side) * 0.006f * std::sin(a0), H + 0.020f * std::sin(a0), zc + 0.016f * std::cos(a0)};
            const vec3 p1 = {x + float(side) * 0.006f * std::sin(a1), H + 0.020f * std::sin(a1), zc + 0.016f * std::cos(a1)};
            const Rgba c = (k % 2) ? light : shadeC(dark, 1.1f);
            appendTube(m, p0, p1, 0.0032f, 0.0032f, 8, c, c);
        }
    }
    return m;
}

// ---- props ----
MeshData makeUmbrella(Rgba a, Rgba b) {
    MeshData m;
    const float H = 0.115f, R = 0.058f, rise = 0.016f;
    Rgba pole = rgb(0.92f, 0.92f, 0.90f);
    appendTube(m, {0, -0.02f, 0}, {0, H + rise, 0}, 0.0017f, 0.0015f, 8, pole, pole);
    const int seg = 16;
    vec3 apex = {0, H + rise, 0};
    for (int s = 0; s < seg; ++s) {
        float t0 = 2 * kPi * s / seg, t1 = 2 * kPi * (s + 1) / seg, tm = 0.5f * (t0 + t1);
        vec3 p0 = {std::cos(t0) * R, H, std::sin(t0) * R}, p1 = {std::cos(t1) * R, H, std::sin(t1) * R};
        vec3 pm = {std::cos(tm) * R * 0.97f, H + 0.002f, std::sin(tm) * R * 0.97f};
        Rgba c = ((s / 2) % 2) ? a : b;
        appendTriFlat(m, apex, pm, p0, c);
        appendTriFlat(m, apex, p1, pm, c);
        vec3 d0 = p0 + vec3(0, -0.006f, 0), d1 = p1 + vec3(0, -0.006f, 0);
        appendTriFlat(m, p0, pm, d0, shadeC(c, 0.9f));
        appendTriFlat(m, pm, p1, d1, shadeC(c, 0.9f));
        appendTriFlat(m, pm, d1, d0, shadeC(c, 0.9f));
    }
    appendBlob(m, apex + vec3(0, 0.002f, 0), {0.003f, 0.003f, 0.003f}, 0, 1, 0.f, pole, 0.f);
    return m;
}

MeshData makeBall() {
    MeshData m;
    const float r = 0.018f;
    const int seg = 24, rings = 12;
    Rgba white = rgb(0.88f, 0.88f, 0.83f);
    Rgba gores[6] = {rgb(0.66f, 0.27f, 0.22f), white, rgb(0.10f, 0.38f, 0.35f), white, rgb(0.76f, 0.63f, 0.30f), white};
    auto P = [&](int kk, int ss) {
        float th = kPi * kk / rings, ph = 2 * kPi * ss / seg;
        return vec3(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph));
    };
    for (int k = 0; k < rings; ++k)
        for (int s = 0; s < seg; ++s) {
            Rgba c = (k == 0 || k == rings - 1) ? white : gores[(s * 6) / seg];
            vec3 a = P(k, s), b = P(k, s + 1), d = P(k + 1, s), e = P(k + 1, s + 1);
            uint32_t base = uint32_t(m.v.size());
            pushV(m, a * r, a, c); pushV(m, b * r, b, c); pushV(m, d * r, d, c); pushV(m, e * r, e, c);
            m.i.insert(m.i.end(), {base, base + 1, base + 2, base + 1, base + 3, base + 2});
        }
    return m;
}

MeshData makeBuoy() {
    MeshData m;
    Rgba red = rgb(0.90f, 0.16f, 0.12f), white = rgb(0.95f, 0.95f, 0.93f);
    appendLathe(m, {{0.f, -0.006f}, {0.0085f, -0.004f}, {0.0095f, 0.f}, {0.0085f, 0.004f}, {0.0045f, 0.006f}}, 14, red);
    appendLathe(m, {{0.0045f, 0.006f}, {0.0040f, 0.012f}}, 10, white);
    appendLathe(m, {{0.0040f, 0.012f}, {0.0035f, 0.018f}, {0.f, 0.021f}}, 10, red);
    appendBlob(m, {0, 0.0225f, 0}, {0.0018f, 0.0018f, 0.0018f}, 0, 2, 0.f, rgb(1.f, 0.95f, 0.6f), 0.f);
    return m;
}

MeshData makeBoat() {
    MeshData m;
    // Small sailing dinghy, bow toward -Z, lofted from stations.
    const int st = 7;
    Rgba hull = rgb(0.55f, 0.32f, 0.18f), trim = rgb(0.95f, 0.93f, 0.88f);
    std::vector<std::vector<vec3>> secs;
    for (int k = 0; k < st; ++k) {
        float t = float(k) / (st - 1);
        float z = lerpf(0.022f, -0.026f, t);
        float wv = 0.0105f * std::sqrt(std::max(0.f, std::sin(kPi * (0.15f + 0.85f * t))));
        float d = 0.006f * std::sqrt(std::max(0.f, std::sin(kPi * (0.1f + 0.9f * t))));
        secs.push_back({{-wv, 0.004f, z}, {-wv * 0.7f, -d * 0.6f, z}, {0, -d, z}, {wv * 0.7f, -d * 0.6f, z}, {wv, 0.004f, z}});
    }
    for (int k = 0; k + 1 < st; ++k)
        for (int p = 0; p + 1 < 5; ++p) {
            appendTriFlat(m, secs[k][p], secs[k + 1][p], secs[k + 1][p + 1], hull);
            appendTriFlat(m, secs[k][p], secs[k + 1][p + 1], secs[k][p + 1], hull);
        }
    for (int k = 0; k + 1 < st; ++k) {
        appendTriFlat(m, secs[k][0], secs[k][4], secs[k + 1][4], trim);
        appendTriFlat(m, secs[k][0], secs[k + 1][4], secs[k + 1][0], trim);
    }
    appendTube(m, {0, 0.004f, -0.004f}, {0, 0.050f, -0.004f}, 0.0009f, 0.0007f, 6, hull, hull);
    Rgba sail = rgb(0.97f, 0.96f, 0.92f), jib = rgb(0.90f, 0.22f, 0.16f);
    appendTriFlat(m, {0, 0.048f, -0.003f}, {0, 0.008f, -0.003f}, {0, 0.008f, 0.019f}, sail);
    appendTriFlat(m, {0, 0.048f, -0.0035f}, {0, 0.008f, 0.019f}, {0, 0.008f, -0.0035f}, sail);
    appendTriFlat(m, {0, 0.040f, -0.005f}, {0, 0.008f, -0.024f}, {0, 0.008f, -0.006f}, jib);
    appendTriFlat(m, {0, 0.040f, -0.005f}, {0, 0.008f, -0.006f}, {0, 0.008f, -0.024f}, jib);
    return m;
}

MeshData makeTorch() {
    MeshData m;
    Rgba bamboo = rgb(0.62f, 0.48f, 0.26f), dark = rgb(0.32f, 0.22f, 0.12f);
    appendTube(m, {0, -0.015f, 0}, {0, 0.060f, 0}, 0.0022f, 0.0020f, 8, bamboo, bamboo);
    appendTube(m, {0, 0.020f, 0}, {0, 0.022f, 0}, 0.0026f, 0.0026f, 8, dark, dark);
    appendTube(m, {0, 0.040f, 0}, {0, 0.042f, 0}, 0.0025f, 0.0025f, 8, dark, dark);
    appendLathe(m, {{0.0022f, 0.058f}, {0.0045f, 0.064f}, {0.0048f, 0.070f}, {0.0040f, 0.071f}}, 10, dark);
    return m;
}

MeshData makeBucket() {
    MeshData m;
    // Tower mould, open end at the origin, body along +Y; it is drawn upside down to stamp.
    Rgba c = rgb(0.40f, 0.48f, 0.54f), in = rgb(0.30f, 0.37f, 0.43f), handle = rgb(0.72f, 0.60f, 0.28f);
    appendLathe(m, {{0.033f, 0.f}, {0.034f, 0.002f}, {0.031f, 0.004f}, {0.027f, 0.052f}, {0.f, 0.054f}}, 24, c);
    for (int k = 0; k < 8; ++k) {
        float a0 = 2 * kPi * k / 8, a1 = a0 + 2 * kPi / 16;
        vec3 p0 = {std::cos(a0) * 0.030f, 0.004f, std::sin(a0) * 0.030f}, p1 = {std::cos(a1) * 0.030f, 0.004f, std::sin(a1) * 0.030f};
        appendTriFlat(m, p0, p1, p1 + vec3(0, 0.008f, 0), in);
        appendTriFlat(m, p0, p1 + vec3(0, 0.008f, 0), p0 + vec3(0, 0.008f, 0), in);
    }
    // Handle hoop over the open end (below the rim here; above it once the bucket is upright).
    const int hs = 12;
    for (int k = 0; k < hs; ++k) {
        float a0 = kPi * k / hs, a1 = kPi * (k + 1) / hs;
        vec3 p0 = {std::cos(a0) * 0.0345f, 0.003f - std::sin(a0) * 0.024f, 0}, p1 = {std::cos(a1) * 0.0345f, 0.003f - std::sin(a1) * 0.024f, 0};
        appendTube(m, p0, p1, 0.0014f, 0.0014f, 6, handle, handle);
    }
    return m;
}

MeshData makeRake() {
    MeshData m;
    Rgba handle = rgb(0.56f, 0.38f, 0.22f), head = rgb(0.74f, 0.62f, 0.30f);
    appendCylZ(m, 0, 0, 0.04f, -0.14f, 0.0075f, 0.0070f, 10, handle, true);
    appendBox(m, {-0.045f, -0.004f, -0.150f}, {0.045f, 0.006f, -0.138f}, head);
    for (int k = 0; k < 7; ++k) {
        float x = -0.039f + k * 0.013f;
        appendBox(m, {x - 0.0018f, -0.028f, -0.147f}, {x + 0.0018f, -0.004f, -0.141f}, head);
    }
    return m;
}


// ---- garden plants ----
MeshData makeFlower(uint32_t seed, Rgba petal, Rgba centre, float height, bool crystal) {
    MeshData m;
    Rng r(seed * 2654435761u + 13);
    Rgba stem = rgb(0.22f, 0.45f, 0.14f), leaf = rgb(0.30f, 0.55f, 0.18f);
    float lean = r.range(-0.004f, 0.004f);
    vec3 top = {lean, height, r.range(-0.003f, 0.003f)};
    appendTube(m, {0, -0.002f, 0}, top, 0.0011f, 0.0008f, 5, stem, stem);
    for (int k = 0; k < 3; ++k) {
        float a = r.range(0, 2 * kPi);
        appendBlade(m, {0, height * r.range(0.05f, 0.3f), 0}, {std::cos(a), std::sin(a)}, height * 0.45f, 0.0022f, 1.4f, stem, leaf, 2);
    }
    // Head: a ring of petals tipped up a little, around a domed centre.
    int petals = crystal ? 6 : 9;
    float pr = crystal ? 0.0065f : 0.0075f;
    vec3 up = normalize(vec3(lean * 20.f, 1.f, 0.25f));
    vec3 u = normalize(cross(up, vec3(0, 0, 1))), v = cross(up, u);
    for (int k = 0; k < petals; ++k) {
        float a0 = 2 * kPi * k / petals, a1 = a0 + 2 * kPi / petals * (crystal ? 0.55f : 0.8f), am = 0.5f * (a0 + a1);
        vec3 b0 = top + (u * std::cos(a0) + v * std::sin(a0)) * (pr * 0.25f);
        vec3 b1 = top + (u * std::cos(a1) + v * std::sin(a1)) * (pr * 0.25f);
        vec3 tip = top + (u * std::cos(am) + v * std::sin(am)) * pr + up * (crystal ? 0.004f : 0.0015f);
        appendTriFlat(m, b0, b1, tip, (k & 1) ? petal : shadeC(petal, 0.88f));
        appendTriFlat(m, b1, b0, tip, shadeC(petal, 0.8f));
    }
    appendBlob(m, top + up * 0.0008f, {pr * 0.3f, pr * 0.22f, pr * 0.3f}, 0, seed, 0.f, centre, 0.2f);
    return m;
}

MeshData makeCactus(uint32_t seed) {
    MeshData m;
    Rng r(seed * 40503u + 3);
    Rgba g0 = rgb(0.24f, 0.50f, 0.26f);
    float hgt = r.range(0.016f, 0.024f);
    appendBlob(m, {0, hgt * 0.5f, 0}, {0.0055f, hgt * 0.55f, 0.0055f}, 1, seed, 0.15f, g0, 0.25f);
    int arms = 1 + int(r.uniform() * 2);
    for (int k = 0; k < arms; ++k) {
        float a = r.range(0, 2 * kPi), y = hgt * r.range(0.35f, 0.6f);
        vec3 e = {std::cos(a) * 0.009f, y, std::sin(a) * 0.009f};
        appendTube(m, {0, y - 0.002f, 0}, e, 0.0028f, 0.0028f, 6, g0, g0);
        appendBlob(m, e + vec3(0, 0.004f, 0), {0.0032f, 0.0065f, 0.0032f}, 0, seed + k, 0.1f, shadeC(g0, 1.08f), 0.2f);
    }
    appendBlob(m, {0, hgt + 0.0015f, 0}, {0.0026f, 0.0018f, 0.0026f}, 0, seed, 0.f, rgb(0.98f, 0.45f, 0.62f), 0.f);
    return m;
}

MeshData makeReed(uint32_t seed) {
    MeshData m;
    Rng r(seed * 69069u + 1);
    for (int k = 0; k < 5; ++k) {
        float a = r.range(0, 2 * kPi);
        appendBlade(m, {r.range(-0.002f, 0.002f), 0, r.range(-0.002f, 0.002f)}, {std::cos(a), std::sin(a)}, r.range(0.035f, 0.055f),
                    0.0015f, r.range(0.08f, 0.3f), rgb(0.18f, 0.38f, 0.14f), rgb(0.42f, 0.60f, 0.24f), 4);
    }
    for (int k = 0; k < 2; ++k) {
        vec3 b = {r.range(-0.002f, 0.002f), 0, r.range(-0.002f, 0.002f)};
        vec3 t = b + vec3(r.range(-0.004f, 0.004f), r.range(0.045f, 0.060f), r.range(-0.004f, 0.004f));
        appendTube(m, b, t, 0.0007f, 0.0006f, 5, rgb(0.40f, 0.52f, 0.22f), rgb(0.40f, 0.52f, 0.22f));
        vec3 d = normalize(t - b);
        appendTube(m, t - d * 0.011f, t - d * 0.002f, 0.0019f, 0.0019f, 6, rgb(0.36f, 0.22f, 0.12f), rgb(0.42f, 0.26f, 0.14f));
    }
    return m;
}

MeshData makeSeedPouch() {
    MeshData m;
    Rgba cloth = rgb(0.86f, 0.76f, 0.58f), tie = rgb(0.55f, 0.32f, 0.20f);
    appendLathe(m, {{0.f, 0.f}, {0.014f, 0.001f}, {0.019f, 0.010f}, {0.018f, 0.024f}, {0.010f, 0.034f}, {0.008f, 0.037f}}, 14, cloth);
    appendLathe(m, {{0.0085f, 0.036f}, {0.0095f, 0.038f}, {0.0085f, 0.040f}}, 12, tie);
    appendLathe(m, {{0.008f, 0.040f}, {0.013f, 0.047f}, {0.012f, 0.048f}}, 14, shadeC(cloth, 1.05f));
    return m;
}

MeshData makeFence() {
    MeshData m;
    Rgba wood = rgb(0.78f, 0.62f, 0.42f), dark = rgb(0.62f, 0.46f, 0.30f);
    for (int k = 0; k < 3; ++k) {
        float x = -0.028f + k * 0.028f;
        appendBox(m, {x - 0.002f, -0.012f, -0.002f}, {x + 0.002f, 0.026f, 0.002f}, wood);
        appendTriFlat(m, {x - 0.002f, 0.026f, 0.002f}, {x + 0.002f, 0.026f, 0.002f}, {x, 0.030f, 0}, wood);
        appendTriFlat(m, {x + 0.002f, 0.026f, -0.002f}, {x - 0.002f, 0.026f, -0.002f}, {x, 0.030f, 0}, dark);
    }
    appendBox(m, {-0.033f, 0.008f, -0.0012f}, {0.033f, 0.012f, 0.0012f}, dark);
    appendBox(m, {-0.033f, 0.018f, -0.0012f}, {0.033f, 0.022f, 0.0012f}, dark);
    return m;
}

MeshData makeHut() {
    MeshData m;
    // A little round critter house: clay wall, thatched cone roof, a dark doorway.
    Rgba wall = rgb(0.84f, 0.72f, 0.56f), thatch = rgb(0.72f, 0.56f, 0.26f), door = rgb(0.16f, 0.10f, 0.07f);
    appendLathe(m, {{0.019f, -0.010f}, {0.020f, 0.0f}, {0.019f, 0.018f}}, 14, wall);
    const int seg = 12;
    vec3 apex = {0, 0.042f, 0};
    for (int s = 0; s < seg; ++s) {
        float a0 = 2 * kPi * s / seg, a1 = 2 * kPi * (s + 1) / seg;
        vec3 p0 = {std::cos(a0) * 0.026f, 0.016f, std::sin(a0) * 0.026f}, p1 = {std::cos(a1) * 0.026f, 0.016f, std::sin(a1) * 0.026f};
        appendTriFlat(m, apex, p1, p0, shadeC(thatch, (s & 1) ? 1.0f : 0.88f));
    }
    for (int k = 0; k < 6; ++k) {
        float a0 = kPi * k / 6, a1 = kPi * (k + 1) / 6;
        vec3 c = {0, 0.0f, 0.0202f};
        appendTriFlat(m, c, {std::cos(a0) * 0.007f, std::sin(a0) * 0.012f, 0.0202f}, {std::cos(a1) * 0.007f, std::sin(a1) * 0.012f, 0.0202f}, door);
    }
    appendBlob(m, apex, {0.0025f, 0.0025f, 0.0025f}, 0, 3, 0.f, rgb(0.66f, 0.27f, 0.22f), 0.f);
    return m;
}


// ---- Scuttlebug ----
MeshData makeCrabBody() {
    MeshData m;
    Rgba shell = rgb(0.94f, 0.50f, 0.22f), belly = rgb(0.98f, 0.82f, 0.62f), black = rgb(0.06f, 0.05f, 0.05f), white = rgb(1, 1, 1);
    // Shell: a wide, flattened dome, paler underneath.
    std::vector<vec3> v;
    std::vector<uint32_t> f;
    icosphere(2, v, f);
    for (size_t k = 0; k < f.size(); k += 3) {
        vec3 p[3];
        for (int j = 0; j < 3; ++j) {
            vec3 q = v[f[k + j]];
            float wide = 1.f + 0.18f * (1.f - std::fabs(q.z));   // broader across than front to back
            p[j] = {q.x * 0.0078f * wide, 0.0046f + q.y * (q.y > 0 ? 0.0036f : 0.0022f), q.z * 0.0058f};
        }
        vec3 n = normalize(cross(p[1] - p[0], p[2] - p[0]));
        float spot = hash2(int(k), 91) < 0.12f && n.y > 0.5f ? 0.82f : 1.f;   // a few darker flecks on top
        appendTriFlat(m, p[0], p[1], p[2], n.y < -0.2f ? belly : shadeC(shell, spot * (0.92f + 0.14f * n.y)));
    }
    // Eyes on stalks, with a glint.
    for (int s = -1; s <= 1; s += 2) {
        vec3 base = {s * 0.0026f, 0.0068f, 0.0040f}, top = {s * 0.0030f, 0.0112f, 0.0046f};
        appendTube(m, base, top, 0.0006f, 0.0006f, 5, shell, shell);
        appendBlob(m, top, {0.0014f, 0.0014f, 0.0014f}, 1, 5, 0.f, black, 0.f);
        appendBlob(m, top + vec3(s * 0.0004f, 0.0006f, 0.0010f), {0.0004f, 0.0004f, 0.0004f}, 0, 7, 0.f, white, 0.f);
    }
    return m;
}

MeshData makeCrabLeg() {
    MeshData m;
    Rgba c0 = rgb(0.92f, 0.46f, 0.20f), c1 = rgb(0.98f, 0.70f, 0.42f);
    vec3 knee = {0.0052f, 0.0016f, 0}, foot = {0.0086f, -0.0045f, 0};
    appendTube(m, {0, 0, 0}, knee, 0.0009f, 0.0008f, 5, c0, c0);
    appendTube(m, knee, foot, 0.0008f, 0.0003f, 5, c0, c1);
    return m;
}

MeshData makeCrabClaw() {
    MeshData m;
    Rgba c0 = rgb(0.94f, 0.50f, 0.22f), tip = rgb(1.0f, 0.86f, 0.70f);
    appendTube(m, {0, 0, 0}, {0.0012f, 0.0006f, 0.0036f}, 0.0010f, 0.0010f, 5, c0, c0);
    // Pincer: a fat palm and two fingers.
    appendBlob(m, {0.0014f, 0.0008f, 0.0052f}, {0.0019f, 0.0016f, 0.0022f}, 1, 3, 0.1f, c0, 0.15f);
    appendBlob(m, {0.0012f, 0.0018f, 0.0074f}, {0.0008f, 0.0007f, 0.0018f}, 0, 4, 0.f, tip, 0.f);
    appendBlob(m, {0.0016f, 0.0001f, 0.0072f}, {0.0007f, 0.0006f, 0.0016f}, 0, 6, 0.f, tip, 0.f);
    return m;
}

MeshData makeHoe() {
    using namespace ToolGeo;
    MeshData m;
    Rgba handle = rgb(0.28f, 0.40f, 0.26f), steel = rgb(0.58f, 0.62f, 0.70f);
    appendCylZ(m, 0, 0, 0.04f, -0.14f, 0.0075f, 0.0070f, 10, handle, true);
    appendBox(m, {-0.006f, -0.012f, kHoeBladeZ - 0.004f}, {0.006f, 0.008f, -0.136f}, steel);                       // the neck
    appendBox(m, {-kHoeBladeHalf, kHoeBladeY, kHoeBladeZ - 0.0025f}, {kHoeBladeHalf, -0.006f, kHoeBladeZ + 0.0025f}, steel);   // the blade
    return m;
}

MeshData makeShears() {
    MeshData m;
    Rgba grip = rgb(0.38f, 0.32f, 0.46f), steel = rgb(0.66f, 0.70f, 0.76f);
    // Two blades, slightly open, meeting at the pivot.
    appendBox(m, {-0.010f, -0.002f, -0.125f}, {-0.001f, 0.003f, -0.020f}, steel);
    appendBox(m, {0.001f, -0.003f, -0.125f}, {0.010f, 0.002f, -0.020f}, steel);
    appendBox(m, {-0.007f, -0.005f, -0.024f}, {0.007f, 0.005f, -0.014f}, rgb(0.25f, 0.25f, 0.28f));   // pivot
    // Handles.
    appendCylZ(m, -0.014f, 0, 0.065f, -0.016f, 0.0065f, 0.0055f, 8, grip, true);
    appendCylZ(m, 0.014f, 0, 0.065f, -0.016f, 0.0065f, 0.0055f, 8, grip, true);
    return m;
}

namespace {
// A soft ellipsoid: centre, radii.
void addBlob(MeshData& m, vec3 c, vec3 r, Rgba col, int seg = 10, int rings = 6) {
    uint32_t base = uint32_t(m.v.size());
    for (int ri = 0; ri <= rings; ++ri) {
        float ph = kPi * ri / rings;
        for (int k = 0; k <= seg; ++k) {
            float th = 2 * kPi * k / seg;
            vec3 n = {std::sin(ph) * std::cos(th), std::cos(ph), std::sin(ph) * std::sin(th)};
            vec3 nn = normalize(vec3(n.x / r.x, n.y / r.y, n.z / r.z));
            Vertex v;
            v.px = c.x + n.x * r.x; v.py = c.y + n.y * r.y; v.pz = c.z + n.z * r.z;
            v.nx = nn.x; v.ny = nn.y; v.nz = nn.z;
            v.r = col.r; v.g = col.g; v.b = col.b; v.a = col.a;
            m.v.push_back(v);
        }
    }
    for (int ri = 0; ri < rings; ++ri)
        for (int k = 0; k < seg; ++k) {
            uint32_t q = base + ri * (seg + 1) + k;
            m.i.insert(m.i.end(), {q, q + seg + 1, q + 1, q + 1, q + seg + 1, q + seg + 2});
        }
}
}  // namespace

MeshData makeVisitor(int species) {
    MeshData m;
    const Rgba eye = rgb(0.06f, 0.05f, 0.05f);
    if (species == 0) {   // Cloverbun: a round rabbit
        Rgba fur = rgb(0.80f, 0.66f, 0.48f), pale = rgb(0.96f, 0.93f, 0.86f), ear = rgb(0.86f, 0.62f, 0.56f);
        addBlob(m, {0, 0.0085f, 0}, {0.0080f, 0.0080f, 0.0110f}, fur);
        addBlob(m, {0, 0.0140f, 0.0105f}, {0.0062f, 0.0060f, 0.0066f}, fur);
        addBlob(m, {0, 0.0060f, 0.0040f}, {0.0058f, 0.0045f, 0.0070f}, pale);            // belly
        for (float sx : {-1.f, 1.f}) {
            addBlob(m, {sx * 0.0030f, 0.0245f, 0.0085f}, {0.0019f, 0.0072f, 0.0026f}, fur, 8, 5);
            addBlob(m, {sx * 0.0030f, 0.0245f, 0.0096f}, {0.0010f, 0.0055f, 0.0012f}, ear, 6, 4);
            addBlob(m, {sx * 0.0040f, 0.0150f, 0.0155f}, {0.0010f, 0.0011f, 0.0008f}, eye, 6, 4);
            addBlob(m, {sx * 0.0048f, 0.0030f, -0.0040f}, {0.0030f, 0.0030f, 0.0052f}, fur, 8, 5);   // haunches
        }
        addBlob(m, {0, 0.0100f, -0.0112f}, {0.0032f, 0.0032f, 0.0030f}, pale, 8, 5);     // tail
        addBlob(m, {0, 0.0128f, 0.0168f}, {0.0012f, 0.0010f, 0.0010f}, rgb(0.75f, 0.42f, 0.42f), 6, 4);
    } else if (species == 1) {   // Pipmouse
        Rgba fur = rgb(0.56f, 0.52f, 0.49f), pale = rgb(0.86f, 0.80f, 0.76f), ear = rgb(0.80f, 0.62f, 0.60f);
        addBlob(m, {0, 0.0048f, 0}, {0.0044f, 0.0044f, 0.0070f}, fur);
        addBlob(m, {0, 0.0050f, 0.0068f}, {0.0034f, 0.0033f, 0.0046f}, fur);
        addBlob(m, {0, 0.0042f, 0.0110f}, {0.0012f, 0.0011f, 0.0016f}, pale, 6, 4);      // nose
        for (float sx : {-1.f, 1.f}) {
            addBlob(m, {sx * 0.0030f, 0.0092f, 0.0058f}, {0.0022f, 0.0022f, 0.0007f}, ear, 8, 4);
            addBlob(m, {sx * 0.0022f, 0.0062f, 0.0098f}, {0.0006f, 0.0007f, 0.0005f}, eye, 6, 4);
        }
        appendCylZ(m, 0, 0.0030f, -0.0065f, -0.0200f, 0.0007f, 0.0003f, 6, ear, true);   // tail
    } else if (species == 2) {   // Croakle: a squat toad
        Rgba skin = rgb(0.40f, 0.50f, 0.22f), belly = rgb(0.78f, 0.76f, 0.50f), wart = rgb(0.30f, 0.38f, 0.16f);
        addBlob(m, {0, 0.0050f, 0}, {0.0082f, 0.0052f, 0.0085f}, skin);
        addBlob(m, {0, 0.0036f, 0.0030f}, {0.0066f, 0.0036f, 0.0064f}, belly);
        for (float sx : {-1.f, 1.f}) {
            addBlob(m, {sx * 0.0036f, 0.0098f, 0.0046f}, {0.0023f, 0.0023f, 0.0023f}, skin, 8, 5);
            addBlob(m, {sx * 0.0040f, 0.0104f, 0.0058f}, {0.0011f, 0.0012f, 0.0010f}, eye, 6, 4);
            addBlob(m, {sx * 0.0078f, 0.0026f, -0.0040f}, {0.0034f, 0.0026f, 0.0052f}, skin, 8, 5);   // back legs
            addBlob(m, {sx * 0.0062f, 0.0020f, 0.0060f}, {0.0018f, 0.0018f, 0.0026f}, skin, 6, 4);    // front feet
            addBlob(m, {sx * 0.0030f, 0.0092f, -0.0020f}, {0.0012f, 0.0008f, 0.0012f}, wart, 6, 4);
        }
    } else if (species == 3) {   // Grasswhip: the head (its body is drawn as a trail of beads)
        Rgba green = rgb(0.34f, 0.60f, 0.20f);
        addBlob(m, {0, 0.0026f, 0.0010f}, {0.0032f, 0.0024f, 0.0048f}, green);
        for (float sx : {-1.f, 1.f}) addBlob(m, {sx * 0.0022f, 0.0040f, 0.0026f}, {0.0007f, 0.0007f, 0.0007f}, eye, 6, 4);
        appendCylZ(m, 0, 0.0020f, 0.0050f, 0.0085f, 0.0003f, 0.0002f, 5, rgb(0.85f, 0.20f, 0.25f), true);   // tongue
    } else if (species == 5) {   // Pottle placeholder (the real one is skinned: assets/creatures/pottle.nuv)
        Rgba foot = rgb(0.95f, 0.80f, 0.25f), body = rgb(0.93f, 0.60f, 0.25f), pot = rgb(0.80f, 0.36f, 0.18f), stalk = rgb(0.92f, 0.36f, 0.28f);
        addBlob(m, {0, 0.0030f, 0}, {0.0080f, 0.0028f, 0.0160f}, foot);
        addBlob(m, {0, 0.0140f, -0.0030f}, {0.0110f, 0.0110f, 0.0110f}, pot);
        addBlob(m, {0, 0.0130f, 0.0110f}, {0.0040f, 0.0090f, 0.0045f}, body);
        for (float sx : {-1.f, 1.f}) {
            addBlob(m, {sx * 0.0030f, 0.0240f, 0.0120f}, {0.0012f, 0.0040f, 0.0012f}, stalk, 6, 4);
            addBlob(m, {sx * 0.0035f, 0.0285f, 0.0130f}, {0.0022f, 0.0022f, 0.0022f}, rgb(0.95f, 0.92f, 0.85f), 8, 5);
        }
    } else {   // Russet: a small fox
        Rgba fur = rgb(0.86f, 0.42f, 0.14f), pale = rgb(0.97f, 0.94f, 0.88f), dark = rgb(0.20f, 0.14f, 0.12f);
        addBlob(m, {0, 0.0130f, 0}, {0.0068f, 0.0066f, 0.0150f}, fur);
        addBlob(m, {0, 0.0108f, 0.0050f}, {0.0050f, 0.0040f, 0.0090f}, pale);            // chest
        addBlob(m, {0, 0.0180f, 0.0165f}, {0.0062f, 0.0058f, 0.0064f}, fur);
        addBlob(m, {0, 0.0160f, 0.0235f}, {0.0028f, 0.0026f, 0.0048f}, pale, 8, 5);      // snout
        addBlob(m, {0, 0.0166f, 0.0282f}, {0.0010f, 0.0009f, 0.0009f}, dark, 6, 4);
        for (float sx : {-1.f, 1.f}) {
            addBlob(m, {sx * 0.0040f, 0.0255f, 0.0150f}, {0.0020f, 0.0042f, 0.0014f}, fur, 8, 5);
            addBlob(m, {sx * 0.0040f, 0.0268f, 0.0154f}, {0.0010f, 0.0020f, 0.0008f}, dark, 6, 4);
            addBlob(m, {sx * 0.0036f, 0.0196f, 0.0212f}, {0.0009f, 0.0010f, 0.0008f}, dark, 6, 4);
            for (float z : {-0.0090f, 0.0090f}) appendCylZ(m, sx * 0.0042f, 0.0044f, z - 0.0013f, z + 0.0013f, 0.0019f, 0.0019f, 6, dark, true);
            for (float z : {-0.0090f, 0.0090f}) addBlob(m, {sx * 0.0042f, 0.0060f, z}, {0.0018f, 0.0058f, 0.0020f}, fur, 6, 4);
        }
        addBlob(m, {0, 0.0150f, -0.0215f}, {0.0044f, 0.0044f, 0.0100f}, fur);            // brush
        addBlob(m, {0, 0.0156f, -0.0300f}, {0.0034f, 0.0034f, 0.0046f}, pale, 8, 5);
    }
    return m;
}

// ---------------- Set dressing (Moonmist) ----------------
MeshData makeLantern() {
    MeshData m;
    Rgba wood = rgb(0.30f, 0.23f, 0.18f), woodTop = rgb(0.36f, 0.28f, 0.21f), iron = rgb(0.17f, 0.17f, 0.20f);
    Rgba brass = rgb(0.60f, 0.48f, 0.24f), roof = rgb(0.34f, 0.27f, 0.15f);
    appendTube(m, {0, -0.015f, 0}, {0.0012f, 0.030f, 0.0006f}, 0.0027f, 0.0023f, 8, wood, wood);
    appendTube(m, {0.0012f, 0.030f, 0.0006f}, {-0.0004f, 0.060f, 0}, 0.0023f, 0.0019f, 8, wood, woodTop);
    const vec3 c[5] = {{-0.0004f, 0.060f, 0}, {0.0010f, 0.0700f, 0}, {0.0075f, 0.0765f, 0}, {0.0150f, 0.0745f, 0}, {0.0180f, 0.0690f, 0}};
    for (int k = 0; k < 4; ++k) appendTube(m, c[k], c[k + 1], 0.0011f, 0.0010f, 6, iron, iron);
    const vec3 o = {kLanternAt.x, 0, 0};
    appendTube(m, o + vec3(0, 0.0690f, 0), o + vec3(0, 0.0648f, 0), 0.0005f, 0.0005f, 5, iron, iron);
    const float h = 0.0050f;
    appendBox(m, o + vec3(-h, 0.0590f, -h), o + vec3(h, 0.0604f, h), brass);
    const vec3 apex = o + vec3(0, 0.0652f, 0);
    const vec3 q[4] = {o + vec3(-h, 0.0604f, -h), o + vec3(h, 0.0604f, -h), o + vec3(h, 0.0604f, h), o + vec3(-h, 0.0604f, h)};
    for (int k = 0; k < 4; ++k) appendTriFlat(m, apex, q[(k + 1) % 4], q[k], shadeC(roof, (k & 1) ? 1.f : 0.85f));
    appendBox(m, o + vec3(-h, 0.0468f, -h), o + vec3(h, 0.0482f, h), brass);
    for (int k = 0; k < 4; ++k) {
        float sx = (k & 1) ? 1.f : -1.f, sz = (k & 2) ? 1.f : -1.f;
        appendBox(m, o + vec3(sx * h - 0.0005f, 0.0482f, sz * h - 0.0005f), o + vec3(sx * h + 0.0005f, 0.0590f, sz * h + 0.0005f), brass);
    }
    return m;
}

MeshData makeLanternGlass() {
    MeshData m;
    const vec3 o = {kLanternAt.x, 0, 0};
    appendBox(m, o + vec3(-0.0042f, 0.0483f, -0.0042f), o + vec3(0.0042f, 0.0589f, 0.0042f), rgb(1.0f, 0.80f, 0.42f));
    return m;
}

MeshData makeHutGlow() {
    MeshData m;
    const Rgba warm = rgb(1.0f, 0.74f, 0.36f);
    const vec3 c = {0, 0.0f, 0.0206f};
    for (int k = 0; k < 6; ++k) {
        float a0 = kPi * k / 6, a1 = kPi * (k + 1) / 6;
        appendTriFlat(m, c, {std::cos(a0) * 0.0062f, std::sin(a0) * 0.0108f, 0.0206f}, {std::cos(a1) * 0.0062f, std::sin(a1) * 0.0108f, 0.0206f}, warm);
    }
    return m;
}

// Petals and caps carry alpha 0.4: the plant shader paints those as they are (no moss tint) and lets them hold a
// little light of their own at night.
MeshData makeLavender(uint32_t seed) {
    MeshData m;
    Rng r(seed * 7919u + 3);
    const Rgba stem = rgb(0.24f, 0.36f, 0.24f), leaf = rgb(0.30f, 0.42f, 0.30f);
    const Rgba p0 = rgb(0.47f, 0.37f, 0.70f, 0.4f), p1 = rgb(0.60f, 0.48f, 0.80f, 0.4f);
    const int n = 3 + int(seed % 2);
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi), lean = r.range(0.0015f, 0.0050f), h = r.range(0.016f, 0.026f);
        vec3 base = {std::cos(a) * 0.0012f, 0, std::sin(a) * 0.0012f}, top = {std::cos(a) * lean, h, std::sin(a) * lean};
        appendTube(m, base, top, 0.00045f, 0.00035f, 4, stem, stem);
        for (int b = 0; b < 4; ++b) {
            vec3 c = base + (top - base) * (0.56f + 0.44f * b / 3.f);
            float rr = 0.0017f * (1.f - 0.17f * b);
            appendBlob(m, c, {rr, rr * 1.3f, rr}, 0, seed * 13 + uint32_t(k * 7 + b), 0.15f, (b & 1) ? p1 : p0, 0.15f);
        }
    }
    for (int k = 0; k < 3; ++k) {
        float a = r.range(0, 2 * kPi);
        appendBlade(m, {0, 0, 0}, {std::cos(a), std::sin(a)}, 0.008f, 0.0016f, 0.7f, leaf, leaf, 2);
    }
    return m;
}

MeshData makeMushrooms(uint32_t seed) {
    MeshData m;
    Rng r(seed * 104729u + 5);
    const Rgba stalk = rgb(0.80f, 0.75f, 0.64f, 0.4f);
    const Rgba caps[3] = {rgb(0.70f, 0.52f, 0.40f, 0.4f), rgb(0.58f, 0.40f, 0.43f, 0.4f), rgb(0.76f, 0.66f, 0.50f, 0.4f)};
    const int n = 2 + int(seed % 2);
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi), d = k == 0 ? 0.f : r.range(0.003f, 0.006f);
        float h = r.range(0.0045f, 0.0095f) * (k == 0 ? 1.15f : 0.8f), cr = h * r.range(0.42f, 0.58f);
        vec3 foot = {std::cos(a) * d, 0, std::sin(a) * d}, head = foot + vec3(r.range(-0.0008f, 0.0008f), h, r.range(-0.0008f, 0.0008f));
        appendTube(m, foot, head, 0.0009f, 0.0007f, 5, stalk, stalk);
        appendBlob(m, head + vec3(0, cr * 0.18f, 0), {cr, cr * 0.52f, cr}, 0, seed * 31 + uint32_t(k), 0.10f, caps[(seed + uint32_t(k)) % 3], 0.25f);
    }
    return m;
}

MeshData makeSnowdrop(uint32_t seed) {
    MeshData m;
    Rng r(seed * 15485863u + 9);
    const Rgba stem = rgb(0.26f, 0.42f, 0.28f), leaf0 = rgb(0.16f, 0.32f, 0.20f), leaf1 = rgb(0.30f, 0.46f, 0.30f);
    const Rgba bell = rgb(0.92f, 0.93f, 0.97f, 0.4f);
    const int n = 2 + int(seed % 2);
    for (int k = 0; k < n; ++k) {
        float a = r.range(0, 2 * kPi), h = r.range(0.011f, 0.017f);
        vec3 d = {std::cos(a), 0, std::sin(a)};
        vec3 knee = d * 0.0015f + vec3(0, h, 0), tip = d * 0.0048f + vec3(0, h - 0.0020f, 0);
        appendTube(m, d * 0.0006f, knee, 0.00040f, 0.00032f, 4, stem, stem);
        appendTube(m, knee, tip, 0.00032f, 0.00028f, 4, stem, stem);
        appendBlob(m, tip - vec3(0, 0.0016f, 0), {0.0014f, 0.0020f, 0.0014f}, 0, seed * 17 + uint32_t(k), 0.10f, bell, 0.10f);
    }
    for (int k = 0; k < 3; ++k) {
        float a = r.range(0, 2 * kPi);
        appendBlade(m, {0, 0, 0}, {std::cos(a), std::sin(a)}, r.range(0.008f, 0.012f), 0.0013f, 0.35f, leaf0, leaf1, 2);
    }
    return m;
}

MeshData makeStoneRim(float W, float D, float top, uint32_t seed) {
    MeshData m;
    Rng r(seed * 2654435761u + 11);
    std::vector<vec3> sv;
    std::vector<uint32_t> sf;
    icosphere(1, sv, sf);
    const float y0 = -0.012f, rise = std::max(top - y0, 0.02f);
    auto stone = [&](vec3 c, vec3 rad, float yaw, uint32_t sd) {
        const float so = float(sd % 1013) * 0.37f, cy = std::cos(yaw), sy = std::sin(yaw);
        std::vector<vec3> v = sv;
        for (vec3& p : v) {
            float n = noise3(p * 1.6f + vec3(so, 0.3f * so, 0)) - 0.5f;
            p = p * (1.f + 0.36f * n);
            if (p.y < -0.25f) p.y = -0.25f + (p.y + 0.25f) * 0.2f;            // it sits flat on the table
            p = {p.x * rad.x, p.y * rad.y, p.z * rad.z};
            p = vec3(cy * p.x - sy * p.z, p.y, sy * p.x + cy * p.z) + c;
            p.y = std::max(p.y, y0);
        }
        // Rounded, like river stones pressed from clay: smooth normals, one colour a stone, moss settled on the tops.
        float pick = hash2(int(sd % 100000), 3);
        Rgba base = pick < 0.34f ? rgb(0.47f, 0.45f, 0.42f) : (pick < 0.68f ? rgb(0.40f, 0.38f, 0.36f) : rgb(0.52f, 0.49f, 0.45f));   // warm river stone (2026-11-19)
        base = shadeC(base, 0.88f + 0.24f * hash2(int(sd % 7777), 9));
        const Rgba mossA = rgb(0.22f, 0.25f, 0.13f), mossB = rgb(0.27f, 0.28f, 0.15f);   // dull olive moss
        uint32_t b0 = uint32_t(m.v.size());
        for (const vec3& q : v) {
            vec3 d = q - c;
            vec3 n = normalize(vec3(d.x / (rad.x * rad.x), d.y / (rad.y * rad.y) + 1e-6f, d.z / (rad.z * rad.z)));
            float mossy = 0.75f * smoothstep(0.45f, 0.75f, n.y) * smoothstep(0.44f, 0.60f, noise3(q * 55.f + vec3(so, 0, 0)));
            Rgba col = mixC(shadeC(base, 0.86f + 0.16f * n.y), hash2(int(sd % 991), 5) < 0.5f ? mossA : mossB, mossy);
            pushV(m, q, n, col);
        }
        for (size_t k = 0; k < sf.size(); ++k) m.i.push_back(b0 + sf[k]);
    };
    struct Edge { vec3 start, dir, out; float len; bool low; };
    const Edge edges[4] = {{{0, 0, 0}, {1, 0, 0}, {0, 0, -1}, W, false}, {{W, 0, 0}, {0, 0, 1}, {1, 0, 0}, D, false},
                           {{W, 0, D}, {-1, 0, 0}, {0, 0, 1}, W, true}, {{0, 0, D}, {0, 0, -1}, {-1, 0, 0}, D, false}};
    uint32_t id = seed * 977u + 1;
    for (const Edge& e : edges) {
        float t = e.low ? 0.01f : -0.012f;
        const float yawE = std::atan2(e.dir.z, e.dir.x);
        while (t < e.len + (e.low ? -0.01f : 0.012f)) {
            float L = e.low ? r.range(0.022f, 0.038f) : r.range(0.030f, 0.060f);
            float dr = e.low ? r.range(0.008f, 0.012f) : r.range(0.011f, 0.018f);
            float hr = e.low ? r.range(0.007f, 0.011f) : std::min(rise * r.range(0.30f, 0.55f) / 1.25f, r.range(0.010f, 0.016f));   // low all round: the soil bands show
            vec3 c = e.start + e.dir * (t + L * 0.5f) + e.out * (dr * 0.70f + r.range(0.f, 0.003f));
            c.y = y0 + hr * 0.25f;
            stone(c, {L * 0.56f, hr, dr}, yawE + r.range(-0.22f, 0.22f), ++id);
            if (!e.low && r.uniform() < 0.55f) {
                vec3 pc = e.start + e.dir * (t + r.range(0.f, L)) + e.out * (dr * 1.5f + r.range(0.004f, 0.014f));
                float pr = r.range(0.005f, 0.010f);
                pc.y = y0 + pr * 0.15f;
                stone(pc, {pr * r.range(1.0f, 1.5f), pr * r.range(0.55f, 0.8f), pr}, r.range(0, 2 * kPi), ++id);
            }
            t += L * r.range(0.86f, 1.0f);
        }
    }
    return m;
}

MeshData makeLoadHeap() {
    MeshData m;
    const int R = 12, S = 30;
    auto at = [&](int ri, int si) {
        float rho = float(ri) / R, th = 2 * kPi * float(si % S) / S;
        vec3 d = {std::cos(th), 0, std::sin(th)};
        // A ragged foot, a slope near the angle loose stuff rests at, a rounded crown, and lumps all over.
        float foot = 1.f + 0.10f * (noise3(d * 2.3f + vec3(1.7f, 0, 0)) - 0.5f) * 2.f;
        float lump = noise3(vec3(d.x * rho * 3.1f, rho * 2.0f, d.z * rho * 3.1f) + vec3(4.2f, 0, 1.1f)) - 0.5f;
        float clod = noise3(vec3(d.x * rho * 7.5f, 0.7f, d.z * rho * 7.5f) + vec3(0, 3.3f, 0)) - 0.5f;
        float y = std::pow(1.f - rho, 0.85f) * (0.92f + 0.30f * lump) + 0.07f * clod * (1.f - rho);
        float rr = rho * foot;
        return vec3(d.x * rr, std::max(y, 0.f) * (rho < 1.f ? 1.f : 0.f), d.z * rr);
    };
    for (int ri = 0; ri <= R; ++ri)
        for (int si = 0; si <= S; ++si) {
            vec3 p = at(ri, si);
            vec3 pr = at(std::min(ri + 1, R), si), pl = at(std::max(ri - 1, 0), si), pa = at(ri, si + 1), pb = at(ri, si + S - 1);
            vec3 n = ri == 0 ? vec3(0, 1, 0) : normalize(cross(pa - pb, pr - pl));
            if (n.y < 0) n = -n;
            float shade = 0.80f + 0.30f * noise3(p * 6.f + vec3(9.1f, 0, 0)) - 0.10f * (1.f - n.y);
            pushV(m, p, n, rgb(shade, shade, shade));
        }
    for (int ri = 0; ri < R; ++ri)
        for (int si = 0; si < S; ++si) {
            uint32_t a = uint32_t(ri * (S + 1) + si), b = a + 1, c = a + S + 1, d = c + 1;
            m.i.insert(m.i.end(), {a, c, b, b, c, d});
        }
    return m;
}

// ---- growing plants: mound, sprout, leaves, bud, and the marks for what a plant lacks ----
namespace {
void appendMound(MeshData& m, float r, float h, Rgba c) {
    appendLathe(m, {{r, 0.f}, {r * 0.86f, h * 0.45f}, {r * 0.55f, h * 0.85f}, {0.f, h}}, 9, c);
}
// A flat leaf, seen from both sides: a diamond from `base` out along `dir`, `len` long and `wid` to each side.
void appendLeaf(MeshData& m, vec3 base, vec3 dir, float len, float wid, Rgba c) {
    const vec3 side = normalize(cross(dir, vec3(0, 1, 0)) + vec3(1e-5f, 0, 0));
    const vec3 mid = base + dir * (len * 0.45f), tip = base + dir * len;
    const vec3 a = mid + side * wid, b = mid - side * wid;
    appendTriFlat(m, base, a, tip, c);
    appendTriFlat(m, base, tip, b, c);
    appendTriFlat(m, base, tip, a, shadeC(c, 0.82f));
    appendTriFlat(m, base, b, tip, shadeC(c, 0.82f));
}
// A flat four-cornered piece seen from both sides.
void appendCard(MeshData& m, vec3 a, vec3 b, vec3 c, vec3 d, Rgba col) {
    appendTriFlat(m, a, b, c, col); appendTriFlat(m, a, c, d, col);
    appendTriFlat(m, a, c, b, col); appendTriFlat(m, a, d, c, col);
}
}  // namespace

MeshData makeSeedMound() {
    MeshData m;
    appendMound(m, 0.0062f, 0.0026f, rgb(0.66f, 0.50f, 0.34f));   // freshly turned earth (the plant shader darkens what is low)
    return m;
}

MeshData makePickedFruit(bool apple) {
    MeshData mesh;
    if (apple) {
        addBlob(mesh, {0,.009f,0}, {.010f,.009f,.010f}, rgb(.78f,.13f,.09f));
    } else {
        for (int i = 0; i < 5; ++i) {
            const float a = i * 2.4f;
            addBlob(mesh, {.004f*std::cos(a),.004f+.001f*i,.004f*std::sin(a)}, {.005f,.005f,.005f}, rgb(.55f,.08f,.21f));
        }
    }
    const float top = apple ? .017f : .011f;
    appendTube(mesh, {0,top,0}, {.002f,top+.004f,0}, .001f,.0007f,6,rgb(.33f,.21f,.1f),rgb(.4f,.3f,.16f));
    appendLeaf(mesh, {.002f,top+.003f,0}, {.85f,.3f,.2f}, .007f,.003f,rgb(.28f,.52f,.15f));
    return mesh;
}

MeshData makeCucumberVine(int stage, int variant) {
    MeshData mesh;
    const Rgba stem = rgb(.29f,.48f,.16f), leaf = rgb(.37f,.64f,.24f);
    const Rgba petal = rgb(.99f,.78f,.17f), fruit = rgb(.24f,.53f,.20f);
    const float reach = stage == 1 ? .015f : .029f;
    for (int arm = 0; arm < 3; ++arm) {
        const float angle = arm * 2.095f + variant * .35f;
        const vec3 axis{std::cos(angle), 0, std::sin(angle)};
        const vec3 side{-axis.z,0,axis.x};
        const vec3 joint = axis * (reach * .4f) + vec3{0,.014f,0};
        const vec3 end = axis * reach + vec3{0,.008f,0};
        appendTube(mesh, {0,.001f,0}, joint, .0016f,.0013f,6,stem,stem);
        appendTube(mesh, joint, end, .0013f,.0008f,6,stem,leaf);
        appendLeaf(mesh, joint, normalize(axis + side + vec3{0,.75f,0}), .015f,.007f,leaf);
        appendLeaf(mesh, end, normalize(axis - side + vec3{0,.5f,0}), .013f,.006f,shadeC(leaf,.85f));
        if (stage >= 2) {
            for (int k = 0; k < 5; ++k) {
                const float a = k * 1.257f;
                appendLeaf(mesh, end, {std::cos(a),.28f,std::sin(a)}, .0043f,.0019f,petal);
            }
        }
        if (stage == 3) {
            const vec3 start = joint - side * .004f;
            const vec3 tip = start + axis * .016f - vec3{0,.004f,0};
            const vec3 mid = lerp(start, tip, .55f);
            appendTube(mesh, start, mid, .0031f,.0050f,9,fruit,shadeC(fruit,1.12f));
            appendTube(mesh, mid, tip, .0050f,.0028f,9,shadeC(fruit,1.12f),fruit);
            addBlob(mesh, tip, {.0029f,.0028f,.0029f}, fruit);
        }
    }
    return mesh;
}

MeshData makePlantStage(int look, int stage, Rgba accent) {
    MeshData m;
    Rng r(uint32_t(look * 31 + stage * 7 + 5));
    const bool frost = look == 3;
    const Rgba earth = frost ? rgb(1.0f, 1.0f, 1.0f) : look == 2 ? rgb(0.96f, 0.86f, 0.64f) : rgb(0.66f, 0.50f, 0.34f);
    const Rgba stem = frost ? rgb(0.58f, 0.78f, 0.84f) : rgb(0.30f, 0.56f, 0.18f);
    const Rgba leaf = frost ? rgb(0.72f, 0.90f, 0.98f) : rgb(0.46f, 0.78f, 0.24f);
    const Rgba bright = {accent.r, accent.g, accent.b, 0};   // alpha 0: drawn in its own colour, like a petal
    appendMound(m, stage == 0 ? 0.0062f : 0.0050f, stage == 0 ? 0.0026f : 0.0018f, earth);
    if (look == 2) {
        // A cactus: a green nub that fattens, then a bud on its crown.
        const float h = stage == 0 ? 0.0046f : stage == 1 ? 0.0100f : 0.0150f;
        const Rgba g0 = rgb(0.30f, 0.62f, 0.32f);
        appendBlob(m, {0, 0.0012f + h * 0.5f, 0}, {h * 0.30f + 0.0012f, h * 0.55f, h * 0.30f + 0.0012f}, 1, 7, 0.10f, g0, 0.25f);
        if (stage == 2) {
            appendBlob(m, {0.0046f, 0.0012f + h * 0.55f, 0}, {0.0020f, 0.0034f, 0.0020f}, 0, 3, 0.f, shadeC(g0, 1.08f), 0.2f);
            appendBlob(m, {0, 0.0012f + h + 0.0012f, 0}, {0.0021f, 0.0017f, 0.0021f}, 0, 5, 0.f, bright, 0.f);
        }
        return m;
    }
    if (look == 4) {
        // Reeds and canes: two blades, then a clump, then a clump with its first head.
        const int n = stage == 0 ? 2 : stage == 1 ? 4 : 5;
        const float h = stage == 0 ? 0.010f : stage == 1 ? 0.021f : 0.032f;
        for (int k = 0; k < n; ++k) {
            const float a = k * 2.399f + 0.5f;
            appendBlade(m, {std::cos(a) * 0.0012f, 0.0008f, std::sin(a) * 0.0012f}, {std::cos(a), std::sin(a)}, h * r.range(0.8f, 1.1f), 0.0014f,
                        r.range(0.10f, 0.35f), rgb(0.20f, 0.42f, 0.15f), rgb(0.52f, 0.74f, 0.28f), 3);
        }
        if (stage == 2) {
            appendTube(m, {0, 0.0008f, 0}, {0.0010f, h * 1.15f, 0}, 0.0006f, 0.0005f, 5, stem, stem);
            appendTube(m, {0.0009f, h * 0.93f, 0}, {0.0010f, h * 1.15f, 0}, 0.0014f, 0.0012f, 6, bright, bright);
        }
        return m;
    }
    if (stage == 0) {
        // Two seed leaves on a short stem.
        appendTube(m, {0, 0.0010f, 0}, {0, 0.0066f, 0}, 0.0007f, 0.0006f, 5, stem, stem);
        for (int k = 0; k < 2; ++k) {
            const float sgn = k ? 1.f : -1.f;
            appendLeaf(m, {0, 0.0063f, 0}, normalize(vec3(sgn, 0.55f, 0.15f * sgn)), 0.0054f, 0.0020f, leaf);
        }
        return m;
    }
    const bool bush = look == 1;
    const float h = stage == 1 ? (bush ? 0.012f : 0.017f) : (bush ? 0.016f : 0.026f);
    appendTube(m, {0, 0.0010f, 0}, {0, h, 0}, 0.0009f, 0.0007f, 5, stem, stem);
    const int leaves = stage == 1 ? (bush ? 7 : 5) : (bush ? 10 : 6);
    for (int k = 0; k < leaves; ++k) {
        const float a = k * 2.399f + 0.4f;
        const float y = h * (bush ? r.range(0.15f, 0.92f) : 0.20f + 0.66f * k / float(leaves));
        const float len = (bush ? 0.0078f : 0.0088f) * (stage == 1 ? 0.85f : 1.f) * (1.f - 0.3f * y / h);
        appendLeaf(m, {0, y, 0}, normalize(vec3(std::cos(a), 0.45f, std::sin(a))), len, len * 0.36f, (k & 1) ? leaf : shadeC(leaf, 0.86f));
    }
    if (stage == 2) {
        if (bush) {
            // The first berries, small among the leaves.
            for (int k = 0; k < 5; ++k) {
                const float a = k * 1.257f + 0.3f;
                appendBlob(m, {std::cos(a) * 0.0050f, h * r.range(0.5f, 1.0f), std::sin(a) * 0.0050f}, {0.0014f, 0.0014f, 0.0014f}, 0, uint32_t(k), 0.f, bright, 0.f);
            }
        } else {
            // A closed bud in the flower's colour, held in green sepals.
            const vec3 top = {0, h, 0};
            appendBlob(m, top + vec3(0, 0.0028f, 0), {0.0022f, 0.0035f, 0.0022f}, 1, 11, 0.f, bright, 0.f);
            for (int k = 0; k < 3; ++k) {
                const float a = k * 2.094f;
                appendLeaf(m, top, normalize(vec3(std::cos(a) * 0.5f, 1.f, std::sin(a) * 0.5f)), 0.0036f, 0.0012f, stem);
            }
        }
    }
    return m;
}

MeshData makeNeedMark(int need, float height) {
    MeshData m;
    if (need == 1) {
        // A droplet: the ground is too dry.
        const Rgba c = rgb(0.42f, 0.74f, 1.0f, 0);
        std::vector<vec2> prof = {{0.f, 0.f}, {0.0026f, 0.0010f}, {0.0038f, 0.0034f}, {0.0031f, 0.0062f}, {0.0013f, 0.0090f}, {0.f, 0.0110f}};
        for (vec2& q : prof) q.y += height;
        appendLathe(m, prof, 10, c);
    } else if (need == 2) {
        // A crescent moon, twice, at right angles (so it reads from any side): it is night, and it sleeps.
        const Rgba c = rgb(1.0f, 0.93f, 0.62f, 0);
        const float R = 0.0052f, cx = 0.55f * R, rr = 0.867f * R;
        const int seg = 10;
        for (int turn = 0; turn < 2; ++turn) {
            auto at = [&](float x, float y) { return turn ? vec3(0, height + R + y, x) : vec3(x, height + R + y, 0); };
            for (int k = 0; k < seg; ++k) {
                const float t0 = float(k) / seg, t1 = float(k + 1) / seg;
                const float a0 = lerpf(1.047f, 5.236f, t0), a1 = lerpf(1.047f, 5.236f, t1);     // the outer arc, 60 to 300 degrees
                const float b0 = lerpf(1.628f, 4.655f, t0), b1 = lerpf(1.628f, 4.655f, t1);     // the inner arc between the same two tips
                appendCard(m, at(R * std::cos(a0), R * std::sin(a0)), at(R * std::cos(a1), R * std::sin(a1)),
                           at(cx + rr * std::cos(b1), rr * std::sin(b1)), at(cx + rr * std::cos(b0), rr * std::sin(b0)), c);
            }
        }
    } else {
        // A cross, twice, at right angles: this ground does not suit it.
        const Rgba c = rgb(0.90f, 0.30f, 0.20f, 0);
        const float a = 0.0042f, w = 0.0011f, yc = height + a + 0.0008f;
        for (int turn = 0; turn < 2; ++turn)
            for (int bar = 0; bar < 2; ++bar) {
                const float sx = bar ? 1.f : -1.f;
                auto at = [&](float x, float y) { return turn ? vec3(0, yc + y, x) : vec3(x, yc + y, 0); };
                // One bar from (-a, -a) to (a, a), or its mirror image; w is half its width.
                appendCard(m, at(sx * (-a - w), -a + w), at(sx * (-a + w), -a - w), at(sx * (a + w), a - w), at(sx * (a - w), a + w), c);
            }
    }
    return m;
}

// ---------------- The cozy room (2026-11-22, docs/ux/2026-11-22_vr_room) ----------------
// A lantern hanging on a chain (the room's two lanterns): its middle at the origin, the chain going up `chain` metres.
MeshData makeHangingLantern(float chain) {
    MeshData m;
    const Rgba brass = rgb(0.58f, 0.45f, 0.22f), iron = rgb(0.16f, 0.15f, 0.17f), roof = rgb(0.30f, 0.24f, 0.14f);
    const float h = 0.036f;                        // half the lantern's width
    appendBox(m, {-h - 0.004f, -0.052f, -h - 0.004f}, {h + 0.004f, -0.044f, h + 0.004f}, brass);   // base
    appendBox(m, {-h - 0.003f, 0.044f, -h - 0.003f}, {h + 0.003f, 0.052f, h + 0.003f}, brass);     // top plate
    for (int k = 0; k < 4; ++k) {
        const float sx = (k & 1) ? 1.f : -1.f, sz = (k & 2) ? 1.f : -1.f;
        appendBox(m, {sx * h - 0.004f, -0.044f, sz * h - 0.004f}, {sx * h + 0.004f, 0.044f, sz * h + 0.004f}, brass);
    }
    const vec3 apex = {0, 0.092f, 0};
    const vec3 q[4] = {{-h, 0.052f, -h}, {h, 0.052f, -h}, {h, 0.052f, h}, {-h, 0.052f, h}};
    for (int k = 0; k < 4; ++k) appendTriFlat(m, apex, q[(k + 1) % 4], q[k], shadeC(roof, (k & 1) ? 1.f : 0.82f));
    // A brass cross on each pane, so it reads as a lantern's cage rather than a lit box.
    for (int f = 0; f < 4; ++f) {
        const float sx = f == 0 ? 1.f : f == 1 ? -1.f : 0.f, sz = f == 2 ? 1.f : f == 3 ? -1.f : 0.f;
        const vec3 c = {sx * (h + 0.001f), 0, sz * (h + 0.001f)};
        appendBox(m, c - vec3(0.0025f, 0.044f, 0.0025f), c + vec3(0.0025f, 0.044f, 0.0025f), brass);
        if (sx != 0) appendBox(m, {c.x - 0.0025f, -0.0025f, -h}, {c.x + 0.0025f, 0.0025f, h}, brass);
        else appendBox(m, {-h, -0.0025f, c.z - 0.0025f}, {h, 0.0025f, c.z + 0.0025f}, brass);
    }
    appendTube(m, {0, 0.090f, 0}, {0, 0.104f, 0}, 0.004f, 0.004f, 6, brass, brass);   // the ring
    for (float y = 0.104f; y < 0.104f + chain; y += 0.03f)                           // the chain, link by link
        appendTube(m, {0, y, 0}, {0, std::min(y + 0.024f, 0.104f + chain), 0}, 0.0028f, 0.0028f, 5, iron, iron);
    return m;
}

MeshData makeHangingLanternGlass() {
    MeshData m;
    appendBox(m, {-0.032f, -0.044f, -0.032f}, {0.032f, 0.044f, 0.032f}, rgb(1.0f, 0.78f, 0.40f));
    return m;
}

// Kuro on the windowsill, a stand-in until his own model is in the game (art/creatures/anim/kuro): a black cat lying
// in a loaf, in felt. His own frame: facing +z, up +y, his left +x; the origin on the sill under his middle. The head
// turns on its own (the origin of makeSillCatHead is the neck), the eyes blink on their own (one eye, drawn twice), and
// the end of the tail hangs over the sill's front edge and sways (its origin is the edge).
namespace {
const Rgba kCatFur = rgb(0.105f, 0.088f, 0.120f), kCatPink = rgb(0.86f, 0.48f, 0.52f);
}
MeshData makeSillCatBody() {
    MeshData m;
    addBlob(m, {0, 0.080f, -0.025f}, {0.100f, 0.080f, 0.150f}, kCatFur, 14, 9);       // the loaf
    addBlob(m, {0.010f, 0.078f, -0.115f}, {0.098f, 0.074f, 0.085f}, kCatFur, 12, 8);   // haunches
    addBlob(m, {0, 0.072f, 0.085f}, {0.078f, 0.070f, 0.070f}, kCatFur, 12, 8);         // chest
    for (float sx : {-1.f, 1.f})
        addBlob(m, {sx * 0.038f, 0.022f, 0.135f}, {0.032f, 0.022f, 0.048f}, kCatFur, 10, 6);   // front paws, tucked
    // The tail's start, round his left side to the sill's front edge.
    const vec3 p[4] = {{0.020f, 0.050f, -0.175f}, {0.070f, 0.034f, -0.150f}, {0.105f, 0.022f, -0.095f}, {0.112f, 0.004f, -0.055f}};
    for (int k = 0; k < 3; ++k) appendTube(m, p[k], p[k + 1], 0.024f - 0.002f * k, 0.022f - 0.002f * k, 8, kCatFur, kCatFur);
    for (int k = 0; k < 4; ++k) addBlob(m, p[k], {0.022f, 0.022f, 0.022f}, kCatFur, 8, 5);
    return m;
}
MeshData makeSillCatHead() {
    MeshData m;
    addBlob(m, {0, 0.040f, 0.030f}, {0.074f, 0.066f, 0.068f}, kCatFur, 14, 9);         // the head
    for (float sx : {-1.f, 1.f}) {
        addBlob(m, {sx * 0.036f, 0.016f, 0.062f}, {0.040f, 0.034f, 0.034f}, kCatFur, 10, 6);   // cheeks
        addBlob(m, {sx * 0.046f, 0.098f, 0.012f}, {0.030f, 0.042f, 0.013f}, kCatFur, 8, 6);    // ears
        addBlob(m, {sx * 0.046f, 0.094f, 0.020f}, {0.017f, 0.028f, 0.006f}, kCatPink, 8, 5);   // inside the ears
    }
    addBlob(m, {0, 0.012f, 0.090f}, {0.030f, 0.022f, 0.022f}, kCatFur, 10, 6);         // muzzle
    addBlob(m, {0, 0.026f, 0.108f}, {0.009f, 0.006f, 0.005f}, kCatPink, 8, 5);         // nose
    return m;
}
MeshData makeSillCatEye() {
    MeshData m;
    addBlob(m, {0, 0, 0}, {0.019f, 0.021f, 0.010f}, rgb(1.0f, 0.80f, 0.20f), 10, 6);
    addBlob(m, {0, 0, 0.007f}, {0.0055f, 0.016f, 0.004f}, rgb(0.03f, 0.02f, 0.03f), 8, 5);   // a tall pupil
    addBlob(m, {-0.006f, 0.007f, 0.0095f}, {0.003f, 0.003f, 0.002f}, rgb(1.f, 1.f, 1.f), 6, 4);   // the catch-light
    return m;
}
MeshData makeSillCatTailHang() {
    MeshData m;
    const vec3 p[4] = {{0, 0, 0}, {0.004f, -0.060f, 0.008f}, {0.002f, -0.125f, 0.014f}, {-0.004f, -0.175f, 0.020f}};
    for (int k = 0; k < 3; ++k) appendTube(m, p[k], p[k + 1], 0.021f - 0.002f * k, 0.019f - 0.002f * k, 8, kCatFur, kCatFur);
    for (int k = 0; k < 4; ++k) addBlob(m, p[k], vec3(0.020f, 0.020f, 0.020f) * (1.f - 0.08f * k), kCatFur, 8, 5);
    return m;
}

// A clay pot on the windowsill (its foot at the origin): kind 0 holds purple flowers, kind 1 a plant trailing over its rim.
MeshData makeSillPot(int kind) {
    MeshData m;
    const Rgba clay = rgb(0.62f, 0.36f, 0.24f), clayDark = rgb(0.50f, 0.28f, 0.19f), soil = rgb(0.18f, 0.12f, 0.09f);
    appendLathe(m, {{0.034f, 0}, {0.040f, 0.010f}, {0.046f, 0.075f}, {0.052f, 0.080f}, {0.052f, 0.094f}, {0.046f, 0.094f}}, 16, clay);
    appendLathe(m, {{0.0f, 0.084f}, {0.044f, 0.086f}}, 16, soil);
    appendLathe(m, {{0.053f, 0.080f}, {0.053f, 0.094f}}, 16, clayDark);
    const Rgba leaf = rgb(0.30f, 0.44f, 0.24f), leaf2 = rgb(0.38f, 0.52f, 0.28f);
    if (kind == 0) {
        for (int k = 0; k < 9; ++k) {
            const float a = 2.f * kPi * float(k) / 9.f, r = 0.022f + 0.012f * float(k % 3);
            addBlob(m, {std::cos(a) * r, 0.100f + 0.010f * float(k % 2), std::sin(a) * r}, {0.020f, 0.008f, 0.012f}, (k & 1) ? leaf : leaf2, 8, 4);
        }
        for (int k = 0; k < 7; ++k) {
            const float a = 2.f * kPi * float(k) / 7.f + 0.4f, r = 0.012f + 0.020f * float(k % 2);
            const Rgba petal = (k % 3 == 0) ? rgb(0.62f, 0.48f, 0.82f) : rgb(0.52f, 0.38f, 0.74f);
            addBlob(m, {std::cos(a) * r, 0.128f + 0.012f * float(k % 3), std::sin(a) * r}, {0.012f, 0.009f, 0.012f}, petal, 8, 5);
            addBlob(m, {std::cos(a) * r, 0.135f + 0.012f * float(k % 3), std::sin(a) * r}, {0.004f, 0.003f, 0.004f}, rgb(0.95f, 0.85f, 0.45f), 6, 4);
        }
    } else {
        for (int k = 0; k < 7; ++k) {   // a leafy crown
            const float a = 2.f * kPi * float(k) / 7.f;
            addBlob(m, {std::cos(a) * 0.026f, 0.112f + 0.014f * float(k % 2), std::sin(a) * 0.026f}, {0.026f, 0.010f, 0.020f}, (k & 1) ? leaf : leaf2, 8, 4);
        }
        for (int t = 0; t < 2; ++t) {   // two trails over the rim, toward the room
            const float sx = t ? 0.022f : -0.018f;
            for (int k = 0; k < 5; ++k)
                addBlob(m, {sx + 0.004f * float(k), 0.092f - 0.026f * float(k), 0.050f + 0.006f * float(k)}, {0.014f, 0.010f, 0.008f}, (k & 1) ? leaf : leaf2, 8, 4);
        }
    }
    return m;
}

// Kuro's mouth on the sill (its middle at the origin): drawn under his nose, opened by his voice (its height scaled).
MeshData makeSillCatMouth() {
    MeshData m;
    addBlob(m, {0, 0, 0}, {0.0135f, 0.0105f, 0.0060f}, rgb(0.16f, 0.05f, 0.07f), 10, 6);
    addBlob(m, {0, -0.0050f, 0.0030f}, {0.0080f, 0.0042f, 0.0040f}, rgb(0.86f, 0.46f, 0.52f), 8, 5);   // the tongue
    return m;
}

// Kuro's plank (2026-11-22, option D in docs/kuro_guide/options, Justin's pick): a narrow weathered board, like a piece
// of an old windowsill, lying on the table along the outside of the plot's side, a little moss at its far end; Kuro
// lies on it near that end. Along local Z (the far end at -Z), 7.5 cm wide and 1.6 cm thick, its underside at y = 0.
MeshData makeKuroPlank(float len) {
    MeshData m;
    const float hw = 0.0375f, th = 0.016f, zf = -len * 0.5f, zn = len * 0.5f;
    const int nx = 16, nz = std::max(10, int(len / 0.02f));
    auto height = [&](float x, float z) {   // worn: the edges rounded down, the top not quite flat
        const float u = x / hw;
        return th - 0.0016f * u * u * u * u + 0.0005f * (noise3(vec3(x * 60.f, 0.f, z * 9.f)) - 0.5f);
    };
    auto wood = [&](float x, float z) {
        const float wob = noise3(vec3(x * 30.f, 1.f, z * 6.f));
        const float grain = 0.5f + 0.5f * std::sin(x * 260.f + 7.f * wob);   // lines along its length
        Rgba c = mixC(rgb(0.60f, 0.54f, 0.46f), rgb(0.44f, 0.38f, 0.31f), 0.55f * grain * grain);
        c = mixC(c, rgb(0.70f, 0.67f, 0.61f), 0.40f * smoothstep(0.55f, 0.85f, noise3(vec3(x * 25.f, 3.f, z * 3.f))));   // sun-greyed
        return shadeC(c, 1.f - 0.22f * smoothstep(0.75f, 1.f, std::fabs(x) / hw));                                       // worn edges
    };
    // The top: a grid, its normals from the heights.
    const uint32_t t0 = uint32_t(m.v.size());
    for (int j = 0; j <= nz; ++j)
        for (int i = 0; i <= nx; ++i) {
            const float x = -hw + 2.f * hw * float(i) / float(nx), z = zf + len * float(j) / float(nz), e = 0.0015f;
            const vec3 n = normalize(vec3(height(x - e, z) - height(x + e, z), 2.f * e, height(x, z - e) - height(x, z + e)));
            pushV(m, {x, height(x, z), z}, n, wood(x, z));
        }
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            const uint32_t a = t0 + uint32_t(j * (nx + 1) + i), b = a + 1, c = a + uint32_t(nx + 1), d = c + 1;
            m.i.insert(m.i.end(), {a, c, b, b, c, d});
        }
    // Its sides and ends, down from the top's edge to the table: darker, the ends darkest (end grain).
    const Rgba sideC = rgb(0.42f, 0.36f, 0.30f), endC = rgb(0.34f, 0.28f, 0.23f);
    for (int j = 0; j < nz; ++j) {
        const float z0 = zf + len * float(j) / float(nz), z1 = zf + len * float(j + 1) / float(nz);
        const Rgba c = shadeC(sideC, 0.92f + 0.16f * noise3(vec3(1.f, 2.f, z0 * 20.f)));
        quad(m, {hw, 0, z1}, {hw, 0, z0}, {hw, height(hw, z0), z0}, {hw, height(hw, z1), z1}, {1, 0, 0}, c);
        quad(m, {-hw, 0, z0}, {-hw, 0, z1}, {-hw, height(-hw, z1), z1}, {-hw, height(-hw, z0), z0}, {-1, 0, 0}, c);
    }
    for (int i = 0; i < nx; ++i) {
        const float x0 = -hw + 2.f * hw * float(i) / float(nx), x1 = -hw + 2.f * hw * float(i + 1) / float(nx);
        quad(m, {x0, 0, zn}, {x1, 0, zn}, {x1, height(x1, zn), zn}, {x0, height(x0, zn), zn}, {0, 0, 1}, endC);
        quad(m, {x1, 0, zf}, {x0, 0, zf}, {x0, height(x0, zf), zf}, {x1, height(x1, zf), zf}, {0, 0, -1}, endC);
    }
    // Two old nails at each end.
    for (float z : {zf + 0.022f, zn - 0.022f})
        for (float x : {-0.021f, 0.021f}) {
            const float y = height(x, z);
            appendBox(m, {x - 0.0015f, y - 0.0004f, z - 0.0015f}, {x + 0.0015f, y + 0.0006f, z + 0.0015f}, rgb(0.27f, 0.23f, 0.21f));
        }
    // Moss settled on the far end and creeping over its edge.
    const Rgba mossA = rgb(0.29f, 0.34f, 0.15f), mossB = rgb(0.36f, 0.39f, 0.18f);
    const struct { float x, z, r; } moss[] = {{-0.023f, 0.011f, 0.011f}, {-0.009f, 0.005f, 0.008f}, {0.019f, 0.016f, 0.009f},
                                              {-0.029f, 0.030f, 0.007f}, {0.031f, 0.006f, 0.006f}, {0.004f, 0.024f, 0.005f}};
    for (int k = 0; k < 6; ++k) {
        const float x = moss[k].x, z = zf + moss[k].z, r = moss[k].r;
        appendBlob(m, {x, height(x, z) - 0.0008f, z}, {r, r * 0.32f, r * 1.15f}, 1, uint32_t(31 + k), 0.6f, (k & 1) ? mossA : mossB, 0.3f);
    }
    appendBlob(m, {-0.012f, 0.009f, zf - 0.0015f}, {0.018f, 0.007f, 0.004f}, 1, 77u, 0.5f, mossA, 0.2f);
    return m;
}

// A resident's paper lantern (2026-11-23, option A in docs/ux/2026-11-23_resident_lantern, Justin's pick): a round
// paper lantern about 2 cm tall, its middle at the origin. Two meshes: the paper (drawn glowing, unlit) and its trim,
// drawn lit: the dark caps where the paper is gathered, the bamboo ribs that show through it, a loop above and a red
// tassel below.
namespace {
float paperR(float y) {   // the paper's radius at height y
    const float u = clampf(y / 0.0096f, -1.f, 1.f);
    return std::max(0.0050f, 0.0087f * std::sqrt(std::max(0.f, 1.f - u * u)));
}
}  // namespace

MeshData makePaperLantern() {
    MeshData m;
    const int rings = 16, seg = 22;
    const float y0 = -0.0090f, y1 = 0.0090f, e = 0.0004f;
    const uint32_t base = uint32_t(m.v.size());
    for (int k = 0; k <= rings; ++k) {
        const float y = y0 + (y1 - y0) * float(k) / float(rings);
        const float r = paperR(y), slope = (paperR(y + e) - paperR(y - e)) / (2.f * e);
        // Warm amber paper, deeper toward the caps: the light inside is strongest through its middle.
        const float mid = 1.f - std::fabs(y) / 0.0090f;
        const Rgba c = mixC(rgb(0.92f, 0.50f, 0.20f), rgb(1.0f, 0.80f, 0.50f), smoothstep(0.f, 1.f, mid));
        for (int s = 0; s <= seg; ++s) {
            const float a = 2.f * kPi * float(s) / float(seg), ca = std::cos(a), sa = std::sin(a);
            pushV(m, {r * ca, y, r * sa}, normalize(vec3(ca, -slope, sa)), c);
        }
    }
    for (int k = 0; k < rings; ++k)
        for (int s = 0; s < seg; ++s) {
            const uint32_t a = base + uint32_t(k * (seg + 1) + s), b = a + 1, d = a + uint32_t(seg + 1), f = d + 1;
            m.i.insert(m.i.end(), {a, d, b, b, d, f});
        }
    return m;
}

MeshData makePaperLanternTrim() {
    MeshData m;
    const Rgba lacquer = rgb(0.17f, 0.11f, 0.08f), rib = rgb(0.32f, 0.18f, 0.09f), red = rgb(0.66f, 0.15f, 0.12f);
    // The caps: a short drum top and bottom where the paper is gathered.
    appendLathe(m, {{0.f, 0.0086f}, {0.0054f, 0.0086f}, {0.0057f, 0.0094f}, {0.0054f, 0.0104f}, {0.f, 0.0104f}}, 18, lacquer);
    appendLathe(m, {{0.f, -0.0104f}, {0.0054f, -0.0104f}, {0.0057f, -0.0094f}, {0.0054f, -0.0086f}, {0.f, -0.0086f}}, 18, lacquer);
    // The ribs, showing through the paper.
    for (float y : {-0.0062f, -0.0031f, 0.f, 0.0031f, 0.0062f}) {
        const float r = paperR(y) + 0.00022f;
        for (int s = 0; s < 20; ++s) {
            const float a0 = 2.f * kPi * float(s) / 20.f, a1 = 2.f * kPi * float(s + 1) / 20.f;
            appendTube(m, {r * std::cos(a0), y, r * std::sin(a0)}, {r * std::cos(a1), y, r * std::sin(a1)}, 0.00026f, 0.00026f, 5, rib, rib);
        }
    }
    // The loop it would hang by.
    appendTube(m, {0.f, 0.0104f, 0.f}, {0.f, 0.0128f, 0.f}, 0.00045f, 0.00045f, 6, lacquer, lacquer);
    for (int s = 0; s < 12; ++s) {
        const float a0 = 2.f * kPi * float(s) / 12.f, a1 = 2.f * kPi * float(s + 1) / 12.f, R = 0.0016f;
        appendTube(m, {R * std::sin(a0), 0.0144f + R * std::cos(a0), 0.f}, {R * std::sin(a1), 0.0144f + R * std::cos(a1), 0.f}, 0.00035f,
                   0.00035f, 5, lacquer, lacquer);
    }
    // The red tassel: a cord, a knot and the fringe.
    appendTube(m, {0.f, -0.0104f, 0.f}, {0.f, -0.0132f, 0.f}, 0.00030f, 0.00030f, 6, red, red);
    appendLathe(m, {{0.f, -0.0228f}, {0.0012f, -0.0226f}, {0.0019f, -0.0214f}, {0.0013f, -0.0160f}, {0.0010f, -0.0146f}, {0.0014f, -0.0140f},
                    {0.0010f, -0.0132f}, {0.f, -0.0130f}}, 12, red);
    return m;
}
