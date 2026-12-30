#include "sim/sandsim.h"
#include <cstring>
#include <limits>
#include "core/log.h"
#include "core/simd.h"
#include "sim/terrain.h"

#if defined(_MSC_VER)
#define SB_RESTRICT __restrict
#else
#define SB_RESTRICT __restrict__
#endif

namespace {
constexpr float kWall = 10.0f;           // ghost-cell height: nothing flows into the walls
constexpr float kWallTop = 0.10f;         // wall height above the floor, for shadows / AO
constexpr float kMaxSand = 0.35f;
constexpr int kWakeFrames = 12;
constexpr float kWakeChange = 1e-5f;   // per-iteration height change that keeps a tile awake
constexpr float kTopLayer = 0.01f;        // sand thickness that carries the moisture value
constexpr float kPoreDepth = 0.0035f;     // water depth that saturates the top layer
constexpr float kG = 9.81f;
constexpr float kSqrt2 = 1.41421356f;

// Water / erosion constants (tuned by eye at 2.5 mm cells).
constexpr float kFriction = 0.003f;       // linear bed friction, m/s
constexpr float kMaxSpeed = 1.5f;
constexpr float kInfiltrate = 0.004f;     // m/s into dry sand
constexpr float kSeep = 0.001f;           // m/s through saturated sand to the deep layer
constexpr float kWick = 1.2f;             // 1/s, moisture creep from neighbouring water
constexpr float kCapacity = 0.02f;
constexpr float kErode = 6.0f;
constexpr float kDeposit = 4.0f;
constexpr float kImpulse = 0.6f;
constexpr float kSplash = 1.5e-3f;
constexpr float kDrain = 0.08f;           // 1/s, excess moisture above field capacity drains away
constexpr float kEvaporate = 1.0f / 1800; // 1/s, damp sand dries over ~15 min
constexpr float kSunTan = 0.86f;          // light slope along +x (light from -x, ~41 deg)

inline float sstep(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3 - 2 * t);
}
// Angle of repose (as tan) vs moisture: dry ~32 deg, damp ~80 deg (capillary bridges), saturated ~15 deg.
inline float tanRepose(float m) {
    float t = 0.62f + (6.0f - 0.62f) * sstep(0.03f, 0.30f, m);
    return t + (0.27f - t) * sstep(0.70f, 0.98f, m);
}
inline float cohesion(float m) { return sstep(0.03f, 0.30f, m) * (1.f - sstep(0.70f, 0.98f, m)); }
inline V4 sstep4(float e0, float e1, V4 x) {
    V4 t = vmin(vmax((x - vset(e0)) * vset(1.f / (e1 - e0)), vset(0.f)), vset(1.f));
    return t * t * (vset(3.f) - vset(2.f) * t);
}
inline V4 cohesion4(V4 m) { return sstep4(0.03f, 0.30f, m) * (vset(1.f) - sstep4(0.70f, 0.98f, m)); }

// ---- ground materials ----
constexpr float kMatLayer = 0.004f;   // thickness of the layer whose material you see and dig
constexpr float kHardCut = 0.06f;     // m/s a tool cuts into ground of resistance 2
// Slope a cell holds, by what it is made of.
//   sand  as before: dry 32 deg, damp near-vertical, saturated 15 deg
//   snow  powder flows flatter than dry sand; packed (pressed or misted) it holds walls; slush
//   dirt  firm where it lies, crumbly once dug and piled, mud when soaked
//   turf  roots bind the soil
inline float matRepose(float m, float d, float s, float g, bool loose) {
    float t = tanRepose(m) * (1.f - d - s);
    if (d > 0.005f) {
        float td = loose ? 0.95f + 1.3f * sstep(0.05f, 0.4f, m) : 2.4f + 2.0f * sstep(0.05f, 0.4f, m);
        td += (0.45f - td) * sstep(0.88f, 1.0f, m);
        t += td * d;
    }
    if (s > 0.005f) {
        float ts = 0.55f + 5.0f * sstep(0.20f, 0.45f, m);
        ts += (0.35f - ts) * sstep(0.75f, 0.95f, m);
        t += ts * s;
    }
    return t + 5.f * g;
}
inline void mixTop(float& a, float in, float dh, float layer) {
    float keep = layer - dh;
    keep = keep > 0 ? keep : 0;
    a = (a * keep + in * dh) / (keep + dh);
}
inline float fmax0(float a) { return a > 0 ? a : 0; }
}  // namespace

void SandSim::init(int nx_, int nz_, float dx_, JobPool* pool) {
    nx = nx_; nz = nz_; dx = dx_;
    px = nx + 2; pz = nz + 2;
    ntx = (nx + TS - 1) / TS; ntz = (nz + TS - 1) / TS;
    pool_ = pool;
    size_t N = size_t(px) * pz;
    h.assign(N, kWall);
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) h[idx(i, j)] = 0;
    w.assign(N, 0); m.assign(N, 0); s.assign(N, 0);
    rock.assign(N, 0); foam.assign(N, 0); foam2_.assign(N, 0); seaMask.assign(N, 0);
    dirt.assign(N, 0); snow.assign(N, 0); grass.assign(N, 0);
    dirt2_.assign(N, 0); snow2_.assign(N, 0); native_.assign(N, 0); baseDirt_.assign(N, 0); baseSnow_.assign(N, 0);
    pond_.assign(N, 0);
    h2_ = h; m2_.assign(N, 0); s2_.assign(N, 0);
    fl_.assign(N, 0); fr_.assign(N, 0); ft_.assign(N, 0); fb_.assign(N, 0);
    velx.assign(N, 0); velz.assign(N, 0); r_.assign(N, 0); tout_.assign(N, 0); lim_.assign(N, 0);
    target_.assign(N, 0); mtarget_.assign(N, 0);
    base_.assign(N, 0);
    // Static per-cell scatter of the repose angle (+-12%): real piles are lumpy, and it breaks
    // up the octagonal facets an 8-neighbour relaxation would otherwise carve.
    jitter_.assign(N, 1.f);
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) jitter_[idx(i, j)] = 0.88f + 0.24f * hash2(i * 7 + 13, j * 11 + 5);
    shade.assign(size_t(nx) * nz * 2, 255);
    bandDirty.assign(ntz, 1);
    int T = ntx * ntz;
    wake_.assign(T, 0); waterTile_.assign(T, 0); wetTile_.assign(T, 0); prevWater2_.assign(T, 0);
    setS_.assign(T, 0); setS2_.assign(T, 0); setW_.assign(T, 0); setW2_.assign(T, 0);
    tileChange_.assign(T, 0); tileMoistChange_.assign(T, 0);
    tileHasWater_.assign(T, 0); tileWet_.assign(T, 0); tileMoistWake_.assign(T, 0);
    tileTanDrop_.assign(T, 0);
    tileMaxDepth_.assign(T, 0);
    tileWaterDelta_.assign(T, 0); tileFoamMax_.assign(T, 0); tileSeenAcc_.assign(T, 0); tileFoamWas_.assign(T, 0);
    tileMoistAcc_.assign(T, 0);
    tileSplash_.assign(T, {});
}

void SandSim::loadTerrain(const Terrain& t) {
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            int c = idx(i, j), k = t.at(i, j);
            rock[c] = t.rock[k];
            target_[c] = std::max(t.surface[k], t.rock[k]);
            base_[c] = std::max(t.bare[k], t.rock[k]);
            h[c] = target_[c];
            m[c] = mtarget_[c] = t.moist[k];
            seaMask[c] = t.sea[k];
            w[c] = 0; s[c] = 0; foam[c] = 0;
            dirt[c] = baseDirt_[c] = t.dirt.empty() ? 0.f : t.dirt[k];
            snow[c] = baseSnow_[c] = t.snow.empty() ? 0.f : t.snow[k];
            grass[c] = t.grass.empty() ? 0.f : t.grass[k];
            pond_[c] = t.water.empty() ? 0.f : t.water[k];
            native_[c] = target_[c];
        }
    ++grassVersion;
    sea.on = t.seaOn;
    sea.level = t.seaLevel;
    seepScale = t.seep;
    springs.clear();
    for (const Terrain::Spring& sp : t.springs) springs.push_back({sp.x, sp.z, sp.rate});
    // Sea tiles: open water far from any land is held flat and skipped; only the surf band near
    // the shore is simulated. Waves enter at the edge of the simulated band.
    seaTiles_.clear();
    int T = ntx * ntz;
    std::vector<uint8_t> anySea(T, 0), allSea(T, 1), land(T, 0);
    for (int tj = 0; tj < ntz; ++tj)
        for (int ti = 0; ti < ntx; ++ti) {
            int t = tj * ntx + ti;
            for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j)
                for (int i = ti * TS; i < std::min(nx, ti * TS + TS); ++i) {
                    if (seaMask[idx(i, j)]) anySea[t] = 1;
                    else allSea[t] = 0;
                }
            land[t] = !allSea[t];
        }
    calm_.assign(T, 0);
    seaBandMin_ = ntz; seaBandMax_ = -1;
    for (int tj = 0; tj < ntz; ++tj)
        for (int ti = 0; ti < ntx; ++ti) {
            int t = tj * ntx + ti;
            if (!anySea[t]) continue;
            seaBandMin_ = std::min(seaBandMin_, tj);
            seaBandMax_ = std::max(seaBandMax_, tj);
            bool nearLand = false;
            for (int dj = -1; dj <= 1 && !nearLand; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    int a = ti + di, b = tj + dj;
                    if (a >= 0 && b >= 0 && a < ntx && b < ntz && land[b * ntx + a]) { nearLand = true; break; }
                }
            if (allSea[t] && !nearLand) calm_[t] = 1;
            else seaTiles_.push_back(t);
        }
    waveRow0_.assign(nx, -1);
    for (int i = 0; i < nx; ++i)
        for (int j = 0; j < nz; ++j)
            if (seaMask[idx(i, j)] && !calm_[(j / TS) * ntx + i / TS]) { waveRow0_[i] = j; break; }
    std::fill(fl_.begin(), fl_.end(), 0.f); std::fill(fr_.begin(), fr_.end(), 0.f);
    std::fill(ft_.begin(), ft_.end(), 0.f); std::fill(fb_.begin(), fb_.end(), 0.f);
    std::fill(velx.begin(), velx.end(), 0.f); std::fill(velz.begin(), velz.end(), 0.f);
    std::fill(s2_.begin(), s2_.end(), 0.f); std::fill(foam2_.begin(), foam2_.end(), 0.f);
    std::fill(waterTile_.begin(), waterTile_.end(), 0);
    splashes.clear();
    wakeAll();
}

void SandSim::fillSea() {
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            int c = idx(i, j);
            if (sea.on && seaMask[c]) w[c] = std::max(w[c], fmax0(sea.level - h[c]));
            if (pond_[c] > 0) {
                w[c] = std::max(w[c], pond_[c]);
                m[c] = 1.f;
                waterTile_[(j / TS) * ntx + i / TS] = 1;
            }
        }
    for (int b = 0; b < ntz; ++b) bandDirty[b] = 1;
}

float SandSim::allowedCut(int c, float d) const {
    // Whatever has been piled above the native ground is loose and comes away freely.
    float loose = fmax0(h[c] - native_[c]);
    float firm = d - loose;
    if (firm <= 0) return d;
    float R = 1.f + 5.f * dirt[c] * (1.f - 0.6f * sstep(0.5f, 0.95f, m[c])) + 12.f * grass[c] - 0.3f * snow[c];
    if (R <= 1.05f) return d;
    float allow = kHardCut * carveDt * carveBite / (R - 1.f);
    return loose + (firm < allow ? firm : allow);
}

void SandSim::sowGrass(float x, float z, float r, float height) {
    int i0 = std::max(0, int((x - r) / dx)), i1 = std::min(nx - 1, int((x + r) / dx));
    int j0 = std::max(0, int((z - r) / dx)), j1 = std::min(nz - 1, int((z + r) / dx));
    bool any = false;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float cx = (i + 0.5f) * dx - x, cz = (j + 0.5f) * dx - z;
            int c = idx(i, j);
            if (cx * cx + cz * cz > r * r || dirt[c] < 0.5f || grass[c] >= height) continue;
            grass[c] = height;
            any = true;
        }
    if (any) { wakeRect(i0, j0, i1, j1); ++grassVersion; }
}

bool SandSim::growGrass(float step, uint32_t seed) {
    uint32_t r = seed * 747796405u + 2891336453u;
    auto rnd = [&]() { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return float(r & 0xffffffu) / float(0x1000000u); };
    std::vector<int> born;
    bool changed = false;
    const int nb[4] = {1, -1, px, -px};
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            const int c = idx(i, j);
            const float g = grass[c];
            if (g <= 0.f || w[c] > 0.002f) continue;
            if (g < 0.5f) {   // short: it grows toward lawn (faster in damp ground)
                grass[c] = std::min(0.5f, g + step * (m[c] > 0.10f ? 0.0065f : 0.0042f));
                if ((g < 0.25f) != (grass[c] < 0.25f)) { bandDirty[j / TS] = 1; changed = true; }
                continue;
            }
            for (int q = 0; q < 4; ++q) {   // a lawn's neighbours
                const int n = c + nb[q];
                const int ni = i + (q == 0 ? 1 : q == 1 ? -1 : 0), nj = j + (q == 2 ? 1 : q == 3 ? -1 : 0);
                if (ni < 0 || nj < 0 || ni >= nx || nj >= nz) continue;
                if (grass[n] > 0.02f || dirt[n] < 0.5f || snow[n] > 0.3f || w[n] > 0.001f || m[n] < 0.03f) continue;
                if (rnd() < step * (m[n] > 0.15f ? 0.05f : 0.025f)) born.push_back(n);
            }
        }
    for (int c : born) {
        if (grass[c] > 0.02f) continue;
        grass[c] = 0.10f;
        bandDirty[std::max(0, c / px - 1) / TS] = 1;
        changed = true;
    }
    if (changed) ++grassVersion;
    return changed;
}

