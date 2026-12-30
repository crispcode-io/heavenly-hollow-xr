#include "sim/terrain.h"

namespace {
inline float sstep(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
float fbm(float x, float z, int oct) {
    float a = 0.5f, s = 0;
    for (int k = 0; k < oct; ++k) {
        s += a * (valueNoise(x, z) - 0.5f);
        x = x * 2.03f + 17.1f;
        z = z * 2.03f - 9.3f;
        a *= 0.5f;
    }
    return s;
}
struct PathHit { float dist, t; };
// Distance from p to a polyline, with the arc-length parameter (0..1) of the nearest point.
PathHit nearestOnPath(const std::vector<vec2>& pts, vec2 p) {
    float best = 1e9f, bestT = 0, total = 0, acc = 0;
    for (size_t k = 1; k < pts.size(); ++k) {
        float dx = pts[k].x - pts[k - 1].x, dz = pts[k].y - pts[k - 1].y;
        total += std::sqrt(dx * dx + dz * dz);
    }
    for (size_t k = 1; k < pts.size(); ++k) {
        vec2 a = pts[k - 1], b = pts[k];
        float ex = b.x - a.x, ez = b.y - a.y, len2 = ex * ex + ez * ez, len = std::sqrt(len2);
        float u = clampf(((p.x - a.x) * ex + (p.y - a.y) * ez) / std::max(len2, 1e-12f), 0.f, 1.f);
        float qx = a.x + ex * u - p.x, qz = a.y + ez * u - p.y;
        float d = std::sqrt(qx * qx + qz * qz);
        if (d < best) { best = d; bestT = (acc + u * len) / std::max(total, 1e-9f); }
        acc += len;
    }
    return {best, bestT};
}
// Catmull-Rom resample of control points.
std::vector<vec2> smoothPath(const std::vector<vec2>& c, int perSeg) {
    std::vector<vec2> out;
    for (size_t k = 0; k + 1 < c.size(); ++k) {
        vec2 p0 = c[k > 0 ? k - 1 : k], p1 = c[k], p2 = c[k + 1], p3 = c[k + 2 < c.size() ? k + 2 : k + 1];
        for (int s = 0; s < perSeg; ++s) {
            float t = float(s) / perSeg, t2 = t * t, t3 = t2 * t;
            auto cr = [&](float a, float b, float cc, float d) {
                return 0.5f * (2 * b + (-a + cc) * t + (2 * a - 5 * b + 4 * cc - d) * t2 + (-a + 3 * b - 3 * cc + d) * t3);
            };
            out.push_back({cr(p0.x, p1.x, p2.x, p3.x), cr(p0.y, p1.y, p2.y, p3.y)});
        }
    }
    out.push_back(c.back());
    return out;
}
}  // namespace

const char* layoutName(Layout l) {
    switch (l) {
        case Layout::Sandbox: return "SANDBOX";
        case Layout::Beach: return "BEACH";
        case Layout::Creek: return "CREEK";
        case Layout::Island: return "ISLAND";
        case Layout::Garden: return "GARDEN";
    }
    return "?";
}

float Terrain::sample(const std::vector<float>& a, float x, float z) const {
    float fi = clampf(x / dx - 0.5f, 0.f, float(nx - 1)), fj = clampf(z / dx - 0.5f, 0.f, float(nz - 1));
    int i0 = int(fi), j0 = int(fj), i1 = std::min(i0 + 1, nx - 1), j1 = std::min(j0 + 1, nz - 1);
    float tx = fi - i0, tz = fj - j0;
    return lerpf(lerpf(a[at(i0, j0)], a[at(i1, j0)], tx), lerpf(a[at(i0, j1)], a[at(i1, j1)], tx), tz);
}

Terrain makeTerrain(Layout layout, int nx, int nz, float dx, uint32_t seed) {
    Terrain t;
    t.layout = layout;
    t.nx = nx; t.nz = nz; t.dx = dx;
    size_t N = size_t(nx) * nz;
    t.surface.assign(N, 0); t.rock.assign(N, 0); t.moist.assign(N, 0); t.sea.assign(N, 0);
    const float W = t.width(), D = t.depth();
    const float so = float(seed % 997) * 0.731f;
    Rng rng(seed * 2654435761u + 7);

    if (layout == Layout::Sandbox) {
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                float x = (i + 0.5f) * dx, z = (j + 0.5f) * dx;
                float n = fbm(x * 14 + so, z * 14, 2) * 0.008f;
                float dune = 0.016f * std::exp(-((x - 0.27f * W) * (x - 0.27f * W) + (z - 0.35f * D) * (z - 0.35f * D)) / (0.11f * 0.11f));
                float edge = std::min(std::min(x, W - x), std::min(z, D - z));
                float bank = 0.006f * std::exp(-edge / 0.03f);
                t.surface[t.at(i, j)] = 0.045f + n + dune + bank;
            }
        t.castleSpot = {W * 0.5f, D * 0.55f};
        t.bare = t.surface;
        return t;
    }

