#include "sim/particles.h"
#include "sim/sandsim.h"

void Particles::update(float dt, SandSim& sim, const ParticleBounds& b) {
    const float W = sim.width(), D = sim.depth();
    landedSand = landedWater = 0;
    landedSeeds.clear();
    size_t out = 0;
    for (size_t k = 0; k < list.size(); ++k) {
        Particle q = list[k];
        bool alive = true, landed = false;
        float speed = length(q.v);
        int n = 1 + int(speed * dt / 0.005f);  // move <= 5 mm per substep so jets don't tunnel
        if (n > 8) n = 8;
        float sdt = dt / n;
        float drag = q.kind == PKind::Water ? 0.35f : 0.05f;
        for (int s = 0; s < n && alive; ++s) {
            q.v.y -= 9.81f * sdt;
            q.v *= (1.f - drag * sdt);
            q.p += q.v * sdt;
            bool inBox = q.p.x >= 0 && q.p.z >= 0 && q.p.x < W && q.p.z < D;
            if (inBox) {
                float surf = sim.surfaceAt(q.p.x, q.p.z);
                if (q.p.y <= surf) {
                    if (q.kind == PKind::Sand) {
                        sim.deposit(q.p.x, q.p.z, q.vol, q.moist, q.dirt, q.snow);
                        ++landedSand;
                    } else if (q.kind == PKind::Turf) {
                        sim.sowGrass(q.p.x, q.p.z, .008f, q.tag ? .95f : .43f);
                    } else if (q.kind == PKind::Seed) {
                        landedSeeds.push_back({q.p.x, q.p.z, q.tag, q.inHole});
                    } else if (q.kind == PKind::Water) {
                        if (q.tag == 1) {   // a raindrop: it only dampens, and many carry nothing
                            if (q.vol > 0) sim.addWater(q.p.x, q.p.z, q.vol, 0, 0, 0.3f);
                        } else {
                            sim.addWater(q.p.x, q.p.z, q.vol, q.v.x, q.v.z, length(q.v));
                            ++landedWater;
                        }
                    }
                    alive = false;
                    landed = true;
                }
            } else {
                bool onWall = q.p.x > -b.wallThick && q.p.z > -b.wallThick && q.p.x < W + b.wallThick &&
                              q.p.z < D + b.wallThick;
                if ((onWall && q.p.y < b.wallTop) || q.p.y < b.tableY) alive = false;
            }
        }
        q.life -= dt;
        if (q.life <= 0 || q.p.y < -1.5f) alive = false;
        if (alive) list[out++] = q;
        else if (!landed) (q.kind == PKind::Sand ? lostSand : lostWater) += (q.kind == PKind::Sand || q.kind == PKind::Water) ? q.vol : 0.f;
    }
    list.resize(out);
}