bool SandSim::isSea(float x, float z) const {
    int i = int(x / dx), j = int(z / dx);
    if (i < 0 || j < 0 || i >= nx || j >= nz) return false;
    return seaMask[idx(i, j)] != 0;
}

void SandSim::applyBuildProgress(float k) {
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            int c = idx(i, j);
            h[c] = std::max(target_[c] * k, rock[c] * std::min(1.f, k * 1.5f));
        }
    std::fill(bandDirty.begin(), bandDirty.end(), 1);
}

void SandSim::relaxToward(float k) {
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            int c = idx(i, j);
            h[c] += (target_[c] - h[c]) * k;
            if (!seaMask[c]) w[c] *= (1 - k);
            s[c] *= (1 - k);
            m[c] += (mtarget_[c] - m[c]) * k;
        }
    wakeAll();
}

void SandSim::wakeTile(int ti, int tj, int frames) {
    if (ti < 0 || tj < 0 || ti >= ntx || tj >= ntz) return;
    uint8_t& wv = wake_[tj * ntx + ti];
    if (wv < frames) wv = uint8_t(frames);
}

void SandSim::wakeRect(int i0, int j0, int i1, int j1) {
    ++sandVersion;
    int ti0 = std::max(0, i0 / TS), tj0 = std::max(0, j0 / TS);
    int ti1 = std::min(ntx - 1, i1 / TS), tj1 = std::min(ntz - 1, j1 / TS);
    for (int tj = tj0; tj <= tj1; ++tj) {
        bandDirty[tj] = 1;
        for (int ti = ti0; ti <= ti1; ++ti) wakeTile(ti, tj, kWakeFrames);
    }
}

void SandSim::wakeAll() {
    ++sandVersion;
    std::fill(wake_.begin(), wake_.end(), uint8_t(kWakeFrames));
    std::fill(bandDirty.begin(), bandDirty.end(), 1);
}

float SandSim::bilinear(const std::vector<float>& a, float x, float z) const {
    float fi = clampf(x / dx - 0.5f, 0.f, float(nx - 1));
    float fj = clampf(z / dx - 0.5f, 0.f, float(nz - 1));
    int i0 = int(fi), j0 = int(fj);
    int i1 = std::min(i0 + 1, nx - 1), j1 = std::min(j0 + 1, nz - 1);
    float tx = fi - i0, tz = fj - j0;
    float a00 = a[idx(i0, j0)], a10 = a[idx(i1, j0)], a01 = a[idx(i0, j1)], a11 = a[idx(i1, j1)];
    return lerpf(lerpf(a00, a10, tx), lerpf(a01, a11, tx), tz);
}

float SandSim::totalWater() const {
    double t = 0;
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) t += w[idx(i, j)];
    return float(t * dx * dx);
}

void SandSim::forTiles(const std::vector<int>& tiles, const std::function<void(int, int, int)>& fn) {
    // One tile at a time measured best on the headset. Runs of neighbouring tiles (tileChunk > 1)
    // are faster on a desktop CPU, where side-by-side tiles on different cores fight over cache lines.
    pool_->parallelFor(int(tiles.size()), std::max(1, tileChunk), [&](int b, int e) {
        for (int k = b; k < e; ++k) {
            int t = tiles[k];
            fn(t % ntx, t / ntx, t);
        }
    });
}

void SandSim::dilate(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) const {
    std::fill(out.begin(), out.end(), 0);
    for (int tj = 0; tj < ntz; ++tj)
        for (int ti = 0; ti < ntx; ++ti) {
            if (!in[tj * ntx + ti]) continue;
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    int a = ti + di, b = tj + dj;
                    if (a >= 0 && b >= 0 && a < ntx && b < ntz) out[b * ntx + a] = 1;
                }
        }
}

void SandSim::listFrom(const std::vector<uint8_t>& flags, std::vector<int>& out) const {
    out.clear();
    for (int t = 0; t < int(flags.size()); ++t)
        if (flags[t]) out.push_back(t);
}

void SandSim::buildTileLists() {
    int T = ntx * ntz;
    for (int t = 0; t < T; ++t) setS_[t] = wake_[t] > 0;
    dilate(setS_, setS2_);
    for (int t = 0; t < T; ++t) setW_[t] = waterTile_[t];
    dilate(setW_, setW2_);
    // Tiles that drop out of the water set: clear the water state so stale flux can't come back.
    for (int t = 0; t < T; ++t) {
        if (prevWater2_[t] && !setW2_[t]) {
            int ti = t % ntx, tj = t / ntx;
            for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j)
                for (int i = ti * TS; i < std::min(nx, ti * TS + TS); ++i) {
                    int c = idx(i, j);
                    fl_[c] = fr_[c] = ft_[c] = fb_[c] = 0;
                    velx[c] = velz[c] = 0;
                    h[c] += s[c];
                    s[c] = s2_[c] = 0;
                    w[c] = seaMask[c] && sea.on ? fmax0(sea.level - h[c]) : 0.f;  // open sea stays full
                    foam[c] = foam2_[c] = 0;
                }
            bandDirty[tj] = 1;
        }
        prevWater2_[t] = setW2_[t];
    }
    listFrom(setS_, listS_);
    listFrom(setS2_, listS2_);
    listFrom(setW2_, listW2_);
    statActiveTiles = int(listS_.size());
    statWaterTiles = int(listW2_.size());
}

void SandSim::step(float dt) {
    double t0 = nowSeconds();
    dt = clampf(dt, 0.001f, 1.f / 30);
    time_ += dt;
    if (sea.on)
        for (int t : seaTiles_) waterTile_[t] = 1;
    for (const Spring& sp : springs) addWater(sp.x, sp.z, sp.rate * dt, 0, 0, 0);
    buildTileLists();

    statSubsteps = 0;
    passMs_[0] = passMs_[1] = passMs_[2] = 0;
    if (!listW2_.empty()) {
        // CFL. In the pipe model the pipes have a fixed cross-section, so waves travel at about
        // sqrt(g dx) whatever the depth; only shallow water needs the sqrt(g d) bound.
        float deep = clampf(maxDepth_, 0.002f, 0.004f);
        float sdtMax = std::min(0.0065f, 0.45f * dx / std::sqrt(kG * deep));
        int n = int(std::ceil(dt / sdtMax));
        n = std::max(1, std::min(n, 8));  // water moves <= 1 cell per substep; tiles are 16 wide
        float sdt = dt / n;
        for (int t : listW2_) {
            tileHasWater_[t] = 0; tileChange_[t] = 0; tileMoistChange_[t] = 0; tileMaxDepth_[t] = 0;
            tileWaterDelta_[t] = 0; tileFoamMax_[t] = 0;
        }
        for (int k = 0; k < n; ++k) waterSubstep(sdt);
        statSubsteps = n;
        for (int t : listW2_) {
            auto& v = tileSplash_[t];
            // Cap the spray (about 300 droplets a frame); excess splashes keep their water.
            for (const Splash& sp : v) if (splashes.size() < 150) splashes.push_back(sp); else w[idx(int(sp.x / dx), int(sp.z / dx))] += sp.volume / (dx * dx);
            v.clear();
        }
        waterBandMin = sea.on ? seaBandMin_ : ntz;
        waterBandMax = sea.on ? seaBandMax_ : -1;
        std::fill(waterTile_.begin(), waterTile_.end(), 0);
        maxDepth_ = 0;
        for (int t : listW2_) {
            maxDepth_ = std::max(maxDepth_, tileMaxDepth_[t]);
            int ti = t % ntx, tj = t / ntx;
            // Calm open-sea tiles are only ever simulated as the neighbours of shore tiles. They must
            // not become water tiles in their own right, or the whole sea wakes up a tile a frame.
            waterTile_[t] = tileHasWater_[t] && (calm_.empty() || !calm_[t]);
            // Redraw (re-shade, re-upload) the row only when something visible changed: the sand, foam,
            // or 20 microns of water level / a shade of dampness built up. A still pond costs nothing.
            tileSeenAcc_[t] += tileWaterDelta_[t] + tileMoistChange_[t] * 2e-3f;
            bool foamy = tileFoamMax_[t] > 0.004f;
            if (tileChange_[t] > 2e-6f || foamy || tileFoamWas_[t] || tileSeenAcc_[t] > 2e-5f) {
                bandDirty[tj] = 1;
                tileSeenAcc_[t] = 0;
            }
            tileFoamWas_[t] = foamy;
            if (tileHasWater_[t]) { waterBandMin = std::min(waterBandMin, tj); waterBandMax = std::max(waterBandMax, tj); }
            if (tileChange_[t] > kWakeChange || tileMoistChange_[t] > 0.01f) wakeTile(ti, tj, kWakeFrames);
            if (tileChange_[t] > 1e-4f) ++sandVersion;
        }
    } else {
        waterBandMin = sea.on ? seaBandMin_ : 0;
        waterBandMax = sea.on ? seaBandMax_ : -1;
    }

    double t1 = nowSeconds();
    statWaterMs = (t1 - t0) * 1000.0;
    // Published whole at the end: the main thread reads these while the next step is running.
    for (int k = 0; k < 3; ++k) statPassMs[k] = passMs_[k];
    moistureTick(dt);

    statTalusIters = 0;
    double t2 = nowSeconds();
    if (!listS_.empty())
        for (int it = 0; it < 6; ++it) {
            bool moved = talusIteration();
            ++statTalusIters;
            if (!moved) break;
            if (it >= 1 && (nowSeconds() - t0) * 1000.0 > talusBudgetMs) break;
        }
    double t3 = nowSeconds();
    statTalusMs = (t3 - t2) * 1000.0;

    updateShade();
    statShadeMs = (nowSeconds() - t3) * 1000.0;
    for (auto& wv : wake_) if (wv) --wv;
    statStepMs = (nowSeconds() - t0) * 1000.0;
}

