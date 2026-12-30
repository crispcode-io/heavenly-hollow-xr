#include "game/obstacles.h"
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include "game/creature_asset.h"
#include "game/creatures.h"
#include "game/world.h"
#include "sim/sandsim.h"

namespace {
constexpr float kCell = 0.01f;       // the field's grid (m)
constexpr float kStepOver = 0.012f;  // things lower than this are stepped over

// A world model's shape, at its garden height, before it is turned to its yaw: the discs that cover its base (what a
// walker bumps into) and the spots where something can sit on it.
struct LocalSpot { float x, y, z; };
struct Shape {
    bool ok = false;
    std::vector<vec3> discs;       // x, z, r
    std::vector<LocalSpot> spots;
    float clearR = 0.02f;          // from its middle to clear ground all round (hopping down)
    PerchKind kind = PerchKind::Top;
    float maxH = 0.06f;
};
Shape gShapes[kWorldModels];

enum class Cat { None, Tree, Top, Roof, Nest, Stone };
Cat catOf(int m) {
    switch (WorldModel(m)) {
        case WorldModel::Oak: case WorldModel::Mulberry: case WorldModel::Chestnut: case WorldModel::Apple:
        case WorldModel::Parasol: case WorldModel::ScarredTree: return Cat::Tree;
        case WorldModel::Perch: case WorldModel::Gate: case WorldModel::Fence: case WorldModel::Ledge:
        case WorldModel::HollowLog: case WorldModel::Trough: return Cat::Top;
        case WorldModel::NestBox: case WorldModel::Coop: case WorldModel::Shrine: return Cat::Roof;
        case WorldModel::Nest: return Cat::Nest;
        case WorldModel::StoneFlat: case WorldModel::StonePond: return Cat::Stone;
        default: return Cat::None;
    }
}
bool treeLike(int m) {
    return catOf(m) == Cat::Tree || m == int(WorldModel::Sapling) || m == int(WorldModel::Bamboo);
}
float pct(std::vector<float>& v, float q) {
    if (v.empty()) return 0;
    const size_t k = std::min(v.size() - 1, size_t(q * float(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + long(k), v.end());
    return v[k];
}

void measure(int m, const CreatureAsset& a) {
    Shape& s = gShapes[m];
    const float h = worldModelHeight(m);
    if (!a.ok() || h <= 0) return;
    const float sc = h / std::max(a.height, 1e-4f);
    std::vector<vec3> pts;
    pts.reserve(a.verts.size());
    for (const SkinVertex& v : a.verts) pts.push_back({v.px * sc, (v.py - a.minY) * sc, v.pz * sc});
    // The base: what stands below a walker's height. For a tree, its trunk (above the root flare, below the crown):
    // little ones walk over the roots and under the boughs.
    const bool tree = treeLike(m);
    const float lo0 = tree ? 0.12f * h : -1.f, band = tree ? std::min(0.30f * h, 0.06f) : std::min(h, 0.05f);
    std::vector<float> xs, zs;
    for (const vec3& p : pts) if (p.y <= band && p.y >= lo0) { xs.push_back(p.x); zs.push_back(p.z); }
    if (xs.size() < 8) return;
    std::vector<float> xs2 = xs, zs2 = zs;
    const float x0 = pct(xs2, 0.04f), x1 = pct(xs2, 0.96f), z0 = pct(zs2, 0.04f), z1 = pct(zs2, 0.96f);
    const float cx = 0.5f * (x0 + x1), cz = 0.5f * (z0 + z1), hx = 0.5f * (x1 - x0), hz = 0.5f * (z1 - z0);
    const float lo = std::max(std::min(hx, hz), 0.003f), hi = std::max(hx, hz);
    if (hi / lo < 1.6f) {
        std::vector<float> rr;
        for (size_t k = 0; k < xs.size(); ++k) rr.push_back(std::hypot(xs[k] - cx, zs[k] - cz));
        s.discs.push_back({cx, cz, std::max(0.004f, pct(rr, tree ? 0.75f : 0.9f))});
    } else {
        // Long things (a fence, a gate, a log): a row of discs along the long side.
        const int n = std::clamp(int(std::ceil(hi / lo)), 2, 5);
        const float r = std::max(lo, hi / float(n));
        for (int k = 0; k < n; ++k) {
            const float t = -hi + r + (2 * hi - 2 * r) * float(k) / float(n - 1);
            s.discs.push_back(hx >= hz ? vec3{cx + t, cz, r} : vec3{cx, cz + t, r});
        }
    }
    s.clearR = 0;
    for (const vec3& d : s.discs) s.clearR = std::max(s.clearR, std::hypot(d.x - cx, d.y - cz) + d.z);
    // Perch spots: the top surface, read as a height map from above, and the flat places on it.
    const Cat cat = catOf(m);
    if (cat != Cat::None) {
        float mx0 = 1e9f, mx1 = -1e9f, mz0 = 1e9f, mz1 = -1e9f, top = 0;
        for (const vec3& p : pts) { mx0 = std::min(mx0, p.x); mx1 = std::max(mx1, p.x); mz0 = std::min(mz0, p.z); mz1 = std::max(mz1, p.z); top = std::max(top, p.y); }
        const float g = 0.006f;
        const int nx = std::max(1, int((mx1 - mx0) / g) + 1), nz = std::max(1, int((mz1 - mz0) / g) + 1);
        std::vector<float> H(size_t(nx) * nz, -1.f);
        for (const vec3& p : pts) {
            const int i = std::min(nx - 1, int((p.x - mx0) / g)), j = std::min(nz - 1, int((p.z - mz0) / g));
            float& c = H[size_t(j) * nx + i];
            c = std::max(c, p.y);
        }
        auto at = [&](int i, int j) { return i < 0 || j < 0 || i >= nx || j >= nz ? -1.f : H[size_t(j) * nx + i]; };
        // How far the crown reaches (trees: spots on its outer shoulders, where a bird shows).
        std::vector<float> crown;
        for (const vec3& p : pts) if (p.y > 0.4f * h) crown.push_back(std::hypot(p.x - cx, p.z - cz));
        const float crownR = std::max(0.01f, pct(crown, 0.95f));
        struct Cand { float x, y, z, score; };
        std::vector<Cand> cands;
        if (cat == Cat::Nest) {
            // In the cup: the middle of the nest, at the cup's floor.
            const int i = std::clamp(int((cx - mx0) / g), 0, nx - 1), j = std::clamp(int((cz - mz0) / g), 0, nz - 1);
            const float y = at(i, j) > 0 ? at(i, j) : 0.5f * h;
            cands.push_back({cx, y, cz, 1});
        } else {
            for (int j = 0; j < nz; ++j)
                for (int i = 0; i < nx; ++i) {
                    const float y = at(i, j);
                    if (y <= 0) continue;
                    const float l = at(i - 1, j), r = at(i + 1, j), u = at(i, j - 1), d = at(i, j + 1), tol = 0.004f;
                    const bool flat = (l > 0 && r > 0 && std::fabs(l - y) < tol && std::fabs(r - y) < tol) ||
                                      (u > 0 && d > 0 && std::fabs(u - y) < tol && std::fabs(d - y) < tol);
                    if (!flat) continue;
                    const float x = mx0 + (i + 0.5f) * g, z = mz0 + (j + 0.5f) * g, rad = std::hypot(x - cx, z - cz);
                    float score;
                    if (cat == Cat::Tree) {
                        if (y < 0.5f * h || y > 0.93f * h || rad < 0.35f * crownR) continue;
                        score = rad / crownR + 0.6f * y / h;
                    } else {
                        if (y < 0.8f * top) continue;
                        score = y / top - 0.2f * rad / std::max(crownR, 0.01f);
                    }
                    cands.push_back({x, y, z, score});
                }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
        const int want = cat == Cat::Tree ? 4 : cat == Cat::Nest || cat == Cat::Stone ? 1 : 2;
        const float apart = cat == Cat::Tree ? 0.035f : 0.025f;
        for (const Cand& c : cands) {
            if (int(s.spots.size()) >= want) break;
            bool ok = true;
            for (const LocalSpot& o : s.spots) ok &= std::hypot(o.x - c.x, o.z - c.z) >= apart;
            if (ok) s.spots.push_back({c.x, c.y + 0.001f, c.z});
        }
        s.kind = cat == Cat::Tree ? PerchKind::Bough : cat == Cat::Roof ? PerchKind::Roof : cat == Cat::Nest ? PerchKind::Nest
               : cat == Cat::Stone ? PerchKind::Stone : PerchKind::Top;
        s.maxH = m == int(WorldModel::Ledge) || m == int(WorldModel::Parasol) ? 0.12f : m == int(WorldModel::Gate) ? 0.08f : cat == Cat::Nest ? 0.09f
               : cat == Cat::Tree ? 0.075f : cat == Cat::Stone ? 0.055f : cat == Cat::Roof ? 0.07f : 0.065f;
        s.clearR = std::max(s.clearR, cat == Cat::Tree ? 0.6f * crownR : s.clearR);
    }
    s.ok = true;
}

vec2 rot(float x, float z, float yaw) {   // turned about +Y by yaw, as the renderer turns props and trees
    const float c = std::cos(yaw), s = std::sin(yaw);
    return {x * c + z * s, -x * s + z * c};
}
bool isBloom(uint8_t k) {
    return k == uint8_t(DecorKind::Sunbell) || k == uint8_t(DecorKind::Frostbloom) || k == uint8_t(DecorKind::BerryBush) ||
           k == uint8_t(DecorKind::Moonflower);
}
}  // namespace

void Obstacles::learnShapes(const std::vector<CreatureAsset>& worldAssets) {
    int n = 0, spots = 0;
    for (int m = 0; m < kWorldModels && m < int(worldAssets.size()); ++m) {
        gShapes[m] = Shape{};
        measure(m, worldAssets[size_t(m)]);
        n += gShapes[m].ok ? 1 : 0;
        spots += int(gShapes[m].spots.size());
    }
    LOGI("Obstacles: %d world models measured, %d perch spots on them", n, spots);
}

void Obstacles::setHouse(bool on, vec2 at, float r) {
    houseOn_ = on; houseAt_ = at; houseR_ = r;
}

uint32_t Obstacles::signature(const World& w, const SandSim& sim) const {
    uint32_t h = 2166136261u;
    auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
    auto q = [](float v) { return uint32_t(int(v * 500.f)); };   // 2 mm
    for (const Prop& p : w.props) {
        mix(uint32_t(p.kind) | uint32_t(p.held) << 8 | uint32_t(p.tilt > 1.f) << 9 | uint32_t(p.floats) << 10);
        mix(q(p.p.x)); mix(q(p.p.z)); mix(q(p.p.y));
    }
    for (const Decor& d : w.decor) {
        const DecorKind k = DecorKind(d.kind);
        if (!isTree(k) && k != DecorKind::Bamboo && !isBloom(d.kind)) continue;
        mix(uint32_t(d.kind) | uint32_t(d.state) << 8 | uint32_t(d.health) << 12);
        mix(uint32_t(int(d.grow * 20.f))); mix(q(d.x)); mix(q(d.z));
        if (w.cropsGrowThroughCover && d.state == 0) mix(q(w.decorBaseY(sim, d)));
    }
    mix(uint32_t(houseOn_)); mix(q(houseAt_.x)); mix(q(houseAt_.y));
    return h;
}

int Obstacles::countBareRock(const SandSim& sim) const {
    int n = 0;
    for (size_t k = 1; k < rockCells_.size(); k += 2) {
        const int c = rockCells_[k];
        n += sim.h[c] - sim.rock[c] < 0.002f ? 1 : 0;
    }
    return n;
}

void Obstacles::update(const World& w, const SandSim& sim, float dt) {
    since_ += dt;
    if (since_ < 0.25f) return;
    const uint32_t s = signature(w, sim);
    const bool sameSize = gw_ > 0 && W_ == sim.width() && D_ == sim.depth();
    if (s == sig_ && sameSize) {
        // Nothing moved: only sand heaped over a boulder, or dug off one, could change the field (checked now and then).
        if (since_ < 2.f || rockCells_.empty()) return;
        const int bare = countBareRock(sim);
        if (bare == bareRock_) { since_ = 0.25f; return; }
    }
    sig_ = s;
    since_ = 0;
    rebuild(w, sim);
}

void Obstacles::rebuild(const World& w, const SandSim& sim) {
    const double t0 = nowSeconds();
    W_ = sim.width(); D_ = sim.depth();
    gw_ = int(W_ / kCell) + 1;
    gh_ = int(D_ / kCell) + 1;
    blockers.clear();
    perches.clear();
    auto addSpots = [&](const Shape& sh, float x, float y, float z, float yaw, float scale) {
        for (const LocalSpot& ls : sh.spots) {
            PerchSpot ps;
            const vec2 o = rot(ls.x * scale, ls.z * scale, yaw);
            ps.p = {x + o.x, y + ls.y * scale, z + o.y};
            ps.base = {x, z};
            ps.baseR = sh.clearR * scale;
            ps.kind = sh.kind;
            ps.maxH = sh.maxH * std::min(1.f, scale + 0.15f);
            if (ps.p.x > 0.01f && ps.p.z > 0.01f && ps.p.x < W_ - 0.01f && ps.p.z < D_ - 0.01f) perches.push_back(ps);
        }
    };
    auto addShape = [&](const Shape& sh, float x, float y, float z, float yaw, float scale, float top) {
        for (const vec3& d : sh.discs) {
            const vec2 o = rot(d.x * scale, d.y * scale, yaw);
            blockers.push_back({x + o.x, z + o.y, d.z * scale, top});
        }
        addSpots(sh, x, y, z, yaw, scale);
    };
    // Props: the world kit from its models; the older props from their code meshes.
    for (const Prop& p : w.props) {
        if (p.held || p.floats) continue;
        switch (p.kind) {
            case Prop::Bridge: case Prop::SteppingStones: case Prop::DishStone: case Prop::Cucumber: case Prop::Berries: case Prop::AppleFruit: continue;   // walked over
            case Prop::Ball: blockers.push_back({p.p.x, p.p.z, p.radius, 2 * p.radius}); continue;
            case Prop::Umbrella: blockers.push_back({p.p.x, p.p.z, 0.004f, 0.13f}); continue;
            case Prop::Torch: {
                if (p.tilt > 1.f) continue;
                blockers.push_back({p.p.x, p.p.z, 0.005f, 0.071f});
                PerchSpot ps;
                ps.p = {p.p.x, p.p.y + 0.071f, p.p.z}; ps.base = {p.p.x, p.p.z}; ps.baseR = 0.012f; ps.kind = PerchKind::Top; ps.maxH = 0.06f;
                perches.push_back(ps);
                continue;
            }
            case Prop::Hut: {
                blockers.push_back({p.p.x, p.p.z, 0.024f, 0.042f});
                if (p.tilt > 1.f) continue;
                PerchSpot ps;
                ps.p = {p.p.x, p.p.y + 0.040f, p.p.z}; ps.base = {p.p.x, p.p.z}; ps.baseR = 0.030f; ps.kind = PerchKind::Roof; ps.maxH = 0.07f;
                perches.push_back(ps);
                continue;
            }
            default: break;
        }
        const int m = propModel(p);
        const float top = m >= 0 ? worldModelHeight(m) : 0.03f;
        if (top < kStepOver) continue;
        if (m >= 0 && gShapes[m].ok) {
            Shape sh = gShapes[m];
            if (p.tilt > 1.f) sh.spots.clear();   // fallen over
            addShape(sh, p.p.x, p.p.y, p.p.z, p.yaw, 1.f, top);
        } else if (p.kind == Prop::Fence) {
            for (int k = -2; k <= 2; ++k) {   // the code fence: posts 2.8 cm apart along x
                const vec2 o = rot(0.014f * k, 0, p.yaw);
                blockers.push_back({p.p.x + o.x, p.p.z + o.y, 0.008f, 0.03f});
            }
        } else {
            blockers.push_back({p.p.x, p.p.z, clampf(0.4f * top, 0.006f, 0.05f), top});
        }
    }
    // Trees and bamboo stand in the way; grown trees and flowers in bloom are perches too.
    for (const Decor& d : w.decor) {
        if (d.state != 0) continue;
        const DecorKind k = DecorKind(d.kind);
        if (isTree(k) || k == DecorKind::Bamboo) {
            float h = 0;
            const int m = decorModel(d, false, h);
            if (m < 0 || h < 0.02f) continue;
            const float scale = h / std::max(worldModelHeight(m), 1e-4f);
            if (gShapes[m].ok) {
                Shape sh = gShapes[m];
                if (isTree(k) && d.grow < 0.5f) sh.spots.clear();   // a sapling holds nobody
                addShape(sh, d.x, w.decorBaseY(sim, d), d.z, d.yaw, scale, h);
            } else {
                blockers.push_back({d.x, d.z, std::max(0.006f, 0.12f * h), h});
            }
        } else if (isBloom(d.kind) && d.grow > 0.9f && d.health != 1) {
            const float top = (k == DecorKind::Moonflower ? 0.06f : k == DecorKind::Frostbloom ? 0.024f : k == DecorKind::BerryBush ? 0.03f : 0.032f) * d.scale;
            PerchSpot ps;
            ps.p = {d.x, w.decorBaseY(sim, d) + top, d.z}; ps.base = {d.x, d.z}; ps.baseR = 0.012f; ps.kind = PerchKind::Flower; ps.maxH = 0.045f;
            if (d.x > 0.01f && d.z > 0.01f && d.x < W_ - 0.01f && d.z < D_ - 0.01f) perches.push_back(ps);
        }
    }
    if (houseOn_ && houseAt_.x > -houseR_ && houseAt_.y > -houseR_ && houseAt_.x < W_ + houseR_ && houseAt_.y < D_ + houseR_)
        blockers.push_back({houseAt_.x, houseAt_.y, houseR_, 0.17f});

    // The two fields: exact distances to each disc within reach, then bare rock, spread by a chamfer pass.
    const size_t n = size_t(gw_) * gh_;
    low_.assign(n, kReach);
    tall_.assign(n, kReach);
    for (const Blocker& b : blockers) {
        const float R = b.r + kReach;
        const int i0 = std::max(0, int((b.x - R) / kCell)), i1 = std::min(gw_ - 1, int((b.x + R) / kCell));
        const int j0 = std::max(0, int((b.z - R) / kCell)), j1 = std::min(gh_ - 1, int((b.z + R) / kCell));
        const bool tall = b.top > kTall;
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                const float dx = (i + 0.5f) * kCell - b.x, dz = (j + 0.5f) * kCell - b.z;
                const float d = std::sqrt(dx * dx + dz * dz) - b.r;
                if (d >= kReach) continue;
                float& lo = low_[size_t(j) * gw_ + i];
                lo = std::min(lo, d);
                if (tall) { float& t = tall_[size_t(j) * gw_ + i]; t = std::min(t, d); }
            }
    }
    // The plot's edge, for walkers: they keep clear of it as of anything else (past it is the table's drop).
    for (int j = 0; j < gh_; ++j)
        for (int i = 0; i < gw_; ++i) {
            const float x = (i + 0.5f) * kCell, z = (j + 0.5f) * kCell;
            const float e = std::min(std::min(x, W_ - x), std::min(z, D_ - z)) - 0.006f;
            if (e < kReach) { float& lo = low_[size_t(j) * gw_ + i]; lo = std::min(lo, e); }
        }
    // Bare rock: which cells have boulder under them is found once for this plot size; then only those are looked at.
    if (rockFor_ != gw_ * 100000 + gh_) {
        rockFor_ = gw_ * 100000 + gh_;
        rockCells_.clear();
        for (int j = 0; j < gh_; ++j)
            for (int i = 0; i < gw_; ++i) {
                const int si = std::min(sim.nx - 1, int((i + 0.5f) * kCell / sim.dx)), sj = std::min(sim.nz - 1, int((j + 0.5f) * kCell / sim.dx));
                const int k = sim.idx(si, sj);
                if (sim.rock[k] > 0.001f) { rockCells_.push_back(j * gw_ + i); rockCells_.push_back(k); }
            }
    }
    bool rock = false;
    for (size_t q = 0; q + 1 < rockCells_.size(); q += 2) {
        const int k = rockCells_[q + 1];
        if (sim.h[k] - sim.rock[k] < 0.002f) { low_[size_t(rockCells_[q])] = -0.002f; rock = true; }
    }
    bareRock_ = countBareRock(sim);
    if (rock) {
        const float a = kCell, b = kCell * 1.4142f;
        for (int j = 0; j < gh_; ++j)
            for (int i = 0; i < gw_; ++i) {
                float& c = low_[size_t(j) * gw_ + i];
                if (i > 0) c = std::min(c, low_[size_t(j) * gw_ + i - 1] + a);
                if (j > 0) {
                    c = std::min(c, low_[size_t(j - 1) * gw_ + i] + a);
                    if (i > 0) c = std::min(c, low_[size_t(j - 1) * gw_ + i - 1] + b);
                    if (i < gw_ - 1) c = std::min(c, low_[size_t(j - 1) * gw_ + i + 1] + b);
                }
            }
        for (int j = gh_ - 1; j >= 0; --j)
            for (int i = gw_ - 1; i >= 0; --i) {
                float& c = low_[size_t(j) * gw_ + i];
                if (i < gw_ - 1) c = std::min(c, low_[size_t(j) * gw_ + i + 1] + a);
                if (j < gh_ - 1) {
                    c = std::min(c, low_[size_t(j + 1) * gw_ + i] + a);
                    if (i < gw_ - 1) c = std::min(c, low_[size_t(j + 1) * gw_ + i + 1] + b);
                    if (i > 0) c = std::min(c, low_[size_t(j + 1) * gw_ + i - 1] + b);
                }
            }
        for (float& c : low_) c = std::min(c, kReach);
    }
    ++version;
    ++rebuilds;
    buildMs = float((nowSeconds() - t0) * 1000.0);
}

float Obstacles::sample(const std::vector<float>& f, float x, float z) const {
    if (gw_ == 0) return kReach;
    // Bilinear between cell centres.
    const float fx = clampf(x / kCell - 0.5f, 0.f, float(gw_ - 1) - 0.001f), fz = clampf(z / kCell - 0.5f, 0.f, float(gh_ - 1) - 0.001f);
    const int i = int(fx), j = int(fz);
    const int i1 = std::min(i + 1, gw_ - 1), j1 = std::min(j + 1, gh_ - 1);
    const float u = fx - float(i), v = fz - float(j);
    const float a = f[size_t(j) * gw_ + i], b = f[size_t(j) * gw_ + i1], c = f[size_t(j1) * gw_ + i], d = f[size_t(j1) * gw_ + i1];
    return (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
}

float Obstacles::clearance(vec2 p, bool tall) const {
    if (!enabled) return kReach;
    return sample(tall ? tall_ : low_, p.x, p.y);
}

vec2 Obstacles::gradient(vec2 p, bool tall) const {
    const std::vector<float>& f = tall ? tall_ : low_;
    const float e = kCell * 0.75f;
    float gx = sample(f, p.x + e, p.y) - sample(f, p.x - e, p.y);
    float gz = sample(f, p.x, p.y + e) - sample(f, p.x, p.y - e);
    const float l = std::sqrt(gx * gx + gz * gz);
    if (l < 1e-7f) return {0, 0};
    return {gx / l, gz / l};
}

bool Obstacles::steer(vec2 p, vec2& dir, float need, float ahead, bool tall, int8_t& side) const {
    if (!enabled || gw_ == 0) return true;
    const std::vector<float>& f = tall ? tall_ : low_;
    const float here = sample(f, p.x, p.y);
    if (here > need + ahead) { side = 0; return true; }   // nothing within reach ahead, whichever way it goes
    // Squeezed already (set down beside a tree): any way that doesn't go deeper will do.
    const float want = std::min(need, here - 0.0008f);
    auto open = [&](vec2 d) { return sample(f, p.x + d.x * ahead, p.y + d.y * ahead) > want; };
    if (open(dir)) { side = 0; return true; }
    if (side == 0) {
        // Turn the way that leads away from what is ahead.
        const vec2 g = gradient({p.x + dir.x * ahead, p.y + dir.y * ahead}, tall);
        side = dir.x * g.y - dir.y * g.x >= 0 ? 1 : -1;
    }
    vec2 most = dir;
    float mostC = -1e9f;
    for (int pass = 0; pass < 2; ++pass) {
        const float sgn = pass == 0 ? float(side) : -float(side);
        for (int k = 1; k <= 7; ++k) {
            const float a = sgn * 0.38f * float(k), c = std::cos(a), s = std::sin(a);
            const vec2 d = {dir.x * c - dir.y * s, dir.x * s + dir.y * c};
            if (open(d)) {
                dir = d;
                if (pass == 1) side = int8_t(-side);
                return true;
            }
            const float cl = sample(f, p.x + d.x * ahead, p.y + d.y * ahead);
            if (cl > mostC) { mostC = cl; most = d; }
        }
    }
    // Boxed in (a gap narrower than it is): it squeezes out along the most open way, if that way doesn't go deeper.
    if (mostC > here - 0.0005f) { dir = most; return true; }
    return false;
}

bool Obstacles::route(vec2 from, vec2 to, float need, bool tall, const SandSim* sim, vec2& via, float* roomOut) const {
    if (gw_ == 0) return false;
    // Only the first stretch matters (it walks to a point within 25 cm along the way): a far goal is brought in to
    // 30 cm, which keeps the search small.
    {
        const float dx = to.x - from.x, dz = to.y - from.y, l = std::sqrt(dx * dx + dz * dz);
        if (l > 0.30f) to = {from.x + dx / l * 0.30f, from.y + dz / l * 0.30f};
    }
    const std::vector<float>& f = tall ? tall_ : low_;
    const float m = 0.12f;
    const int i0 = std::max(0, int((std::min(from.x, to.x) - m) / kCell)), i1 = std::min(gw_ - 1, int((std::max(from.x, to.x) + m) / kCell));
    const int j0 = std::max(0, int((std::min(from.y, to.y) - m) / kCell)), j1 = std::min(gh_ - 1, int((std::max(from.y, to.y) + m) / kCell));
    const int w = i1 - i0 + 1, h = j1 - j0 + 1;
    auto cellOf = [&](vec2 p, int& i, int& j) { i = std::clamp(int(p.x / kCell), i0, i1); j = std::clamp(int(p.y / kCell), j0, j1); };
    int si, sj, ti, tj;
    cellOf(from, si, sj);
    cellOf(to, ti, tj);
    auto id = [&](int i, int j) { return (j - j0) * w + (i - i0); };
    const float startC = sample(f, from.x, from.y);
    std::vector<int> prev(size_t(w) * h), queue;
    queue.reserve(size_t(w) * h);
    std::vector<int8_t> ground(size_t(w) * h, -1);   // walkable, read once per cell
    // Breadth-first to the goal through cells clearer than `room`; a squeezed start may step out through cells no
    // tighter than where it stands.
    auto search = [&](float room) {
        std::fill(prev.begin(), prev.end(), -2);
        queue.clear();
        auto passable = [&](int i, int j) {
            const float c = f[size_t(j) * gw_ + i];
            const float x0 = (i + 0.5f) * kCell - from.x, z0 = (j + 0.5f) * kCell - from.y;
            const bool nearStart = x0 * x0 + z0 * z0 < (2 * need + kCell) * (2 * need + kCell) && c > startC - 0.002f;
            if (c <= room && !nearStart) return false;
            if (!sim) return true;
            int8_t& g = ground[size_t(id(i, j))];
            if (g < 0) g = needs::walkable(*sim, (i + 0.5f) * kCell, (j + 0.5f) * kCell) ? 1 : 0;
            return g == 1;
        };
        prev[size_t(id(si, sj))] = -1;
        queue.push_back(id(si, sj));
        for (size_t q = 0; q < queue.size(); ++q) {
            const int c = queue[q], ci = c % w + i0, cj = c / w + j0;
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    if (!di && !dj) continue;
                    const int ni = ci + di, nj = cj + dj;
                    if (ni < i0 || nj < j0 || ni > i1 || nj > j1) continue;
                    const int n = id(ni, nj);
                    if (prev[size_t(n)] != -2) continue;
                    const bool goal = ni == ti && nj == tj;
                    if (!goal && !passable(ni, nj)) continue;
                    prev[size_t(n)] = c;
                    if (goal) return true;
                    queue.push_back(n);
                }
        }
        return false;
    };
    // Its own width first; failing that, a squeeze through a gap about half as wide (a big one brushing past props).
    float room = need;
    if (!search(room)) { room = need * 0.55f; if (!search(room)) return false; }
    if (roomOut) *roomOut = std::min(room, startC > 0 ? startC : room);
    // The path back from the goal; then the farthest point on it (within 25 cm) it can walk to in a straight line.
    std::vector<vec2> path;
    for (int c = id(ti, tj); c >= 0; c = prev[size_t(c)]) path.push_back({(c % w + i0 + 0.5f) * kCell, (c / w + j0 + 0.5f) * kCell});
    std::reverse(path.begin(), path.end());
    auto clearLine = [&](vec2 a, vec2 b) {
        const float l = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
        for (float t = 0.004f; t < l; t += 0.004f)
            if (sample(f, a.x + (b.x - a.x) * t / l, a.y + (b.y - a.y) * t / l) < std::min(room * 0.9f, startC)) return false;
        return true;
    };
    via = path.size() > 1 ? path[1] : to;
    float along = 0;
    for (size_t k = 1; k < path.size(); ++k) {
        along += kCell;
        if (along > 0.25f) break;
        if (clearLine(from, path[k])) via = path[k];
    }
    return true;
}

vec2 Obstacles::outside(vec2 p, float need, bool tall) const {
    if (!enabled || gw_ == 0) return p;
    for (int it = 0; it < 4; ++it) {
        const float c = clearance(p, tall);
        if (c >= need) break;
        vec2 g = gradient(p, tall);
        if (g.x == 0 && g.y == 0) g = {1, 0};
        p.x = clampf(p.x + g.x * (need - c + 0.002f), 0.012f, W_ - 0.012f);
        p.y = clampf(p.y + g.y * (need - c + 0.002f), 0.012f, D_ - 0.012f);
    }
    return p;
}