    if (layout == Layout::Garden) {
        // Your own plot: a lawn with a tilled bed at the front, a meadow of tall grass, a pond with
        // a sandy shore, and a snowy hill at the back. Every kind of ground in one place.
        t.slab = true;
        t.seep = 0.f;   // clay under the garden: the pond holds
        t.dirt.assign(N, 1.f); t.snow.assign(N, 0.f); t.grass.assign(N, 0.f); t.water.assign(N, 0.f);
        const vec2 pond = {W * 0.27f, D * 0.60f};
        const vec2 hill = {W * 0.16f, D * 0.17f};
        const vec2 bed = {W * 0.58f, D * 0.80f};
        const vec2 meadow = {W * 0.80f, D * 0.30f};
        const float pondLevel = 0.036f;
        // Features keep their shape and grow with the plot.
        const float g = std::sqrt((W * D) / (0.72f * 0.44f));
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                float x = (i + 0.5f) * dx, z = (j + 0.5f) * dx;
                int c = t.at(i, j);
                float h = 0.042f + fbm(x * 9 + so, z * 9, 3) * 0.006f;
                // Pond: an irregular bowl, with a beach of sand around its near side.
                float px = (x - pond.x) / (0.115f * g), pz = (z - pond.y) / (0.085f * g);
                float pr = std::sqrt(px * px + pz * pz) * (1.f + fbm(x * 14 + so, z * 14, 2) * 0.35f);
                float bowl = sstep(1.0f, 0.35f, pr);
                h -= bowl * 0.020f * std::min(g, 1.5f);
                float sandK = sstep(1.55f, 1.15f, pr) * sstep(-0.35f, 0.15f, (z - pond.y) / (0.085f * g) + (x - pond.x) / (0.3f * g));
                sandK = std::max(sandK, sstep(1.1f, 0.8f, pr));   // the pond bed is sand too
                // Snowy hill in the far-left corner.
                float hx = (x - hill.x) / (0.15f * g), hz = (z - hill.y) / (0.125f * g);
                float hr = std::sqrt(hx * hx + hz * hz);
                float up = sstep(1.0f, 0.0f, hr);
                h += up * 0.030f * std::min(g, 1.6f);   // gentle enough for loose powder to lie on
                float snowK = sstep(0.95f, 0.70f, hr + fbm(x * 16, z * 16 + so, 2) * 0.3f);
                // Tilled bed (bare, damp soil) and the meadow.
                float bx = (x - bed.x) / (0.105f * g), bz = (z - bed.y) / (0.050f * g);
                float bedK = sstep(1.0f, 0.85f, std::max(std::fabs(bx), std::fabs(bz)));
                h -= bedK * 0.002f;
                h += bedK * 0.0009f * std::sin(x * 420.f);   // furrows
                float mx = (x - meadow.x) / (0.15f * g), mz = (z - meadow.y) / (0.12f * g);
                float meadowK = sstep(1.0f, 0.7f, std::sqrt(mx * mx + mz * mz) + fbm(x * 12 + so, z * 12, 2) * 0.4f);

                float dirtF = clampf(1.f - sandK - snowK, 0.f, 1.f);
                float grassV = 0.5f * sstep(0.02f, 0.2f, 0.5f + fbm(x * 11 - so, z * 11, 2));   // lawn, a little patchy
                grassV = std::max(grassV, meadowK);
                grassV *= (1.f - bedK) * (dirtF > 0.6f ? 1.f : 0.f);
                t.surface[c] = std::max(h, 0.004f);
                t.dirt[c] = dirtF;
                t.snow[c] = snowK * (1.f - sandK);
                t.grass[c] = grassV;
                float depth = pondLevel - t.surface[c];
                t.water[c] = (pr < 1.05f && depth > 0) ? depth : 0.f;
                t.moist[c] = t.water[c] > 0 ? 1.f : (bedK > 0.5f ? 0.30f : (snowK > 0.5f ? 0.f : 0.10f + 0.5f * sstep(1.5f, 1.0f, pr)));
            }
        auto rock = [&](float x, float z, float r, float hgt) {
            RockSpec s;
            s.center = {x, t.sample(t.surface, x, z) + hgt * 0.15f, z};
            s.radii = {r, hgt, r * 0.9f};
            s.yaw = rng.range(0, 6.28f);
            s.seed = uint32_t(rng.next());
            t.rocks.push_back(s);
        };
        rock(W * 0.44f, D * 0.45f, 0.030f, 0.024f);
        rock(W * 0.07f, D * 0.52f, 0.022f, 0.018f);
        rock(W * 0.93f, D * 0.62f, 0.018f, 0.014f);
        t.castleSpot = {W * 0.55f, D * 0.5f};
        t.bare = t.surface;
        return t;
    }

    // Coastal layouts: sea along the far wall (z = 0), land rising toward the player.
    t.slab = true;
    t.seaOn = true;
    t.seaLevel = 0.036f;
    const float sl = t.seaLevel;
    const float deep = 0.032f;  // sea floor depth below sea level
    std::vector<float> shore(nx);
    for (int i = 0; i < nx; ++i) {
        float x = (i + 0.5f) * dx, u = x / W;
        shore[i] = D * (0.50f + 0.08f * std::sin(u * 5.0f + so) + 0.03f * std::sin(u * 13.f + 1.7f * so)) + fbm(u * 6, so, 2) * D * 0.05f;
    }
    // Creek path (control points in normalised coordinates), from the land to the sea.
    std::vector<vec2> creek;
    if (layout == Layout::Creek) {
        std::vector<vec2> c = {{0.03f, 1.02f}, {0.16f, 0.84f}, {0.13f, 0.66f}, {0.30f, 0.55f}, {0.44f, 0.47f}, {0.50f, 0.30f}, {0.53f, 0.12f}};
        for (vec2& p : c) { p.x *= W; p.y *= D; }
        creek = smoothPath(c, 12);
    }
    const vec2 isle = {W * 0.47f, D * 0.60f};
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            float x = (i + 0.5f) * dx, z = (j + 0.5f) * dx;
            float h, u;  // u: distance inland from the waterline (negative = seaward)
            if (layout == Layout::Island) {
                float ax = (x - isle.x) / (0.23f * W / 0.72f), az = (z - isle.y) / (0.155f * D / 0.44f);
                float th = std::atan2(az, ax);
                float rr = 1.f + 0.10f * std::sin(3 * th + so) + 0.06f * std::sin(5 * th + 2 * so) + fbm(x * 8 + so, z * 8, 2) * 0.25f;
                float r = std::sqrt(ax * ax + az * az) / rr;
                u = (1.f - r) * 0.16f * std::sqrt((W * D) / (0.72f * 0.44f));
            } else {
                u = z - shore[i];
            }
            if (u < 0) h = sl - deep * (1.f - std::exp(u / 0.14f));
            else {
                float rise = 0.018f * (1.f - std::exp(-u / 0.095f));
                float dunes = 0.014f * sstep(0.10f, 0.20f, u) * (0.55f + fbm(x * 7 + so, z * 7 - so, 3) * 1.6f);
                h = sl + rise + std::max(0.f, dunes);
            }
            // Ripples left by the tide on wet sand, and general unevenness.
            float wet = 1.f - sstep(0.f, 0.05f, u);
            h += 0.0007f * std::sin(z * 230.f + 3.f * std::sin(x * 11.f)) * wet * sstep(-0.05f, -0.005f, u);
            h += fbm(x * 30 + so, z * 30, 2) * 0.002f;
            if (!creek.empty()) {
                PathHit ph = nearestOnPath(creek, {x, z});
                // A tidal creek: below sea level near the mouth, a shallow stream at its head.
                float halfW = 0.016f + 0.024f * ph.t;
                float bed = sl + 0.006f - 0.018f * std::pow(ph.t, 0.7f);
                if (ph.dist < halfW * 1.8f) {
                    float k = clampf(ph.dist / (halfW * 1.8f), 0.f, 1.f);
                    float carved = bed + (h - bed) * k * k * (3 - 2 * k);
                    h = std::min(h, carved);
                }
            }
            h = std::max(h, 0.003f);
            int c = t.at(i, j);
            t.surface[c] = h;
            // Moisture: saturated below the waterline, a damp swash band, dry dunes.
            float m = h < sl ? 1.f : lerpf(0.85f, 0.03f, sstep(0.0f, 0.05f, u));
            t.moist[c] = m;
            t.sea[c] = (u < -0.022f && h < sl - 0.004f) ? 1 : 0;
        }
    // Creek banks stay damp (the stream wicks into them).
    if (!creek.empty()) {
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                PathHit ph = nearestOnPath(creek, {(i + 0.5f) * dx, (j + 0.5f) * dx});
                if (ph.dist < 0.05f) t.moist[t.at(i, j)] = std::max(t.moist[t.at(i, j)], lerpf(0.9f, 0.2f, ph.dist / 0.05f));
            }
        t.springs.push_back({creek.front().x, std::min(creek.front().y, D - 0.01f), 4.0e-5f});
        if (t.springs.back().x < 0.01f) t.springs.back().x = 0.01f;
    }

    // Rocks: a headland of boulders reaching into the sea, and a few loners.
    auto rock = [&](float x, float z, float r, float hgt, float sq) {
        RockSpec s;
        s.center = {x, t.sample(t.surface, x, z) + hgt * 0.15f, z};
        s.radii = {r, hgt, r * sq};
        s.yaw = rng.range(0, 6.28f);
        s.seed = uint32_t(rng.next());
        t.rocks.push_back(s);
    };
    if (layout == Layout::Beach) {
        float hx = W * 0.09f;
        int ih = int(hx / dx);
        float zs = shore[ih];
        rock(hx, zs + 0.03f, 0.055f, 0.050f, 0.8f);
        rock(hx + 0.045f, zs - 0.015f, 0.040f, 0.034f, 0.9f);
        rock(hx + 0.01f, zs - 0.06f, 0.030f, 0.022f, 1.1f);
        rock(W * 0.80f, shore[int(W * 0.80f / dx)] - 0.05f, 0.022f, 0.020f, 1.f);
        rock(W * 0.62f, D * 0.86f, 0.016f, 0.012f, 1.f);
        t.castleSpot = {W * 0.52f, std::min(D - 0.07f, shore[nx / 2] + 0.11f)};
    } else if (layout == Layout::Creek) {
        rock(W * 0.86f, shore[int(W * 0.86f / dx)] + 0.01f, 0.05f, 0.042f, 0.8f);
        rock(W * 0.92f, shore[int(W * 0.92f / dx)] - 0.05f, 0.032f, 0.026f, 1.f);
        rock(W * 0.30f, D * 0.30f, 0.020f, 0.018f, 1.f);
        rock(W * 0.24f, D * 0.88f, 0.018f, 0.014f, 1.2f);
        t.castleSpot = {W * 0.74f, std::min(D - 0.07f, shore[int(W * 0.74f / dx)] + 0.10f)};
    } else {
        rock(isle.x + 0.17f, isle.y - 0.06f, 0.035f, 0.032f, 0.9f);
        rock(isle.x - 0.20f, isle.y + 0.05f, 0.028f, 0.022f, 1.1f);
        rock(W * 0.12f, D * 0.18f, 0.030f, 0.026f, 1.f);
        rock(W * 0.86f, D * 0.85f, 0.025f, 0.02f, 1.f);
        t.castleSpot = {isle.x, isle.y + 0.01f};
    }
    t.bare = t.surface;
    return t;
}