// ---------------------------------------------------------------------------------------------
// Sand: two-pass, mass-conserving granular relaxation.
// Pass A: each active cell computes how much it sheds (T) and the ratio r = T / sum(excess).
// Pass B: each cell gathers r_j * excess_{j->c} from its 8 neighbours. No atomics, no races.
// ---------------------------------------------------------------------------------------------
bool SandSim::talusIteration() {
    const int o[8] = {-1, 1, -px, px, -px - 1, -px + 1, px - 1, px + 1};
    const float df[8] = {1, 1, 1, 1, kSqrt2, kSqrt2, kSqrt2, kSqrt2};
    const float ddx = dx;
    float* SB_RESTRICT H = h.data();
    float* SB_RESTRICT M = m.data();
    float* SB_RESTRICT R = r_.data();
    float* SB_RESTRICT Tt = tout_.data();
    float* SB_RESTRICT LIM = lim_.data();
    float* SB_RESTRICT H2 = h2_.data();
    float* SB_RESTRICT M2 = m2_.data();
    float* SB_RESTRICT D = dirt.data();
    float* SB_RESTRICT SN = snow.data();
    float* SB_RESTRICT G = grass.data();
    float* SB_RESTRICT D2 = dirt2_.data();
    float* SB_RESTRICT SN2 = snow2_.data();
    float* SB_RESTRICT NAT = native_.data();
    const float* SB_RESTRICT JIT = jitter_.data();
    const float* SB_RESTRICT ROCK = rock.data();
    const int pxl = px;
    const bool fast = simd;
    // No material holds a slope gentler than this (saturated sand, with the least jitter), so a
    // cell that stands no higher than this above its lowest neighbour cannot shed anything.
    const float dropMin = 0.25f * 0.88f * ddx;
    // Slides of under a micron are dropped: they never end (each pass halves them) and they are
    // a tenth of what keeps a tile awake.
    const float creep = fast ? creepMin : 0.f;
    if (tileShed_.size() != size_t(ntx) * ntz) tileShed_.resize(size_t(ntx) * ntz);
    std::fill(tileShed_.begin(), tileShed_.end(), uint8_t(0));

    forTiles(listS_, [&](int ti, int tj, int tile) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        bool shed = false;
        auto cell = [&](int c) {
                float hc = H[c];
                // A one-cell fin or spike can't be held up by cohesion; it crumbles like dry sand.
                float rx = std::min(hc - H[c - 1], hc - H[c + 1]);
                float rz = std::min(hc - H[c - pxl], hc - H[c + pxl]);
                float ra = std::min(hc - H[c - pxl - 1], hc - H[c + pxl + 1]);
                float rb = std::min(hc - H[c - pxl + 1], hc - H[c + pxl - 1]);
                float ridge = std::max(std::max(rx, rz), std::max(ra, rb));
                float dc = D[c], gc = G[c];
                float tr = matRepose(M[c], dc, SN[c], gc, hc > NAT[c] + 0.002f);
                tr = ridge > 0.0015f ? std::min(tr, 0.62f + 2.5f * dc + 5.f * gc) : tr;
                float L = tr * JIT[c] * ddx;
                LIM[c] = L;
                float emax = 0, esum = 0;
                for (int k = 0; k < 8; ++k) {
                    float e = fmax0(hc - H[c + o[k]] - L * df[k]);
                    emax = e > emax ? e : emax;
                    esum += e;
                }
                float T = 0.5f * emax;
                float avail = hc - ROCK[c];
                T = T < avail ? T : (avail > 0 ? avail : 0);
                T = T > creep ? T : 0.f;
                Tt[c] = T;
                R[c] = esum > 1e-12f ? T / esum : 0.f;
                shed |= T > 0;
        };
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            int i = i0;
            if (fast)
                for (; i + 4 <= i1; i += 4) {
                    int c = base + i;
                    V4 lo = vmin(vmin(vmin(vload(H + c - 1), vload(H + c + 1)), vmin(vload(H + c - pxl), vload(H + c + pxl))),
                                 vmin(vmin(vload(H + c - pxl - 1), vload(H + c - pxl + 1)), vmin(vload(H + c + pxl - 1), vload(H + c + pxl + 1))));
                    if (!vany((vload(H + c) - lo) > vset(dropMin))) {
                        vstore(Tt + c, vset(0.f)); vstore(R + c, vset(0.f));
                        continue;
                    }
                    cell(c); cell(c + 1); cell(c + 2); cell(c + 3);
                }
            for (; i < i1; ++i) cell(base + i);
        }
        tileShed_[tile] = shed;
    });

    bool anyShed = false;
    statShedTiles = 0;
    for (int t : listS_) statShedTiles += tileShed_[t] != 0;
    anyShed = statShedTiles > 0;
    // A tile is still when neither it nor a neighbouring tile shed: nothing can move in it.
    auto still = [&](int ti, int tj) {
        if (!fast) return false;
        for (int dj = -1; dj <= 1; ++dj)
            for (int di = -1; di <= 1; ++di) {
                int a = ti + di, b = tj + dj;
                if (a >= 0 && b >= 0 && a < ntx && b < ntz && tileShed_[b * ntx + a]) return false;
            }
        return true;
    };

    forTiles(listS2_, [&](int ti, int tj, int tile) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        float maxc = 0;
        if (still(ti, tj)) { tileChange_[tile] = 0; return; }
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            for (int i = i0; i < i1; ++i) {
                int c = base + i;
                if (fast && ((i - i0) & 3) == 0 && i + 4 <= i1) {
                    // Four cells that shed nothing and have no shedding neighbour: carried over as they are.
                    V4 any = vload(Tt + c);
                    for (int k = 0; k < 8; ++k) any = vmax(any, vload(R + c + o[k]));
                    if (!vany(any > vset(0.f))) {
                        vstore(H2 + c, vload(H + c)); vstore(M2 + c, vload(M + c));
                        vstore(D2 + c, vload(D + c)); vstore(SN2 + c, vload(SN + c));
                        i += 3;
                        continue;
                    }
                }
                float hc = H[c];
                float in = 0, inm = 0, ind = 0, ins = 0;
                for (int k = 0; k < 8; ++k) {
                    int n = c + o[k];
                    float f = R[n] * fmax0(H[n] - hc - LIM[n] * df[k]);
                    in += f;
                    inm += f * M[n];
                    ind += f * D[n];
                    ins += f * SN[n];
                }
                float hn = hc - Tt[c] + in;
                float keep = fmax0(kTopLayer - in);
                float mn = in > 1e-9f ? (M[c] * keep + inm) / (keep + in) : M[c];
                // What slides in covers what was there: materials mix into the top few millimetres.
                float keepM = fmax0(kMatLayer - in);
                D2[c] = in > 1e-9f ? (D[c] * keepM + ind) / (keepM + in) : D[c];
                SN2[c] = in > 1e-9f ? (SN[c] * keepM + ins) / (keepM + in) : SN[c];
                float moved = in + Tt[c];
                if (moved > 1e-6f && G[c] > 0) G[c] = fmax0(G[c] - moved / 0.003f);  // buried or torn turf
                H2[c] = hn;
                M2[c] = mn;
                float d = hn - hc;
                d = d < 0 ? -d : d;
                maxc = d > maxc ? d : maxc;
            }
        }
        tileChange_[tile] = maxc;
    });

    forTiles(listS2_, [&](int ti, int tj, int tile) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        bool inS = setS_[tile] != 0;
        if (still(ti, tj)) return;      // nothing was written to the scratch arrays, nothing to commit
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            for (int i = i0; i < i1; ++i) {
                int c = base + i;
                H[c] = H2[c];
                M[c] = M2[c];
                D[c] = D2[c];
                SN[c] = SN2[c];
                if (H2[c] < NAT[c]) NAT[c] = H2[c];
                if (inS) { R[c] = 0; Tt[c] = 0; }
            }
        }
    });

    for (int t : listS2_) {
        float ch = tileChange_[t];
        if (ch > kWakeChange) {
            int ti = t % ntx, tj = t / ntx;
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) wakeTile(ti + di, tj + dj, kWakeFrames);
        }
        if (ch > 2e-6f) bandDirty[t / ntx] = 1;
        if (ch > 1e-4f) ++sandVersion;
    }
    return anyShed || !fast;
}

// ---------------------------------------------------------------------------------------------
// Water: one substep of the virtual-pipes model plus erosion, infiltration and transport.
// ---------------------------------------------------------------------------------------------
void SandSim::waterSubstep(float dt) {
    float* H = h.data();
    float* Wd = w.data();
    float* M = m.data();
    float* FL = fl_.data();
    float* FR = fr_.data();
    float* FT = ft_.data();
    float* FB = fb_.data();
    float* VX = velx.data();
    float* VZ = velz.data();
    float* H2 = h2_.data();
    float* FO = foam.data();
    const float* ROCK = rock.data();
    const uint8_t* SEA = seaMask.data();
    const float* DIRT = dirt.data();
    const float* SNOW = snow.data();
    const float* GRASS = grass.data();
    const float ddx = dx, area = dx * dx;
    const float gdx = dt * kG * dx;
    const bool seaOn = sea.on;
    const float seaLevel = sea.level;

    // Each pass handles four cells at a time where it can; the one-cell loop after it finishes
    // the row and is the reference (set simd = false to run everything through it).
    const bool fast = simd;
    const V4 zero = vset(0.f), one = vset(1.f), half = vset(0.5f);
    const int pxl = px;

    double tp0 = nowSeconds();
    // W1: outflow flux to the 4 neighbours, scaled so a cell can't go negative.
    forTiles(listW2_, [&](int ti, int tj, int) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        const V4 vg = vset(gdx), vfr = vset(dt * kFriction), vad = vset(area / dt);
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            int i = i0;
            if (fast)
                for (; i + 4 <= i1; i += 4) {
                    int c = base + i;
                    V4 d = vload(Wd + c);
                    if (!vany(d > zero)) {
                        vstore(FL + c, zero); vstore(FR + c, zero); vstore(FT + c, zero); vstore(FB + c, zero);
                        continue;
                    }
                    V4 Hc = vload(H + c) + d;
                    V4 damp = one / (one + vfr / vmax(d, vset(5e-4f)));
                    V4 l = vmax(zero, vload(FL + c) * damp + vg * (Hc - vload(H + c - 1) - vload(Wd + c - 1)));
                    V4 r = vmax(zero, vload(FR + c) * damp + vg * (Hc - vload(H + c + 1) - vload(Wd + c + 1)));
                    V4 t = vmax(zero, vload(FT + c) * damp + vg * (Hc - vload(H + c - pxl) - vload(Wd + c - pxl)));
                    V4 b = vmax(zero, vload(FB + c) * damp + vg * (Hc - vload(H + c + pxl) - vload(Wd + c + pxl)));
                    V4 sum = l + r + t + b;
                    V4 K = vmin(d * vad / vmax(sum, vset(1e-12f)), one);
                    K = vsel((sum > vset(1e-12f)) & (d > zero), K, zero);
                    vstore(FL + c, l * K); vstore(FR + c, r * K); vstore(FT + c, t * K); vstore(FB + c, b * K);
                }
            for (; i < i1; ++i) {
                int c = base + i;
                float d = Wd[c];
                if (d <= 0) { FL[c] = FR[c] = FT[c] = FB[c] = 0; continue; }
                float Hc = H[c] + d;
                float damp = 1.f / (1.f + dt * kFriction / (d > 5e-4f ? d : 5e-4f));
                float l = fmax0(FL[c] * damp + gdx * (Hc - H[c - 1] - Wd[c - 1]));
                float r = fmax0(FR[c] * damp + gdx * (Hc - H[c + 1] - Wd[c + 1]));
                float t = fmax0(FT[c] * damp + gdx * (Hc - H[c - px] - Wd[c - px]));
                float b = fmax0(FB[c] * damp + gdx * (Hc - H[c + px] - Wd[c + px]));
                float sum = l + r + t + b;
                float K = sum > 1e-12f ? d * area / (sum * dt) : 0.f;
                K = K < 1.f ? K : 1.f;
                FL[c] = l * K; FR[c] = r * K; FT[c] = t * K; FB[c] = b * K;
            }
        }
    });

    double tp1 = nowSeconds();
    passMs_[0] += (tp1 - tp0) * 1000.0;
    // W23: depth and velocity from the fluxes, then infiltration, seepage and erosion/deposition.
    // Only own-cell water/velocity is touched, and neighbour h is read (h2 is written), so the
    // two steps share one pass.
    float* S = s.data();
    forTiles(listW2_, [&](int ti, int tj, int tile) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        float maxc = 0, maxd = 0, maxdd = 0, maxfo = 0;
        bool hasWater = false;
        // Open sea relaxes to sea level. Calm tiles (only ever simulated as the rim of the surf band)
        // soak up water standing above sea level five times as hard: they are the sponge that stops
        // a wave reaching the still sea beyond them, which is not simulated and would show the wave
        // as a step. They refill at the ordinary rate on the side facing the surf (so they feed a
        // wave no more than open sea does), rising to the hard rate at the edge that meets the still
        // sea, so the trough behind a wave slopes up to it without a step.
        const bool rim = !calm_.empty() && calm_[tile];
        const float seaRelax = std::min(1.f, 5.f * dt), seaHard = std::min(1.f, 25.f * dt);
        const float seaSoak = rim ? seaHard : seaRelax;
        const float seaPin = std::min(1.f, 120.f * dt);   // at the very edge: held at sea level
        auto still = [&](int a, int b) { return a >= 0 && b >= 0 && a < ntx && b < ntz && calm_[b * ntx + a] && !setW2_[b * ntx + a]; };
        const bool stL = rim && still(ti - 1, tj), stR = rim && still(ti + 1, tj), stT = rim && still(ti, tj - 1), stB = rim && still(ti, tj + 1);
        float seaUp[TS];
        for (int k = 0; k < TS; ++k) seaUp[k] = seaRelax;
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            int i = i0;
            if (stL || stR || stT || stB) {
                int lj = j - tj * TS;
                float pz = std::max(stT ? 1.f - lj / float(TS) : 0.f, stB ? (lj + 1) / float(TS) : 0.f);
                for (int k = 0; k < TS; ++k) {
                    float px2 = std::max(stL ? 1.f - k / float(TS) : 0.f, stR ? (k + 1) / float(TS) : 0.f);
                    float pin = std::max(px2, pz);
                    seaUp[k] = seaRelax + (seaPin - seaRelax) * pin * pin * pin;
                }
            }
            if (fast)
                for (; i + 4 <= i1; i += 4) {
                    int c = base + i;
                    V4 frl = vload(FR + c - 1), flr = vload(FL + c + 1), fbt = vload(FB + c - pxl), ftb = vload(FT + c + pxl);
                    V4 fl = vload(FL + c), fr = vload(FR + c), ft = vload(FT + c), fb = vload(FB + c);
                    V4 in = frl + flr + fbt + ftb;
                    V4 d0 = vload(Wd + c), sc0 = vload(S + c), h0 = vload(H + c);
                    M4 open = seaOn ? vmaskBytes(SEA + c) : vnone();
                    if (!vany((d0 > zero) | (in > zero) | (sc0 > zero) | open)) {
                        vstore(VX + c, zero); vstore(VZ + c, zero);
                        vstore(H2 + c, h0);
                        vstore(FO + c, zero);
                        continue;
                    }
                    V4 d = vmax(zero, d0 + (in - (fl + fr + ft + fb)) * vset(dt / area));
                    V4 davg = half * (d0 + d);
                    V4 wx = half * (frl - fl + fr - flr);
                    V4 wz = half * (fbt - ft + fb - ftb);
                    M4 moving = davg > vset(1e-5f);
                    V4 inv = vset(1.f / ddx) / vmax(davg, vset(1e-5f));
                    V4 u = vsel(moving, vmin(vmax(wx * inv, vset(-kMaxSpeed)), vset(kMaxSpeed)), zero);
                    V4 v = vsel(moving, vmin(vmax(wz * inv, vset(-kMaxSpeed)), vset(kMaxSpeed)), zero);
                    vstore(VX + c, u); vstore(VZ + c, v);
                    V4 hc = h0, mc0 = vload(M + c), sc = sc0, fo = vload(FO + c);
                    // Run-up needs fast water against a wall: rare, so those cells take the one-cell path.
                    if (vany((d > vset(0.001f)) & (vmax(vabs(u), vabs(v)) > vset(0.25f))) && tileSplash_[tile].size() < 64) {
                        float da[4], fa[4], ua[4], va[4];
                        vstore(da, d); vstore(fa, fo); vstore(ua, u); vstore(va, v);
                        for (int k = 0; k < 4; ++k) {
                            int ck = c + k;
                            if (!(da[k] > 0.001f) || tileSplash_[tile].size() >= 64) continue;
                            float surf = H[ck] + da[k] + 0.003f;
                            float best = 0, bx = 0, bz = 0;
                            if (ua[k] > best && H[ck + 1] > surf && H[ck + 1] < 5.f) { best = ua[k]; bx = 1; bz = 0; }
                            if (-ua[k] > best && H[ck - 1] > surf && H[ck - 1] < 5.f) { best = -ua[k]; bx = -1; bz = 0; }
                            if (va[k] > best && H[ck + pxl] > surf && H[ck + pxl] < 5.f) { best = va[k]; bx = 0; bz = 1; }
                            if (-va[k] > best && H[ck - pxl] > surf && H[ck - pxl] < 5.f) { best = -va[k]; bx = 0; bz = -1; }
                            if (best > 0.25f) {
                                float take = std::min(da[k] * 0.3f, 0.002f) * std::min(1.f, best);
                                da[k] -= take;
                                fa[k] += 0.5f;
                                tileSplash_[tile].push_back({(i + k + 0.5f) * ddx, H[ck] + da[k], (j + 0.5f) * ddx, bx, bz, best, take * area});
                            }
                        }
                        d = vload(da); fo = vload(fa);
                    }
                    // Open sea relaxes to sea level.
                    {
                        V4 rest = vmax(zero, vset(seaLevel) - hc);
                        d = vsel(open, d + (rest - d) * vsel(d > rest, vset(seaSoak), vload(seaUp + (i - i0))), d);
                    }
                    V4 mc = vsel(open, one, mc0);
                    M4 dead = (d <= zero) & (sc <= zero);      // nothing here: keep the sand as it is
                    V4 dirtc = vload(DIRT + c), snowc = vload(SNOW + c), rockc = vload(ROCK + c);
                    V4 absorb = vmax(zero, vmin(d, vset(kInfiltrate * dt) * (one - mc) * (one - vset(0.6f) * dirtc)));
                    d = d - absorb;
                    mc = vmin(one, mc + absorb * vset(1.f / kPoreDepth));
                    d = vsel(mc > vset(0.97f), vmax(zero, d - vset(kSeep * seepScale * dt) * (one - dirtc)), d);
                    d = vsel(vandnot(d < vset(0.002f), open), vmax(zero, d - vset(2e-5f * dt)), d);
                    V4 melt = vmin(vmax(zero, hc - rockc), vset(0.004f * dt) * snowc);
                    melt = vsel((snowc > vset(0.05f)) & (d > vset(1e-4f)), melt, zero);
                    hc = hc - melt;
                    d = d + melt * vset(0.35f);
                    V4 hl = vload(H + c - 1), hr = vload(H + c + 1), ht = vload(H + c - pxl), hb = vload(H + c + pxl);
                    const V4 wall = vset(5.f);
                    hl = vsel(hl > wall, hc, hl); hr = vsel(hr > wall, hc, hr);
                    ht = vsel(ht > wall, hc, ht); hb = vsel(hb > wall, hc, hb);
                    V4 gx = (hr - hl) * vset(0.5f / ddx), gz = (hb - ht) * vset(0.5f / ddx);
                    V4 g2 = gx * gx + gz * gz;
                    V4 sinA = vsqrt(g2 / (one + g2));
                    V4 speed = vsqrt(u * u + v * v);
                    V4 dq = d * vset(1.f / 0.008f);
                    V4 depthF = vmin(one, d * vset(1.f / 0.003f)) / (one + dq * dq);
                    V4 cap = vmin(vset(kCapacity) * speed * (sinA + vset(0.05f)) * depthF, half * d);
                    V4 kE = vset(kErode) / (one + vset(3.f) * cohesion4(mc)) * (one - vset(0.75f) * dirtc) *
                            vmax(zero, one - vset(2.f) * vload(GRASS + c));
                    M4 erode = cap > sc;
                    V4 aE = vmin((cap - sc) * vmin(one, kE * vset(dt)), vmax(zero, hc - rockc));
                    V4 aD = (sc - cap) * vset(std::min(1.f, kDeposit * dt));
                    hc = vsel(erode, hc - aE, hc + aD);
                    sc = vsel(erode, sc + aE, sc - aD);
                    M4 film = vandnot((d < vset(2e-4f)) & (speed < vset(0.06f)), open);
                    mc = vsel(film, vmin(one, mc + d * vset(1.f / kPoreDepth)), mc);
                    hc = vsel(film, hc + sc, hc);
                    sc = vsel(film, zero, sc);
                    d = vsel(film, zero, d);
                    M4 deepw = d > vset(8e-4f);
                    V4 froude = speed / vsqrt(vset(kG) * vmax(d, vset(8e-4f)));
                    V4 foA = (fo + vset(dt * 4.f) * sstep4(0.7f, 1.6f, froude) * sstep4(0.10f, 0.40f, speed)) * vset(1.f - dt * 0.45f);
                    fo = vmin(vsel(deepw, foA, fo * vset(1.f - dt * 2.f)), one);
                    hc = vmin(hc, vset(kMaxSand));
                    vstore(H2 + c, vsel(dead, h0, hc));
                    vstore(Wd + c, vsel(dead, zero, d));
                    vstore(M + c, vsel(dead, mc0, mc));
                    vstore(S + c, vsel(dead, sc0, sc));
                    vstore(FO + c, vsel(vandnot(d > zero, dead), fo, zero));
                    maxc = std::max(maxc, vhmax(vsel(dead, zero, vabs(hc - h0))));
                    maxd = std::max(maxd, vhmax(vsel(dead, zero, d)));
                    maxdd = std::max(maxdd, vhmax(vabs(vsel(dead, zero, d) - d0)));
                    maxfo = std::max(maxfo, vhmax(vsel(vandnot(d > zero, dead), fo, zero)));
                    hasWater |= vany(vandnot((d > vset(1e-6f)) | (sc > zero), dead));
                }
            for (; i < i1; ++i) {
                int c = base + i;
                float in = FR[c - 1] + FL[c + 1] + FB[c - px] + FT[c + px];
                float out = FL[c] + FR[c] + FT[c] + FB[c];
                float d0 = Wd[c];
                // Dry, nothing flowing in, nothing suspended: nothing to do (most cells of a beach tile).
                if (d0 <= 0 && in <= 0 && S[c] <= 0 && !(seaOn && SEA[c])) {
                    VX[c] = 0; VZ[c] = 0;
                    H2[c] = H[c];
                    FO[c] = 0;
                    continue;
                }
                float d = fmax0(d0 + dt * (in - out) / area);
                float davg = 0.5f * (d0 + d);
                float wx = 0.5f * (FR[c - 1] - FL[c] + FR[c] - FL[c + 1]);
                float wz = 0.5f * (FB[c - px] - FT[c] + FB[c] - FT[c + px]);
                float u = davg > 1e-5f ? clampf(wx / (ddx * davg), -kMaxSpeed, kMaxSpeed) : 0.f;
                float v = davg > 1e-5f ? clampf(wz / (ddx * davg), -kMaxSpeed, kMaxSpeed) : 0.f;
                VX[c] = u; VZ[c] = v;
                float hc = H[c], mc = M[c], sc = S[c], fo = FO[c];
                bool open = seaOn && SEA[c];
                // Run-up: fast water driven into a face that stands above its surface splashes up it.
                if (d > 0.001f && tileSplash_[tile].size() < 64) {
                    float surf = hc + d + 0.003f;
                    float best = 0, bx = 0, bz = 0;
                    if (u > best && H[c + 1] > surf && H[c + 1] < 5.f) { best = u; bx = 1; bz = 0; }
                    if (-u > best && H[c - 1] > surf && H[c - 1] < 5.f) { best = -u; bx = -1; bz = 0; }
                    if (v > best && H[c + px] > surf && H[c + px] < 5.f) { best = v; bx = 0; bz = 1; }
                    if (-v > best && H[c - px] > surf && H[c - px] < 5.f) { best = -v; bx = 0; bz = -1; }
                    if (best > 0.25f) {
                        float take = std::min(d * 0.3f, 0.002f) * std::min(1.f, best);
                        d -= take;
                        fo += 0.5f;
                        tileSplash_[tile].push_back({(i + 0.5f) * ddx, hc + d, (j + 0.5f) * ddx, bx, bz, best, take * area});
                    }
                }
                if (open) {
                    // Open sea: the water level relaxes back to sea level, which soaks up backwash.
                    float rest = fmax0(seaLevel - hc);
                    d += (rest - d) * (d > rest ? seaSoak : seaUp[i - i0]);
                    mc = 1.f;
                }
                if (d <= 0 && sc <= 0) { H2[c] = hc; Wd[c] = 0; FO[c] = 0; maxdd = std::max(maxdd, d0); continue; }
                const float dirtc = DIRT[c], snowc = SNOW[c];
                // Dirt soaks slowly and holds water (ponds stay); sand drains; snow melts into it.
                float absorb = fmax0(std::min(d, kInfiltrate * (1 - mc) * dt * (1.f - 0.6f * dirtc)));
                d -= absorb;
                mc = std::min(1.f, mc + absorb / kPoreDepth);
                if (mc > 0.97f) d = fmax0(d - kSeep * seepScale * dt * (1.f - dirtc));
                if (d < 0.002f && !open) d = fmax0(d - 2e-5f * dt);   // shallow puddles dry up in a minute or two
                if (snowc > 0.05f && d > 1e-4f) {
                    float melt = std::min(fmax0(hc - ROCK[c]), 0.004f * dt * snowc);
                    hc -= melt;
                    d += melt * 0.35f;
                }
                // Bed slope; walls count as flat so the edges don't get scoured.
                float hl = H[c - 1] > 5.f ? hc : H[c - 1];
                float hr = H[c + 1] > 5.f ? hc : H[c + 1];
                float ht = H[c - px] > 5.f ? hc : H[c - px];
                float hb = H[c + px] > 5.f ? hc : H[c + px];
                float gx = (hr - hl) * (0.5f / ddx), gz = (hb - ht) * (0.5f / ddx);
                float g2 = gx * gx + gz * gz;
                float sinA = std::sqrt(g2 / (1.f + g2));
                float speed = std::sqrt(u * u + v * v);
                // Bed shear falls off in deep water: waves and currents work the shallows and the
                // swash, not the floor of the open sea.
                float depthF = clampf(d / 0.003f, 0.f, 1.f) / (1.f + (d / 0.008f) * (d / 0.008f));
                float cap = std::min(kCapacity * speed * (sinA + 0.05f) * depthF, 0.5f * d);
                float kE = kErode / (1.f + 3.f * cohesion(mc)) * (1.f - 0.75f * dirtc) * fmax0(1.f - 2.f * GRASS[c]);
                if (cap > sc) {
                    float a = std::min((cap - sc) * std::min(1.f, kE * dt), fmax0(hc - ROCK[c]));
                    hc -= a; sc += a;
                } else {
                    float a = (sc - cap) * std::min(1.f, kDeposit * dt);
                    hc += a; sc -= a;
                }
                // A still film thinner than 0.2 mm just soaks in (still wetting the sand), so tiles a
                // wave has swept over drop out of the water set. Moving backwash keeps flowing (and keeps
                // its sand), or each wave would dump a berm at its run-up line.
                if (d < 2e-4f && speed < 0.06f && !open) {
                    mc = std::min(1.f, mc + d / kPoreDepth);
                    hc += sc; sc = 0; d = 0;
                }
                // Foam: supercritical (Froude > 1) shallow flow is breaking water - wave fronts,
                // swash, rapids. It drifts with the flow and fades over a couple of seconds.
                if (d > 8e-4f) {
                    float fr = speed / std::sqrt(kG * d);
                    fo += dt * 4.f * sstep(0.7f, 1.6f, fr) * sstep(0.10f, 0.40f, speed);
                    fo *= 1.f - dt * 0.45f;
                } else {
                    fo *= 1.f - dt * 2.f;
                }
                fo = fo < 1.f ? fo : 1.f;
                hc = std::min(hc, kMaxSand);
                H2[c] = hc; Wd[c] = d; M[c] = mc; S[c] = sc; FO[c] = d > 0 ? fo : 0.f;
                maxdd = std::max(maxdd, std::fabs(d - d0));
                maxfo = std::max(maxfo, FO[c]);
                float ch = std::fabs(hc - H[c]);
                maxc = ch > maxc ? ch : maxc;
                maxd = d > maxd ? d : maxd;
                hasWater |= (d > 1e-6f || sc > 0);
            }
        }
        if (maxc > tileChange_[tile]) tileChange_[tile] = maxc;
        if (hasWater) tileHasWater_[tile] = 1;
        tileMaxDepth_[tile] = std::max(tileMaxDepth_[tile], maxd);
        tileWaterDelta_[tile] = std::max(tileWaterDelta_[tile], maxdd);
        tileFoamMax_[tile] = std::max(tileFoamMax_[tile], maxfo);
    });

    double tp2 = nowSeconds();
    passMs_[1] += (tp2 - tp1) * 1000.0;
    // W4: wicking (reads neighbour water), sediment and foam advection, commit h.
    float* S2 = s2_.data();
    float* FO2 = foam2_.data();
    const float edgeHiA[4] = {0.f, 1e9f, 1e9f, 1e9f}, edgeLoA[4] = {-1e9f, -1e9f, -1e9f, 0.f};
    const V4 edgeHi = vload(edgeHiA), edgeLo = vload(edgeLoA);
    forTiles(listW2_, [&](int ti, int tj, int tile) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        float maxm = 0;
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            int i = i0;
            if (fast)
                for (; i + 4 <= i1; i += 4) {
                    int c = base + i;
                    V4 wl = vload(Wd + c - 1), wr = vload(Wd + c + 1), wt = vload(Wd + c - pxl), wb = vload(Wd + c + pxl);
                    V4 wc = vload(Wd + c), sc = vload(S + c);
                    V4 wsum = wl + wr + wt + wb;
                    if (!vany((wsum > zero) | (wc > zero) | (sc > zero))) {
                        vstore(S2 + c, zero); vstore(FO2 + c, zero);
                        vstore(H + c, vload(H2 + c));
                        continue;
                    }
                    V4 nwet = vmin(wsum * vset(1.f / 0.002f), one);
                    V4 mc = vload(M + c);
                    const V4 thin = vset(5e-4f);
                    auto flow4 = [&](V4 wn, int n) {
                        V4 x = vload(VX + n), z = vload(VZ + n);
                        return vsel(wn > thin, x * x + z * z, zero);
                    };
                    V4 sp = vsqrt(vmax(vmax(flow4(wl, c - 1), flow4(wr, c + 1)), vmax(flow4(wt, c - pxl), flow4(wb, c + pxl))));
                    V4 wash = sstep4(0.05f, 0.25f, sp);
                    V4 dm = vmax(zero, vset(dt * kWick) * (one + vset(3.f) * wash) * (vset(0.85f) + vset(0.15f) * wash - mc) * nwet);
                    vstore(M + c, mc + dm);
                    maxm = std::max(maxm, vhmax(dm));
                    // Back-trace. Within one cell (nearly always) it is a blend of the cell and its
                    // three upstream neighbours; faster water takes the general one-cell path.
                    V4 ax = vload(VX + c) * vset(dt / ddx), az = vload(VZ + c) * vset(dt / ddx);
                    if (vany((vabs(ax) > one) | (vabs(az) > one))) {
                        for (int k = 0; k < 4; ++k) {
                            int ck = c + k;
                            float fx = clampf(float(i + k) - VX[ck] * dt / ddx, 0.f, float(nx - 1));
                            float fz = clampf(float(j) - VZ[ck] * dt / ddx, 0.f, float(nz - 1));
                            int a0 = int(fx), b0 = int(fz);
                            int a1 = a0 + 1 < nx ? a0 + 1 : nx - 1, b1 = b0 + 1 < nz ? b0 + 1 : nz - 1;
                            float tx = fx - a0, tz = fz - b0;
                            float s00 = S[idx(a0, b0)], s10 = S[idx(a1, b0)], s01 = S[idx(a0, b1)], s11 = S[idx(a1, b1)];
                            S2[ck] = (s00 + (s10 - s00) * tx) * (1 - tz) + (s01 + (s11 - s01) * tx) * tz;
                            if (Wd[ck] > 0) {
                                float f00 = FO[idx(a0, b0)], f10 = FO[idx(a1, b0)], f01 = FO[idx(a0, b1)], f11 = FO[idx(a1, b1)];
                                FO2[ck] = (f00 + (f10 - f00) * tx) * (1 - tz) + (f01 + (f11 - f01) * tx) * tz;
                            } else {
                                FO2[ck] = 0;
                            }
                        }
                    } else {
                        // The trace stops at the edge of the grid.
                        if (i == 0) ax = vmin(ax, edgeHi);
                        if (i + 4 == nx) ax = vmax(ax, edgeLo);
                        if (j == 0) az = vmin(az, zero);
                        if (j == nz - 1) az = vmax(az, zero);
                        M4 px0 = ax > zero, pz0 = az > zero;
                        V4 tx = vabs(ax), tz = vabs(az);
                        auto trace = [&](const float* F, V4 own) {
                            V4 fx = vsel(px0, vload(F + c - 1), vload(F + c + 1));
                            V4 fz = vsel(pz0, vload(F + c - pxl), vload(F + c + pxl));
                            V4 fxz = vsel(pz0, vsel(px0, vload(F + c - pxl - 1), vload(F + c - pxl + 1)),
                                          vsel(px0, vload(F + c + pxl - 1), vload(F + c + pxl + 1)));
                            V4 r0 = own + (fx - own) * tx, r1 = fz + (fxz - fz) * tx;
                            return r0 + (r1 - r0) * tz;
                        };
                        vstore(S2 + c, trace(S, sc));
                        vstore(FO2 + c, vsel(wc > zero, trace(FO, vload(FO + c)), zero));
                    }
                    vstore(H + c, vload(H2 + c));
                }
            for (; i < i1; ++i) {
                int c = base + i;
                float wsum = Wd[c - 1] + Wd[c + 1] + Wd[c - px] + Wd[c + px];
                if (wsum <= 0 && Wd[c] <= 0 && S[c] <= 0) {
                    // Dry with dry neighbours: no wicking, nothing to carry.
                    S2[c] = 0; FO2[c] = 0;
                    H[c] = H2[c];
                    continue;
                }
                float nwet = wsum * (1.f / 0.002f);
                nwet = nwet < 1.f ? nwet : 1.f;
                float mc = M[c];
                // Capillary rise dampens banks next to still water but never liquefies them.
                // Water washing past (a wave, a stream) saturates the face, which undermines it.
                auto flow = [&](int n) { return Wd[n] > 5e-4f ? VX[n] * VX[n] + VZ[n] * VZ[n] : 0.f; };
                float sp = std::sqrt(std::max(std::max(flow(c - 1), flow(c + 1)), std::max(flow(c - px), flow(c + px))));
                float wash = sstep(0.05f, 0.25f, sp);
                float dm = fmax0(dt * kWick * (1.f + 3.f * wash) * (0.85f + 0.15f * wash - mc) * nwet);
                M[c] = mc + dm;
                maxm = dm > maxm ? dm : maxm;
                // Semi-Lagrangian back-trace in cell units.
                float fx = clampf(float(i) - VX[c] * dt / ddx, 0.f, float(nx - 1));
                float fz = clampf(float(j) - VZ[c] * dt / ddx, 0.f, float(nz - 1));
                int a0 = int(fx), b0 = int(fz);
                int a1 = a0 + 1 < nx ? a0 + 1 : nx - 1, b1 = b0 + 1 < nz ? b0 + 1 : nz - 1;
                float tx = fx - a0, tz = fz - b0;
                float s00 = S[idx(a0, b0)], s10 = S[idx(a1, b0)], s01 = S[idx(a0, b1)], s11 = S[idx(a1, b1)];
                S2[c] = (s00 + (s10 - s00) * tx) * (1 - tz) + (s01 + (s11 - s01) * tx) * tz;
                if (Wd[c] > 0) {
                    float f00 = FO[idx(a0, b0)], f10 = FO[idx(a1, b0)], f01 = FO[idx(a0, b1)], f11 = FO[idx(a1, b1)];
                    FO2[c] = (f00 + (f10 - f00) * tx) * (1 - tz) + (f01 + (f11 - f01) * tx) * tz;
                } else {
                    FO2[c] = 0;
                }
                H[c] = H2[c];
            }
        }
        tileMoistChange_[tile] += maxm;
    });
    passMs_[2] += (nowSeconds() - tp2) * 1000.0;
    s.swap(s2_);
    foam.swap(foam2_);
}