void addCastle(Terrain& t, vec2 c) {
    for (int j = 0; j < t.nz; ++j)
        for (int i = 0; i < t.nx; ++i) {
            float x = (i + 0.5f) * t.dx, z = (j + 0.5f) * t.dx;
            float r = std::sqrt((x - c.x) * (x - c.x) + (z - c.y) * (z - c.y));
            if (r > 0.09f) continue;
            float keep = 0.060f * (1.f - smoothstep(0.030f, 0.036f, r));
            float mound = 0.006f * (1.f - smoothstep(0.03f, 0.06f, r));
            float ang = std::atan2(z - c.y, x - c.x);
            float cren = (r > 0.024f && r < 0.036f && std::cos(ang * 8.f) > 0.3f) ? 0.008f : 0.f;
            int k = t.at(i, j);
            t.surface[k] = t.bare[k] + std::max(keep + cren * (keep > 0.03f ? 1.f : 0.f), mound);
            if (r < 0.08f) t.moist[k] = 0.45f;
        }
}

Terrain makeOvergrown(int nx, int nz, float dx, uint32_t seed) {
    Terrain t;
    t.layout = Layout::Garden;
    t.nx = nx; t.nz = nz; t.dx = dx;
    const size_t N = size_t(nx) * nz;
    t.surface.assign(N, 0); t.rock.assign(N, 0); t.moist.assign(N, 0); t.sea.assign(N, 0);
    t.slab = true;
    t.seep = 0.f;
    t.dirt.assign(N, 1.f); t.snow.assign(N, 0.f); t.grass.assign(N, 0.f); t.water.assign(N, 0.f);
    const float W = t.width(), D = t.depth();
    const float so = float(seed % 997) * 0.731f;
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            const float x = (i + 0.5f) * dx, z = (j + 0.5f) * dx;
            const int c = t.at(i, j);
            // Lumpy, uneven ground, a little higher at the back, with three broad rises (11-17 cm across, about 1 cm high).
            float h = 0.040f + fbm(x * 7 + so, z * 7, 3) * 0.006f + fbm(x * 23, z * 23 + so, 2) * 0.0025f + 0.004f * (1.f - z / D);
            auto rise = [&](float cx, float cz, float r, float hgt) {
                const float d2 = ((x - cx) * (x - cx) + (z - cz) * (z - cz)) / (r * r);
                return hgt * std::exp(-d2 * 2.2f) * (0.8f + 0.4f * fbm(x * 31 + cx * 9, z * 31, 2));
            };
            h += rise(W * 0.24f, D * 0.30f, 0.080f, 0.011f) + rise(W * 0.70f, D * 0.42f, 0.065f, 0.008f) + rise(W * 0.88f, D * 0.70f, 0.060f, 0.009f);
            t.surface[c] = std::max(h, 0.004f);
            // Weeds in three clumps of neglect (back left, round the log at the back right, along the left edge), each
            // broken into tufts by noise, with bare soil between; nothing in the near work area.
            auto clump = [&](float cx, float cz, float rx, float rz) {
                const float d2 = (x - cx) * (x - cx) / (rx * rx) + (z - cz) * (z - cz) / (rz * rz);
                return std::exp(-d2 * 1.6f);
            };
            const float near = sstep(D * 0.80f, D * 0.66f, z);
            const float c3 = std::max(std::max(clump(W * 0.17f, D * 0.20f, 0.11f, 0.075f), clump(W * 0.80f, D * 0.24f, 0.10f, 0.07f)),
                                      clump(W * 0.05f, D * 0.56f, 0.035f, 0.11f));
            const float tuft = 0.5f + fbm(x * 30 - so, z * 30 + 3.1f, 2);
            const float weed = sstep(0.50f, 0.60f, tuft * (0.50f + 0.80f * c3)) * near;
            t.grass[c] = weed * 0.95f;
            // Dry, as long abandoned; old rain has left darker stains round the clumps and under the log.
            t.moist[c] = 0.04f + 0.07f * sstep(0.35f, 0.75f, c3) * sstep(0.4f, 0.6f, 0.5f + fbm(x * 9 + 2.f, z * 9 - so, 2));
        }
    t.castleSpot = {W * 0.5f, D * 0.5f};
    t.bare = t.surface;
    return t;
}