// Slow drying: drainage above field capacity and evaporation. Wakes tiles whose sand is drying
// through the cohesive range, since drying castles can crumble.
void SandSim::moistureTick(float stepDt) {
    // Each row of tiles is visited about every quarter of a second, with the time that has passed
    // for it. The rows take turns, a row or two a frame, so the cost never lands on one frame.
    if (rowClock_.size() != size_t(ntz)) { rowClock_.assign(ntz, 0.f); moistRow_ = 0; moistCarry_ = 0; }
    for (float& rc : rowClock_) rc += stepDt;
    moistCarry_ += ntz * stepDt / 0.25f;
    int rows = std::min(int(moistCarry_), ntz);
    moistCarry_ -= float(rows);
    if (rows <= 0) return;
    std::vector<int>& all = moistTiles_;
    all.clear();
    std::vector<float>& rowDt = moistRowDt_;
    rowDt.assign(ntz, 0.f);
    for (int r = 0; r < rows; ++r) {
        int tj = moistRow_;
        moistRow_ = (moistRow_ + 1) % ntz;
        rowDt[tj] = rowClock_[tj];
        rowClock_[tj] = 0;
        for (int ti = 0; ti < ntx; ++ti) all.push_back(tj * ntx + ti);
    }
    float* M = m.data();
    const float* Wd = w.data();
    float* G = grass.data();
    const float* D = dirt.data();
    const float* SN = snow.data();
    const bool day = daylight;
    const int tick = ++grassTick_;
    if (tileGrassAcc_.size() != size_t(ntx * ntz)) tileGrassAcc_.assign(ntx * ntz, 0.f);
    forTiles(all, [&](int ti, int tj, int tile) {
        int i0 = ti * TS, i1 = std::min(nx, i0 + TS);
        const float dt = rowDt[tj];
        float drop = 0, maxDm = 0, maxDg = 0;
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j) {
            int base = idx(0, j);
            for (int i = i0; i < i1; ++i) {
                int c = base + i;
                float mc = M[c];
                // Turf: sprouts grow into lawn, and watered lawn into tall grass, by day. It creeps
                // onto damp bare dirt beside it and dies back under standing water.
                if (D[c] > 0.5f) {
                    float g = G[c], g0 = g;
                    if (Wd[c] > 0.002f) g = fmax0(g - dt * 0.05f);
                    else if (g > 0) {
                        if (day && mc > 0.15f && g < 1.f) g = std::min(1.f, g + dt * (g < 0.5f ? 0.06f : 0.012f));
                    } else if (day && mc > 0.2f) {
                        float ng = std::max(std::max(G[c - 1], G[c + 1]), std::max(G[c - px], G[c + px]));
                        if (ng > 0.4f && hash2(i + tick * 131, j - tick * 71) < dt * 0.12f) g = 0.05f;
                    }
                    if (g != g0) { G[c] = g; maxDg = std::max(maxDg, std::fabs(g - g0)); }
                } else if (G[c] > 0) {
                    G[c] = fmax0(G[c] - dt * 0.2f);   // turf can't live on sand or snow
                    maxDg = 1.f;
                }
                if (mc <= 0 || Wd[c] > 2e-4f) continue;
                // Dirt holds its damp about three times as long as sand.
                float mn = mc - (kDrain * dt * fmax0(mc - 0.45f) + kEvaporate * dt) * (1.f - 0.65f * D[c]);
                mn = fmax0(mn);
                M[c] = mn;
                maxDm = std::max(maxDm, mc - mn);
                bool loose = h[c] > native_[c] + 0.002f;
                drop = std::max(drop, matRepose(mc, D[c], SN[c], G[c], loose) - matRepose(mn, D[c], SN[c], G[c], loose));
            }
        }
        tileGrassAcc_[tile] += maxDg;
        // Only re-check stability once the sand here has lost a meaningful amount of strength.
        tileTanDrop_[tile] += drop;
        bool wakeIt = tileTanDrop_[tile] > 0.25f;
        if (wakeIt) tileTanDrop_[tile] = 0;
        // Re-upload colour only once the change would be visible.
        tileMoistAcc_[tile] += maxDm;
        bool changed = tileMoistAcc_[tile] > 0.01f;
        if (changed) tileMoistAcc_[tile] = 0;
        bool grew = tileGrassAcc_[tile] > 0.02f;
        if (grew) tileGrassAcc_[tile] = 0;
        tileMoistWake_[tile] = uint8_t((wakeIt ? 1 : 0) | (changed ? 2 : 0) | (grew ? 4 : 0));
    });
    bool anyGrass = false;
    for (int t : all) {
        if (tileMoistWake_[t] & 1) wakeTile(t % ntx, t / ntx, 3);
        if (tileMoistWake_[t] & 6) bandDirty[t / ntx] = 1;
        if (tileMoistWake_[t] & 4) anyGrass = true;
    }
    if (anyGrass) ++grassVersion;
}

// Sun visibility (row sweep along the light) and ambient occlusion (box-blurred cavity),
// recomputed for dirty bands and their neighbours.
void SandSim::updateShade() {
    std::vector<int> bands;
    std::vector<uint8_t> need(ntz, 0);
    for (int b = 0; b < ntz; ++b)
        if (bandDirty[b])
            for (int d = -1; d <= 1; ++d)
                if (b + d >= 0 && b + d < ntz) need[b + d] = 1;
    for (int b = 0; b < ntz; ++b)
        if (need[b]) { bands.push_back(b); bandDirty[b] = 1; }
    if (bands.empty()) return;

    const int R = 6;
    pool_->parallelFor(int(bands.size()), 1, [&](int bb, int be) {
        // Scratch rows are kept per thread: allocating them every frame costs more than the blur.
        thread_local std::vector<float> tlRows, tlLine, tlCol;
        std::vector<float>& rowBlur = tlRows;
        std::vector<float>& line = tlLine;
        std::vector<float>& col = tlCol;
        rowBlur.resize(size_t(nx) * (TS + 2 * R));
        line.resize(size_t(nx) + 2 * R + 1);
        col.resize(nx);
        for (int k = bb; k < be; ++k) {
            int band = bands[k];
            int j0 = band * TS, j1 = std::min(nz, j0 + TS);
            // Horizontal box blur of the surface (walls count as wall-top height), as a sliding sum.
            for (int j = j0 - R; j < j1 + R; ++j) {
                float* out = &rowBlur[size_t(j - (j0 - R)) * nx];
                // line[k] is the surface at i = k - R.
                std::fill(line.begin(), line.end(), kWallTop);
                if (j >= 0 && j < nz) {
                    const float* hr = &h[idx(0, j)];
                    const float* wr = &w[idx(0, j)];
                    for (int i = 0; i < nx; ++i) line[i + R] = hr[i] + wr[i];
                }
                float acc = 0;
                for (int i = 0; i <= 2 * R; ++i) acc += line[i];
                for (int i = 0; i < nx; ++i) {
                    out[i] = acc * (1.f / (2 * R + 1));
                    acc += line[i + 2 * R + 1] - line[i];
                }
            }
            // Vertical blur: a running column sum, one row in and one row out per step.
            std::fill(col.begin(), col.end(), 0.f);
            for (int r = 0; r <= 2 * R; ++r) {
                const float* row = &rowBlur[size_t(r) * nx];
                for (int i = 0; i < nx; ++i) col[i] += row[i];
            }
            for (int j = j0; j < j1; ++j) {
                float horizon = kWallTop;  // left wall casts the first shadow
                const float drop = dx * kSunTan;
                uint8_t* sh = &shade[size_t(j) * nx * 2];
                const float* hr = &h[idx(0, j)];
                const float* wr = &w[idx(0, j)];
                for (int i = 0; i < nx; ++i) {
                    float Hc = hr[i] + wr[i];
                    horizon -= drop;
                    float vis = clampf(1.f - (horizon - Hc) / 0.004f, 0.f, 1.f);
                    horizon = horizon > Hc ? horizon : Hc;
                    float blur = col[i] * (1.f / (2 * R + 1));
                    float ao = clampf(1.f - fmax0(blur - Hc) * 45.f, 0.35f, 1.f);
                    sh[i * 2 + 0] = uint8_t(vis * 255.f + 0.5f);
                    sh[i * 2 + 1] = uint8_t(ao * 255.f + 0.5f);
                }
                if (j + 1 < j1) {
                    const float* add = &rowBlur[size_t(j - j0 + 2 * R + 1) * nx];
                    const float* sub = &rowBlur[size_t(j - j0) * nx];
                    for (int i = 0; i < nx; ++i) col[i] += add[i] - sub[i];
                }
            }
        }
    });
}

// ---------------------------------------------------------------------------------------------
// Interaction
// ---------------------------------------------------------------------------------------------
void SandSim::deposit(float x, float z, float volume, float moisture, float dirtFrac, float snowFrac) {
    int ci = int(std::floor(x / dx)), cj = int(std::floor(z / dx));
    static const float kw[3] = {1, 2, 1};
    float wsum = 0;
    for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
            int i = ci + di, j = cj + dj;
            if (i >= 0 && j >= 0 && i < nx && j < nz) wsum += kw[di + 1] * kw[dj + 1];
        }
    if (wsum <= 0) return;
    float scale = volume / (dx * dx) / wsum;
    for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
            int i = ci + di, j = cj + dj;
            if (i < 0 || j < 0 || i >= nx || j >= nz) continue;
            int c = idx(i, j);
            float dh = scale * kw[di + 1] * kw[dj + 1];
            float keep = fmax0(kTopLayer - dh);
            m[c] = (m[c] * keep + moisture * dh) / (keep + dh);
            mixTop(dirt[c], dirtFrac, dh, kMatLayer);
            mixTop(snow[c], snowFrac, dh, kMatLayer);
            if (grass[c] > 0) grass[c] = fmax0(grass[c] - dh / 0.003f);
            h[c] = std::min(h[c] + dh, kMaxSand);
        }
    wakeRect(ci - 1, cj - 1, ci + 1, cj + 1);
}

Ground SandSim::groundAt(int c) const {
    if (snow[c] > 0.5f) return G_Snow;
    if (grass[c] > 0.55f) return G_TallGrass;
    if (grass[c] > 0.25f) return G_Lawn;
    if (dirt[c] > 0.5f) return G_Soil;
    return m[c] > 0.35f ? G_WetSand : G_Sand;
}

SandSim::WorkResult SandSim::grade(vec3 a, vec3 b, float half, const ToolRule* rules, float dt, Carry& carry, float maxFill) {
    WorkResult res;
    const float cell = dx * dx;
    int i0 = std::max(0, int(std::floor((std::min(a.x, b.x) - half) / dx))), i1 = std::min(nx - 1, int(std::ceil((std::max(a.x, b.x) + half) / dx)));
    int j0 = std::max(0, int(std::floor((std::min(a.z, b.z) - half) / dx))), j1 = std::min(nz - 1, int(std::ceil((std::max(a.z, b.z) + half) / dx)));
    if (i0 > i1 || j0 > j1) return res;
    const float ex = b.x - a.x, ez = b.z - a.z, el2 = std::max(ex * ex + ez * ez, 1e-10f);
    bool turfed = false;
    // The height the edge has over a cell, or -1 if the cell is not under it.
    auto under = [&](int i, int j, float& y) {
        float px2 = (i + 0.5f) * dx - a.x, pz2 = (j + 0.5f) * dx - a.z;
        float t = clampf((px2 * ex + pz2 * ez) / el2, 0.f, 1.f);
        float ox = px2 - ex * t, oz = pz2 - ez * t;
        if (ox * ox + oz * oz > half * half) return false;
        y = a.y + (b.y - a.y) * t;
        return true;
    };
    // First what stands above the edge comes off...
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float y;
            if (!under(i, j, y)) continue;
            int c = idx(i, j);
            float floorY = std::max(y, rock[c]);
            if (h[c] <= floorY) continue;
            const ToolRule& r = rules[groundAt(c)];
            float d = std::min(h[c] - floorY, r.cut * dt);
            if (d > 0) {
                float v = d * cell, tot = carry.vol + v;
                carry.moist = (carry.moist * carry.vol + m[c] * v) / tot;
                carry.dirt = (carry.dirt * carry.vol + dirt[c] * v) / tot;
                carry.snow = (carry.snow * carry.vol + snow[c] * v) / tot;
                carry.vol = tot;
                h[c] -= d;
                res.cut += v;
                if (h[c] < native_[c]) { native_[c] = h[c]; dirt[c] = baseDirt_[c]; snow[c] = baseSnow_[c]; }
                if (grass[c] > 0) {
                    if (r.turf >= 1.f) { grass[c] = 0; turfed = true; }
                    else if (r.turf > 0 && grass[c] > 0.55f) { grass[c] = 0.5f; turfed = true; }
                }
            }
            res.blocked = std::max(res.blocked, h[c] - floorY);
        }
    // ...then hollows under it are made up from what is being carried.
    if (carry.vol > 0)
        for (int j = j0; j <= j1 && carry.vol > 0; ++j)
            for (int i = i0; i <= i1 && carry.vol > 0; ++i) {
                float y;
                if (!under(i, j, y)) continue;
                int c = idx(i, j);
                float gap = y - h[c];
                if (gap <= 1e-5f || gap > maxFill) continue;
                float f = std::min(gap * rules[groundAt(c)].level, carry.vol / cell);
                float keep = fmax0(kTopLayer - f);
                m[c] = (m[c] * keep + carry.moist * f) / (keep + f);
                mixTop(dirt[c], carry.dirt, f, kMatLayer);
                mixTop(snow[c], carry.snow, f, kMatLayer);
                if (grass[c] > 0) { grass[c] = fmax0(grass[c] - f / 0.003f); turfed = true; }
                h[c] = std::min(h[c] + f, kMaxSand);
                carry.vol -= f * cell;
                res.filled += f * cell;
            }
    if (res.cut > 0 || res.filled > 0) wakeRect(i0 - 1, j0 - 1, i1 + 1, j1 + 1);
    if (turfed) ++grassVersion;
    return res;
}

SandSim::WorkResult SandSim::comb(vec3 at, vec2 axis, float halfLen, float half, float tineLen, float spacing, const ToolRule* rules, float dt) {
    WorkResult res;
    const float cell = dx * dx;
    float reach = halfLen + half;
    int i0 = std::max(1, int(std::floor((at.x - reach) / dx))), i1 = std::min(nx - 2, int(std::ceil((at.x + reach) / dx)));
    int j0 = std::max(1, int(std::floor((at.z - reach) / dx))), j1 = std::min(nz - 2, int(std::ceil((at.z + reach) / dx)));
    if (i0 > i1 || j0 > j1) return res;
    const float barY = at.y + tineLen;
    // The cells the tines are in, and their mean height: the level the rake works toward.
    combCells_.clear();
    double sum = 0;
    int flat = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float rx = (i + 0.5f) * dx - at.x, rz = (j + 0.5f) * dx - at.z;
            float u = rx * axis.x + rz * axis.y, v = -rx * axis.y + rz * axis.x;
            if (std::fabs(u) > halfLen || std::fabs(v) > half) continue;
            int c = idx(i, j);
            res.blocked = std::max(res.blocked, h[c] - barY);   // the head sits on whatever is this high
            if (at.y >= h[c]) continue;                          // tines not in the ground here
            const ToolRule& r = rules[groundAt(c)];
            if (r.level <= 0 && r.groove <= 0) continue;         // lawn: it slides over
            // Where this cell lies between two tines: 0 on a tine's line, 1 midway.
            float k = u / spacing;
            combCells_.push_back({c, std::fabs(k - std::round(k)) * 2.f, k});
            sum += h[c];
            ++flat;
        }
    if (flat < 3) return res;
    // The level the rake works toward follows the lie of the land: it is the mean height around
    // each tine (one whole ridge and furrow, so the lines themselves do not shift it), joined up
    // from tine to tine. A slope stays a slope; only the bumps go.
    const int kBins = 24, mid0 = kBins / 2;
    float binSum[kBins] = {}, binMean[kBins];
    int binN[kBins] = {};
    for (const CombCell& cc : combCells_) {
        int bi = int(std::lround(cc.k)) + mid0;
        if (bi < 0 || bi >= kBins) continue;
        binSum[bi] += h[cc.c];
        ++binN[bi];
    }
    const float whole = float(sum / flat);
    for (int b = 0; b < kBins; ++b) binMean[b] = binN[b] >= 2 ? binSum[b] / binN[b] : whole;
    auto levelAt = [&](float k) {
        float f = k + mid0;
        int b0 = std::min(std::max(int(std::floor(f)), 0), kBins - 2);
        float t = clampf(f - b0, 0.f, 1.f);
        return binMean[b0] + (binMean[b0 + 1] - binMean[b0]) * t;
    };
    // The shape a rake leaves is a row of small ridges with a furrow on each tine's line: a
    // triangle wave about the level, no steeper than loose sand will stand. Every cell under the
    // head is moved toward that shape. The wave has as much above the level as below it, and
    // what little the cells' different speeds leave over is shared back out, so no sand is made
    // or lost; going over the same ground again changes nothing.
    double net = 0;
    for (const CombCell& cc : combCells_) {
        int c = cc.c;
        const ToolRule& r = rules[groundAt(c)];
        float want = levelAt(cc.k) + r.groove * (cc.mid - 0.5f) - h[c];
        float d = clampf(want * std::min(1.f, r.level * dt * 12.f), -r.cut * dt, r.cut * dt);
        if (h[c] + d < rock[c]) d = rock[c] - h[c];
        h[c] += d;
        net += d;
        res.cut += std::fabs(d) * cell;
    }
    float back = float(-net / flat);
    for (const CombCell& cc : combCells_) {
        int c = cc.c;
        h[c] = std::max(std::min(h[c] + back, kMaxSand), rock[c]);
        if (h[c] < native_[c]) { native_[c] = h[c]; dirt[c] = baseDirt_[c]; snow[c] = baseSnow_[c]; }
    }
    if (res.cut > 0) wakeRect(i0 - 1, j0 - 1, i1 + 1, j1 + 1);
    return res;
}

SandSim::WorkResult SandSim::till(vec3 a, vec3 b, float half, const ToolRule* rules, float dt) {
    WorkResult res;
    const float cell = dx * dx;
    const vec3 mid = (a + b) * 0.5f;
    float ex = b.x - a.x, ez = b.z - a.z;
    const float L = 0.5f * std::sqrt(ex * ex + ez * ez);
    if (L < 1e-4f) return res;
    ex /= 2 * L; ez /= 2 * L;
    const float reach = L + half;
    int i0 = std::max(1, int(std::floor((mid.x - reach) / dx))), i1 = std::min(nx - 2, int(std::ceil((mid.x + reach) / dx)));
    int j0 = std::max(1, int(std::floor((mid.z - reach) / dx))), j1 = std::min(nz - 2, int(std::ceil((mid.z + reach) / dx)));
    if (i0 > i1 || j0 > j1) return res;
    // The cells under the blade, and the lie of the land there.
    combCells_.clear();
    double sum = 0;
    float deepest = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float rx = (i + 0.5f) * dx - mid.x, rz = (j + 0.5f) * dx - mid.z;
            float u = rx * ex + rz * ez, v = -rx * ez + rz * ex;
            if (std::fabs(u) > L || std::fabs(v) > half) continue;
            int c = idx(i, j);
            float edgeY = mid.y + (b.y - a.y) * (u / (2 * L));
            if (edgeY >= h[c]) continue;                         // the edge is not in the ground here
            combCells_.push_back({c, std::fabs(u) / L, edgeY});  // mid: 0 under the middle of the blade, 1 at its ends
            sum += h[c];
            deepest = std::max(deepest, h[c] - edgeY);
        }
    const int n = int(combCells_.size());
    if (n < 3) return res;
    const float level = float(sum / n);
    // As deep as the blade is pushed in, and no deeper than this ground lets a hoe go.
    bool turfed = false;
    double net = 0;
    for (const CombCell& cc : combCells_) {
        int c = cc.c;
        const ToolRule& r = rules[groundAt(c)];
        float depth = std::min(deepest, r.groove);
        float want = level + depth * (cc.mid - 0.5f) - h[c];
        float d = clampf(want, -r.cut * dt, r.cut * dt);
        if (h[c] + d < rock[c]) d = rock[c] - h[c];
        h[c] += d;
        net += d;
        res.cut += std::fabs(d) * cell;
        // Any grass at all comes out, down to the last of it (thin grass counts as soil to the other rules).
        const float turfRule = grass[c] > 0 ? std::max(r.turf, rules[G_Lawn].turf) : 0.f;
        if (turfRule > 0) {
            float g = turfRule >= 1.f ? fmax0(grass[c] - dt * 22.f) : std::min(grass[c], 0.5f);
            if (g != grass[c]) { grass[c] = g; turfed = true; bandDirty[std::max(0, c / px - 1) / TS] = 1; }
        }
        res.blocked = std::max(res.blocked, (h[c] - cc.k) - r.groove);   // pushed in deeper than it can cut
    }
    const float back = float(-net / n);
    for (const CombCell& cc : combCells_) {
        int c = cc.c;
        h[c] = std::max(std::min(h[c] + back, kMaxSand), rock[c]);
        if (h[c] < native_[c]) { native_[c] = h[c]; dirt[c] = baseDirt_[c]; snow[c] = baseSnow_[c]; }
        // Worked ground is loose ground: the top of it will crumble, dig easily and take a seed well.
        native_[c] = std::max(rock[c], std::min(native_[c], h[c] - 0.005f));
    }
    if (res.cut > 0) wakeRect(i0 - 1, j0 - 1, i1 + 1, j1 + 1);
    if (turfed) ++grassVersion;
    return res;
}

int SandSim::trimGrass(float x, float z, float r, float y) {
    int i0 = std::max(0, int(std::floor((x - r) / dx))), i1 = std::min(nx - 1, int(std::ceil((x + r) / dx)));
    int j0 = std::max(0, int(std::floor((z - r) / dx))), j1 = std::min(nz - 1, int(std::ceil((z + r) / dx)));
    int cut = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float ddx = (i + 0.5f) * dx - x, ddz = (j + 0.5f) * dx - z;
            if (ddx * ddx + ddz * ddz > r * r) continue;
            int c = idx(i, j);
            if (grass[c] > 0.55f && y < h[c] + 0.035f) { grass[c] = 0.5f; ++cut; bandDirty[j / TS] = 1; }
        }
    if (cut) ++grassVersion;
    return cut;
}

void SandSim::stir(float x, float z, float r, float vx, float vz, float dt) {
    int i0 = std::max(0, int(std::floor((x - r) / dx))), i1 = std::min(nx - 1, int(std::ceil((x + r) / dx)));
    int j0 = std::max(0, int(std::floor((z - r) / dx))), j1 = std::min(nz - 1, int(std::ceil((z + r) / dx)));
    if (i0 > i1 || j0 > j1) return;
    const float blend = std::min(1.f, 6.f * dt);
    bool any = false;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float ddx = (i + 0.5f) * dx - x, ddz = (j + 0.5f) * dx - z;
            if (ddx * ddx + ddz * ddz > r * r) continue;
            int c = idx(i, j);
            float d = w[c];
            if (d < 5e-4f) continue;
            // The flux a column of this depth has when it moves with the hand; water is only sped up, never braked.
            float fx = clampf(vx, -0.6f, 0.6f) * d * dx, fz = clampf(vz, -0.6f, 0.6f) * d * dx;
            if (fx > fr_[c]) fr_[c] += (fx - fr_[c]) * blend;
            if (-fx > fl_[c]) fl_[c] += (-fx - fl_[c]) * blend;
            if (fz > fb_[c]) fb_[c] += (fz - fb_[c]) * blend;
            if (-fz > ft_[c]) ft_[c] += (-fz - ft_[c]) * blend;
            foam[c] = std::min(1.f, foam[c] + 0.6f * dt * std::min(1.f, (vx * vx + vz * vz) * 8.f));
            waterTile_[(j / TS) * ntx + i / TS] = 1;
            any = true;
        }
    if (any) for (int tj = j0 / TS; tj <= j1 / TS && tj < ntz; ++tj) bandDirty[tj] = 1;
}

void SandSim::addWater(float x, float z, float volume, float vxi, float vzi, float impactSpeed) {
    int ci = int(std::floor(x / dx)), cj = int(std::floor(z / dx));
    if (ci < 0 || cj < 0 || ci >= nx || cj >= nz) return;
    static const float kw[3] = {1, 2, 1};
    float scale = volume / (dx * dx) / 16.f;
    float lost = 0;
    for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
            int i = ci + di, j = cj + dj;
            float add = scale * kw[di + 1] * kw[dj + 1];
            if (i < 0 || j < 0 || i >= nx || j >= nz) { lost += add; continue; }
            w[idx(i, j)] += add;
        }
    int c = idx(ci, cj);
    w[c] += lost;
    // Momentum of the jet pushes the water along.
    float k = kImpulse * volume / dx;
    fr_[c] += fmax0(vxi) * k; fl_[c] += fmax0(-vxi) * k;
    fb_[c] += fmax0(vzi) * k; ft_[c] += fmax0(-vzi) * k;
    // Impact dislodges sand into suspension; deep water cushions it.
    float cushion = std::exp(-w[c] / 0.006f);
    float dislodge = kSplash * volume * impactSpeed * impactSpeed * cushion;
    dislodge = std::min(dislodge, fmax0(h[c] - rock[c]) * 0.5f);
    h[c] -= dislodge;
    s[c] += dislodge;
    foam[c] = std::min(1.f, foam[c] + volume * impactSpeed * 2.0e4f);
    int t = (cj / TS) * ntx + (ci / TS);
    waterTile_[t] = 1;
    wakeRect(ci - 1, cj - 1, ci + 1, cj + 1);
}

CarveResult SandSim::carve(const float* zb, int i0, int j0, int cw, int ch, float collectFrac, float collectCap,
                           vec2 pushDir, const float* roof) {
    CarveResult res;
    const float INF = std::numeric_limits<float>::infinity();
    const float cell = dx * dx;
    float moistSum = 0, dirtSum = 0, snowSum = 0, cx = 0, cz = 0, fx = 0, fz = 0, fn = 0;
    // Distance (in cells) from where earth was cut: 0 there, found for the rest below.
    carveDist_.assign(size_t(cw) * ch, 1e9f);
    float* dist = carveDist_.data();
    for (int jj = 0; jj < ch; ++jj)
        for (int ii = 0; ii < cw; ++ii) {
            float z = zb[jj * cw + ii];
            if (z == INF) continue;
            int i = i0 + ii, j = j0 + jj;
            if (i < 0 || j < 0 || i >= nx || j >= nz) continue;
            fx += ii; fz += jj; fn += 1;
            int c = idx(i, j);
            float hb = z > rock[c] ? z : rock[c];
            if (h[c] > hb) {
                float want = h[c] - hb;
                float d = allowedCut(c, want);
                res.resisted += (want - d) * cell;
                if (d <= 0) continue;
                hb = h[c] - d;
                h[c] = hb;
                res.displaced += d * cell;
                moistSum += d * cell * m[c];
                dirtSum += d * cell * dirt[c];
                snowSum += d * cell * snow[c];
                dist[jj * cw + ii] = 0;
                if (grass[c] > 0) grass[c] = fmax0(grass[c] - d / 0.004f);
                // Dug below the native ground: what's exposed is whatever the ground is made of.
                if (hb < native_[c]) { native_[c] = hb; dirt[c] = baseDirt_[c]; snow[c] = baseSnow_[c]; }
            }
            float left = std::max(h[c], rock[c]) - z;
            if (left > res.blocked) res.blocked = left;
        }
    if (res.displaced <= 0) return res;
    float avgMoist = moistSum / res.displaced;
    float avgDirt = dirtSum / res.displaced, avgSnow = snowSum / res.displaced;
    res.collected = std::min(res.displaced * collectFrac, std::max(collectCap, 0.f));
    res.collectedMoist = avgMoist;
    res.collectedDirt = avgDirt;
    res.collectedSnow = avgSnow;
    float rest = res.displaced - res.collected;
    cx = fx / fn; cz = fz / fn;   // the middle of the solid's outline: "ahead" is judged from here

    float pl = std::sqrt(pushDir.x * pushDir.x + pushDir.y * pushDir.y);
    vec2 pn = pl > 1e-4f ? vec2{pushDir.x / pl, pushDir.y / pl} : vec2{0, 0};
    // 0 = pressing straight down (or a hand's tremble), 1 = a stroke.
    float pushK = sstep(0.03f, 0.15f, pl);

    // Chamfer distance (in cells) from the cut, through and round the solid. The band is seven cells (17.5 mm), so
    // that with the cell it starts in nothing is put down more than 2 cm out.
    const int kBand = 7;
    const float d1 = 1.f, d2 = 1.4142f;
    for (int jj = 0; jj < ch; ++jj)
        for (int ii = 0; ii < cw; ++ii) {
            float& d = dist[jj * cw + ii];
            if (ii > 0) d = std::min(d, dist[jj * cw + ii - 1] + d1);
            if (jj > 0) {
                d = std::min(d, dist[(jj - 1) * cw + ii] + d1);
                if (ii > 0) d = std::min(d, dist[(jj - 1) * cw + ii - 1] + d2);
                if (ii < cw - 1) d = std::min(d, dist[(jj - 1) * cw + ii + 1] + d2);
            }
        }
    for (int jj = ch - 1; jj >= 0; --jj)
        for (int ii = cw - 1; ii >= 0; --ii) {
            float& d = dist[jj * cw + ii];
            if (ii < cw - 1) d = std::min(d, dist[jj * cw + ii + 1] + d1);
            if (jj < ch - 1) {
                d = std::min(d, dist[(jj + 1) * cw + ii] + d1);
                if (ii < cw - 1) d = std::min(d, dist[(jj + 1) * cw + ii + 1] + d2);
                if (ii > 0) d = std::min(d, dist[(jj + 1) * cw + ii - 1] + d2);
            }
        }
    // Open ground: on the plot and not under any part of the solid. Cells that cannot take earth get a distance
    // past any band, so the loops below skip them with one compare.
    float dmin = 1e9f;
    for (int jj = 0; jj < ch; ++jj)
        for (int ii = 0; ii < cw; ++ii) {
            const int k = jj * cw + ii, i = i0 + ii, j = j0 + jj;
            const bool open = i >= 0 && j >= 0 && i < nx && j < nz && zb[k] == INF && (!roof || roof[k] == INF);
            if (!open) dist[k] = 2e9f;
            else if (dist[k] < dmin) dmin = dist[k];
        }
    // The band: just under two centimetres from the nearest open ground, heaviest where it is nearest. Moving, most of the weight
    // goes ahead of the solid, some down its flanks and very little behind it.
    auto weight = [&](int ii, int jj, float k) -> float {
        float d = dist[jj * cw + ii];
        if (d > dmin + kBand) return 0.f;
        float ddx = ii - cx, ddz = jj - cz;
        float dl = std::sqrt(ddx * ddx + ddz * ddz) + 1e-3f;
        float ahead = (ddx * pn.x + ddz * pn.y) / dl;               // -1 behind .. 1 in front
        float dirW = lerpf(1.f, 0.2f + 1.8f * sstep(-0.3f, 0.7f, ahead), k);
        float falloff = 1.f - (d - dmin) / (kBand + 1.f);
        return falloff * dirW;
    };
    float wsum = 0;
    if (dmin < 1e8f) {
        for (int pass = 0; pass < 2 && wsum <= 0; ++pass) {
            if (pass == 1) pushK = 0;   // nowhere ahead (against a wall, say): it goes round
            for (int jj = 0; jj < ch; ++jj)
                for (int ii = 0; ii < cw; ++ii) wsum += weight(ii, jj, pushK);
        }
    }
    if (wsum <= 0) {
        // Nowhere to push (jammed against a wall): give the sand back.
        res.collected = 0;
        if (fn > 0)
            for (int jj = 0; jj < ch; ++jj)
                for (int ii = 0; ii < cw; ++ii) {
                    if (zb[jj * cw + ii] == INF) continue;
                    int i = i0 + ii, j = j0 + jj;
                    if (i < 0 || j < 0 || i >= nx || j >= nz) continue;
                    h[idx(i, j)] += res.displaced / (fn * cell);
                }
    } else if (rest > 0) {
        float scale = rest / wsum / cell;
        for (int jj = 0; jj < ch; ++jj)
            for (int ii = 0; ii < cw; ++ii) {
                float wgt = weight(ii, jj, pushK);
                if (wgt <= 0) continue;
                int c = idx(i0 + ii, j0 + jj);
                float dh = scale * wgt;
                float keep = fmax0(kTopLayer - dh);
                m[c] = (m[c] * keep + avgMoist * dh) / (keep + dh);
                mixTop(dirt[c], avgDirt, dh, kMatLayer);
                mixTop(snow[c], avgSnow, dh, kMatLayer);
                if (grass[c] > 0) grass[c] = fmax0(grass[c] - dh / 0.003f);
                h[c] = std::min(h[c] + dh, kMaxSand);
            }
    }
    wakeRect(i0 - 1, j0 - 1, i0 + cw, j0 + ch);
    ++grassVersion;
    return res;
}

float SandSim::stampTower(float x, float z, float rB, float rT, float maxH, float volume, float moisture,
                          float dirtFrac, float snowFrac) {
    if (volume <= 0) return 0;
    int i0 = std::max(0, int((x - rB) / dx) - 1), i1 = std::min(nx - 1, int((x + rB) / dx) + 1);
    int j0 = std::max(0, int((z - rB) / dx) - 1), j1 = std::min(nz - 1, int((z + rB) / dx) + 1);
    // Ground under the rim (the mould is pressed down to it).
    double g = 0;
    int n = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float cx = (i + 0.5f) * dx - x, cz = (j + 0.5f) * dx - z;
            if (cx * cx + cz * cz > rB * rB) continue;
            g += h[idx(i, j)];
            ++n;
        }
    if (!n) return 0;
    float ground = float(g / n);
    // The tower's shape for a height H (a frustum with battlements round the top), as the height it gives each cell.
    const float area = kPi * (rB * rB + rB * rT + rT * rT) / 3.f;
    auto shapeAt = [&](float H, float cx, float cz, float& y) {
        const float d = std::sqrt(cx * cx + cz * cz);
        if (d > rB) return false;
        const float top = ground + H, cren = std::min(0.008f, H * 0.2f);
        if (d <= rT) {
            // Battlements around the top: eight merlons with gaps between them.
            const bool ring = d > rT - 0.007f;
            y = top - cren + ((ring && std::cos(std::atan2(cz, cx) * 8.f) > -0.2f) ? cren : 0.f) - (ring ? 0.f : cren * 0.5f);
        } else {
            y = top - (d - rT) / (rB - rT) * H;
        }
        y = std::min(y, kMaxSand);
        return true;
    };
    auto volumeOf = [&](float H) {
        double v = 0;
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                float y;
                if (shapeAt(H, (i + 0.5f) * dx - x, (j + 0.5f) * dx - z, y) && y > h[idx(i, j)]) v += double(y - h[idx(i, j)]) * dx * dx;
            }
        return v;
    };
    // The height that takes the sand there is: a part-filled mould makes a shorter tower, a full one a tower as tall
    // as the mould. (The battlements' gaps and the cells' size mean the plain frustum's height is only a first guess.)
    float H = std::min(maxH, volume / area);
    for (int it = 0; it < 4; ++it) {
        const double v = volumeOf(H);
        if (v <= 0 || std::fabs(v - volume) < 0.01 * volume) break;
        const float next = std::min(maxH, H * float(volume / v));
        if (std::fabs(next - H) < 1e-5f) break;
        H = next;
    }
    double used = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float y;
            if (!shapeAt(H, (i + 0.5f) * dx - x, (j + 0.5f) * dx - z, y)) continue;
            int c = idx(i, j);
            if (y > h[c]) {
                float dh = y - h[c];
                used += dh * dx * dx;
                h[c] += dh;
                // Pressed in a mould, snow packs hard enough to stand, and soaked sand has the water squeezed out of it.
                m[c] = snowFrac > 0.5f ? std::max(moisture, 0.5f) : std::min(moisture, 0.62f);
                dirt[c] = dirtFrac;
                snow[c] = snowFrac;
                grass[c] = 0;
            }
        }
    wakeRect(i0, j0, i1, j1);
    return float(used);
}

float SandSim::rake(const vec3* tips, int n, vec2 across) {
    double moved = 0;
    int minI = nx, minJ = nz, maxI = -1, maxJ = -1;
    // Dragged through tall grass, the rake mows it down to lawn along the whole head.
    if (n >= 2) {
        vec3 a = tips[0], b = tips[n - 1];
        int steps = int(std::sqrt((b.x - a.x) * (b.x - a.x) + (b.z - a.z) * (b.z - a.z)) / (dx * 0.7f)) + 1;
        bool mowed = false;
        for (int k = 0; k <= steps; ++k) {
            float t = float(k) / steps;
            float x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t, y = a.y + (b.y - a.y) * t;
            int ci = int(x / dx), cj = int(z / dx);
            if (ci < 0 || cj < 0 || ci >= nx || cj >= nz) continue;
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    int i = ci + di, j = cj + dj;
                    if (i < 0 || j < 0 || i >= nx || j >= nz) continue;
                    int c = idx(i, j);
                    if (grass[c] > 0.55f && y < h[c] + 0.012f) { grass[c] = 0.5f; mowed = true; bandDirty[j / TS] = 1; }
                }
        }
        if (mowed) ++grassVersion;
    }
    for (int k = 0; k < n; ++k) {
        const vec3& t = tips[k];
        int ci = int(t.x / dx), cj = int(t.z / dx);
        if (ci < 1 || cj < 1 || ci >= nx - 1 || cj >= nz - 1) continue;
        int c = idx(ci, cj);
        float floorY = std::max(t.y, rock[c]);
        if (h[c] <= floorY || grass[c] > 0.3f) continue;   // tines slide over turf
        float cut = allowedCut(c, h[c] - floorY);
        if (cut <= 0) continue;
        floorY = h[c] - cut;
        h[c] = floorY;
        if (floorY < native_[c]) native_[c] = floorY;
        moved += cut * dx * dx;
        // Heap it beside the groove, half on each side.
        for (int s = -1; s <= 1; s += 2) {
            int si = int(std::floor((t.x + across.x * s * dx * 1.2f) / dx));
            int sj = int(std::floor((t.z + across.y * s * dx * 1.2f) / dx));
            if (si < 0 || sj < 0 || si >= nx || sj >= nz) { h[c] += cut * 0.5f; continue; }
            int d = idx(si, sj);
            if (d == c) { h[c] += cut * 0.5f; continue; }
            h[d] = std::min(h[d] + cut * 0.5f, kMaxSand);
        }
        minI = std::min(minI, ci - 2); maxI = std::max(maxI, ci + 2);
        minJ = std::min(minJ, cj - 2); maxJ = std::max(maxJ, cj + 2);
    }
    if (maxI >= 0) wakeRect(minI, minJ, maxI, maxJ);
    return float(moved);
}

std::string SandSim::debugTileMap() const {
    std::string out;
    std::vector<uint8_t> seaT(ntx * ntz, 0);
    for (int t : seaTiles_) seaT[t] = 1;
    for (int tj = 0; tj < ntz; ++tj) {
        for (int ti = 0; ti < ntx; ++ti) {
            int t = tj * ntx + ti;
            char ch = '.';
            if (!calm_.empty() && calm_[t]) ch = 'c';
            if (prevWater2_[t]) ch = '+';
            if (waterTile_[t]) ch = 'w';
            if (seaT[t]) ch = 's';
            if (wake_[t] && ch != '.' && ch != 'c') ch = char(ch == '+' ? '*' : ch - 32);
            else if (wake_[t]) ch = 'A';
            out += ch;
        }
        out += '\n';
    }
    return out;
}

std::string SandSim::debugAwake() const {
    std::string out;
    int shown = 0;
    for (int t = 0; t < ntx * ntz && shown < 8; ++t) {
        if (!wake_[t] || tileChange_[t] < 1e-5f) continue;
        int ti = t % ntx, tj = t / ntx;
        float mavg = 0, wmax = 0;
        for (int j = tj * TS; j < std::min(nz, tj * TS + TS); ++j)
            for (int i = ti * TS; i < std::min(nx, ti * TS + TS); ++i) {
                mavg += m[idx(i, j)];
                wmax = std::max(wmax, w[idx(i, j)]);
            }
        mavg /= TS * TS;
        char buf[128];
        std::snprintf(buf, sizeof(buf), "[%d,%d chg %.1e m %.2f w %.1e] ", ti, tj, tileChange_[t], mavg, wmax);
        out += buf;
        ++shown;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Tide mode
// ---------------------------------------------------------------------------------------------
float SandSim::sandAboveBeach(float x, float z, float r) const {
    int i0 = std::max(0, int((x - r) / dx)), i1 = std::min(nx - 1, int((x + r) / dx));
    int j0 = std::max(0, int((z - r) / dx)), j1 = std::min(nz - 1, int((z + r) / dx));
    double v = 0;
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float cx = (i + 0.5f) * dx - x, cz = (j + 0.5f) * dx - z;
            if (cx * cx + cz * cz > r * r) continue;
            int c = idx(i, j);
            v += std::max(0.f, h[c] - base_[c]);
        }
    return float(v * dx * dx);
}

void SandSim::addWave(float volume, float speed, float phase) {
    const int rows = 16;
    if (waveRow0_.empty()) return;
    std::vector<float> wgt(nx);
    float sum = 0;
    for (int i = 0; i < nx; ++i) {
        float x = float(i);
        wgt[i] = std::max(0.2f, 1.f + 0.35f * std::sin(x * 0.045f + phase) + 0.15f * std::sin(x * 0.17f + 2.3f * phase));
        sum += wgt[i];
    }
    float perCol = volume / (dx * dx) / sum / rows;
    for (int i = 0; i < nx; ++i)
        for (int j = waveRow0_[i]; waveRow0_[i] >= 0 && j < std::min(nz, waveRow0_[i] + rows); ++j) {
            int c = idx(i, j);
            if (!seaMask[c]) continue;
            waterTile_[(j / TS) * ntx + i / TS] = 1;
            float dd = perCol * wgt[i];
            w[c] += dd;
            // Momentum toward the beach (+z).
            fb_[c] += dd * dx * speed * 160.f;
        }
    for (int b = 0; b < ntz; ++b) bandDirty[b] = 1;
}

std::string SandSim::debugRing(float x, float z, float r0, float r1) const {
    float wmax = 0, vmax = 0, msum = 0, hmax = 0;
    int n = 0;
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            float cx = (i + 0.5f) * dx - x, cz = (j + 0.5f) * dx - z;
            float r = std::sqrt(cx * cx + cz * cz);
            if (r < r0 || r > r1) continue;
            int c = idx(i, j);
            wmax = std::max(wmax, w[c]);
            vmax = std::max(vmax, std::sqrt(velx[c] * velx[c] + velz[c] * velz[c]));
            hmax = std::max(hmax, h[c]);
            msum += m[c];
            ++n;
        }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "r %.0f-%.0f mm: water max %.1f mm, flow max %.2f m/s, moisture %.2f, top %.1f mm", r0 * 1000,
                  r1 * 1000, wmax * 1000, vmax, n ? msum / n : 0.f, hmax * 1000);
    return buf;
}


void SandSim::saveState(FILE* f) const {
    int32_t hdr[2] = {nx, nz};
    std::fwrite(hdr, sizeof(hdr), 1, f);
    for (const std::vector<float>* v : {&h, &w, &m, &dirt, &snow, &grass, &native_}) std::fwrite(v->data(), sizeof(float), v->size(), f);
}

bool SandSim::loadState(FILE* f) {
    int32_t hdr[2];
    if (std::fread(hdr, sizeof(hdr), 1, f) != 1 || hdr[0] != nx || hdr[1] != nz) return false;
    std::vector<float> tmp[7];
    for (auto& v : tmp) {
        v.resize(h.size());
        if (std::fread(v.data(), sizeof(float), v.size(), f) != v.size()) return false;
    }
    h = tmp[0]; pond_ = tmp[1]; m = tmp[2]; dirt = tmp[3]; snow = tmp[4]; grass = tmp[5]; native_ = tmp[6];
    // The saved surface plays the build animation; its water comes back when that finishes.
    target_ = h;
    mtarget_ = m;
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            int c = idx(i, j);
            w[c] = 0; s[c] = 0; foam[c] = 0;
            if (pond_[c] < 2e-4f) pond_[c] = 0;
        }
    std::fill(waterTile_.begin(), waterTile_.end(), 0);
    wakeAll();
    ++grassVersion;
    return true;
}
