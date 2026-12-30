#include "game/creature_asset.h"
#include <cmath>
#include <cstring>
#include "core/assets.h"
#include "core/log.h"

namespace {
AssetReader gReader = nullptr;

struct Cursor {
    const std::vector<uint8_t>& b;
    size_t o = 0;
    bool bad = false;
    template <class T> T get() {
        T v{};
        if (o + sizeof(T) > b.size()) { bad = true; return v; }
        std::memcpy(&v, b.data() + o, sizeof(T)); o += sizeof(T);
        return v;
    }
    void read(void* dst, size_t n) {
        if (o + n > b.size()) { bad = true; return; }
        std::memcpy(dst, b.data() + o, n); o += n;
    }
    std::string name32() { char s[33] = {}; read(s, 32); return s; }
};

mat4 toMat(const Pose& p) { return mat4::fromPose(p); }
}  // namespace

void setAssetReader(AssetReader r) { gReader = r; }
bool loadAsset(const char* path, std::vector<uint8_t>& out) { return gReader && gReader(path, out); }

bool CreatureAsset::load(const std::vector<uint8_t>& bytes) {
    Cursor c{bytes};
    char magic[4];
    c.read(magic, 4);
    const bool v2 = !c.bad && std::memcmp(magic, "NUV2", 4) == 0;
    if (c.bad || (!v2 && std::memcmp(magic, "NUV1", 4) != 0)) { LOGE("Creature: not a NUV1 or NUV2 file"); return false; }
    uint32_t nv = c.get<uint32_t>(), ni = c.get<uint32_t>(), nb = c.get<uint32_t>(), nc = c.get<uint32_t>();
    texW = int(c.get<uint32_t>()); texH = int(c.get<uint32_t>());
    minY = c.get<float>(); height = c.get<float>(); length = c.get<float>();
    if (nb > kMaxCreatureBones) { LOGE("Creature: %u bones (max %d)", nb, kMaxCreatureBones); return false; }
    verts.resize(nv); c.read(verts.data(), nv * sizeof(SkinVertex));
    idx.resize(ni); c.read(idx.data(), ni * sizeof(uint16_t));
    bones.resize(nb);
    lidMask = 0;
    for (uint32_t i = 0; i < nb; ++i) {
        Bone& b = bones[i];
        b.name = c.name32();
        b.parent = c.get<int32_t>();
        c.read(b.invBind.m, 64);
        float tq[7]; c.read(tq, 28);
        b.rest = {vec3(tq[0], tq[1], tq[2]), quat(tq[3], tq[4], tq[5], tq[6])};
        b.lid = b.name.rfind("lid_", 0) == 0;
        if (b.lid) lidMask |= 1u << i;
    }
    clips.resize(nc);
    for (uint32_t k = 0; k < nc; ++k) {
        Clip& cl = clips[k];
        cl.name = c.name32();
        cl.fps = c.get<float>(); cl.frames = int(c.get<uint32_t>()); cl.mask = c.get<uint32_t>();
        cl.data.resize(size_t(cl.frames) * nb);
        for (Pose& p : cl.data) {
            float tq[7]; c.read(tq, 28);
            p = {vec3(tq[0], tq[1], tq[2]), quat(tq[3], tq[4], tq[5], tq[6])};
        }
    }
    texRGB.clear(); texLevels.clear();
    if (!v2) {
        texRGB.resize(size_t(texW) * texH * 3); c.read(texRGB.data(), texRGB.size());
    } else {
        uint32_t fmt = c.get<uint32_t>(), nl = c.get<uint32_t>();
        if (fmt != 1 || nl == 0 || nl > 16) { LOGE("Creature: texture format %u with %u levels", fmt, nl); return false; }
        for (uint32_t k = 0; k < nl && !c.bad; ++k) {
            TexLevel l;
            l.w = int(c.get<uint32_t>()); l.h = int(c.get<uint32_t>());
            uint32_t n = c.get<uint32_t>();
            if (n != uint32_t(((l.w + 3) / 4) * ((l.h + 3) / 4) * 8) || n > bytes.size() - c.o) { c.bad = true; break; }
            l.data.resize(n); c.read(l.data.data(), n);
            texLevels.push_back(std::move(l));
        }
    }
    lods.clear();
    if (!c.bad && c.o + 8 <= bytes.size() && std::memcmp(bytes.data() + c.o, "LODS", 4) == 0) {
        c.o += 4;
        uint32_t nl = c.get<uint32_t>();
        for (uint32_t k = 0; k < nl && !c.bad; ++k) {
            uint32_t lv = c.get<uint32_t>(), li = c.get<uint32_t>();
            if (size_t(lv) * sizeof(SkinVertex) + size_t(li) * 2 > bytes.size() - c.o) { c.bad = true; break; }
            Lod l;
            l.verts.resize(lv); c.read(l.verts.data(), lv * sizeof(SkinVertex));
            l.idx.resize(li); c.read(l.idx.data(), li * sizeof(uint16_t));
            LOGI("Creature: LOD %u: %u verts, %u tris", k + 1, lv, li / 3);
            lods.push_back(std::move(l));
        }
    }
    if (c.bad || c.o != bytes.size()) { LOGE("Creature: truncated or oversized file (%zu of %zu bytes read)", c.o, bytes.size()); verts.clear(); return false; }
    LOGI("Creature: %u verts, %u tris, %u bones, %u clips, texture %dx%d%s", nv, ni / 3, nb, nc, texW, texH, v2 ? " ETC2" : "");
    return true;
}

void etc1DecodeRGBA(const uint8_t* blocks, int w, int h, uint8_t* rgba) {
    static const int kMod[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            const uint8_t* b = blocks + (size_t(by) * bw + bx) * 8;
            uint32_t hi = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
            uint32_t lo = uint32_t(b[4]) << 24 | uint32_t(b[5]) << 16 | uint32_t(b[6]) << 8 | b[7];
            int base[2][3];
            if (hi & 2) {                                       // differential: 5-bit base + 3-bit signed delta
                for (int ch = 0; ch < 3; ++ch) {
                    int c5 = (hi >> (27 - 8 * ch)) & 31, d = (hi >> (24 - 8 * ch)) & 7;
                    if (d >= 4) d -= 8;
                    int c6 = (c5 + d) & 31;
                    base[0][ch] = (c5 << 3) | (c5 >> 2);
                    base[1][ch] = (c6 << 3) | (c6 >> 2);
                }
            } else {                                            // individual: two 4-bit colours
                for (int ch = 0; ch < 3; ++ch) {
                    base[0][ch] = ((hi >> (28 - 8 * ch)) & 15) * 17;
                    base[1][ch] = ((hi >> (24 - 8 * ch)) & 15) * 17;
                }
            }
            const int table[2] = {int((hi >> 5) & 7), int((hi >> 2) & 7)};
            const bool flip = hi & 1;
            for (int x = 0; x < 4; ++x)
                for (int y = 0; y < 4; ++y) {
                    const int px = bx * 4 + x, py = by * 4 + y;
                    if (px >= w || py >= h) continue;
                    const int i = x * 4 + y;
                    const int idx = int((lo >> (16 + i)) & 1) << 1 | int((lo >> i) & 1);
                    const int sb = flip ? (y >= 2) : (x >= 2);
                    const int m = kMod[table[sb]][idx & 1] * ((idx & 2) ? -1 : 1);
                    uint8_t* o = rgba + (size_t(py) * w + px) * 4;
                    for (int ch = 0; ch < 3; ++ch) o[ch] = uint8_t(clampf(float(base[sb][ch] + m), 0.f, 255.f));
                    o[3] = 255;
                }
        }
}

int CreatureAsset::clip(const char* name) const {
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i].name == name) return int(i);
    return -1;
}

void CreatureAsset::sample(int c, float t, bool loop, Pose* out) const {
    const Clip& cl = clips[c];
    const int nb = int(bones.size());
    float f = t * cl.fps;
    const float last = float(cl.frames - 1);
    if (loop && last > 0) { f = std::fmod(f, last); if (f < 0) f += last; }
    else f = clampf(f, 0.f, last);
    int f0 = int(f), f1 = std::min(f0 + 1, cl.frames - 1);
    float a = f - f0;
    const Pose* p0 = &cl.data[size_t(f0) * nb];
    const Pose* p1 = &cl.data[size_t(f1) * nb];
    for (int b = 0; b < nb; ++b) out[b] = {lerp(p0[b].p, p1[b].p, a), slerp(p0[b].q, p1[b].q, a)};
}

void animPlay(AnimState& s, int c, bool loop, float fade) {
    if (c == s.clip && (loop || s.loop == loop)) { s.loop = loop; return; }
    s.prev = s.clip; s.prevT = s.t; s.prevLoop = s.loop;
    s.clip = c; s.t = 0; s.loop = loop;
    s.fade = s.prev >= 0 ? 0.f : 1.f; s.fadeLen = fade;
}

void animAdvance(AnimState& s, const CreatureAsset& a, float dt, int blinkClip) {
    s.t += dt * s.rate;
    s.prevT += dt * s.rate;
    if (s.fade < 1) s.fade = std::min(1.f, s.fade + dt / std::max(s.fadeLen, 1e-3f));
    if (s.lidClip >= 0) {
        s.lidT += dt;
        if (s.lidT > a.duration(s.lidClip)) s.lidClip = -1;
    }
    s.blinkIn -= dt;
    if (s.blinkIn <= 0 && blinkClip >= 0) {
        s.lidClip = blinkClip; s.lidT = 0;
        s.seed = s.seed * 1664525u + 1013904223u;
        float r = float(s.seed >> 8) / 16777216.f;
        s.blinkIn = 2.f + 4.f * r;                              // every 2-6 s
        if (r < 0.12f) s.blinkIn = 0.35f;                       // now and then a double blink
    }
}

bool animDone(const AnimState& s, const CreatureAsset& a) { return s.clip >= 0 && !s.loop && s.t >= a.duration(s.clip); }

namespace {
// The bones' local poses now: the body clip (crossfading from the last), the eyelid layer, and a bone mixed in from
// another clip (Kuro's jaw).
void localPoses(const AnimState& s, const CreatureAsset& a, Pose* local) {
    const int nb = int(a.bones.size());
    Pose other[kMaxCreatureBones];
    for (int b = 0; b < nb; ++b) local[b] = a.bones[b].rest;          // clip -1 = the rest pose
    if (s.clip >= 0) a.sample(s.clip, s.t, s.loop, local);
    if (s.fade < 1 && s.prev >= 0) {
        a.sample(s.prev, s.prevT, s.prevLoop, other);
        float k = smoothstep(0.f, 1.f, s.fade);
        for (int b = 0; b < nb; ++b) local[b] = {lerp(other[b].p, local[b].p, k), slerp(other[b].q, local[b].q, k)};
    }
    // The eyelids belong to their own layer: rest (relaxed), a held mood pose, or a blink over either.
    if (a.lidMask) {
        for (int b = 0; b < nb; ++b) if (a.bones[b].lid) local[b] = a.bones[b].rest;
        if (s.lidHold >= 0) {
            a.sample(s.lidHold, 0, false, other);
            for (int b = 0; b < nb; ++b) if (a.bones[b].lid) local[b] = other[b];
        }
        if (s.lidClip >= 0) {
            a.sample(s.lidClip, s.lidT, false, other);
            for (int b = 0; b < nb; ++b) if (a.bones[b].lid) local[b] = other[b];
        }
    }
    if (s.mixBone >= 0 && s.mixBone < nb && s.mixClip >= 0 && s.mixClip < int(a.clips.size()) && s.mixAmt > 0) {
        a.sample(s.mixClip, 0, false, other);
        const int b = s.mixBone;
        const float k = std::min(1.f, s.mixAmt);
        local[b] = {lerp(local[b].p, other[b].p, k), slerp(local[b].q, other[b].q, k)};
    }
}

// Bone b in the model's frame from its parent's, with its live turn (about its own joint, so the joint stays put).
Pose globalOf(const AnimState& s, const CreatureAsset& a, const Pose* global, const Pose& local, int b) {
    const int p = a.bones[b].parent;
    Pose g = p >= 0 ? global[p] * local : local;
    for (int k = 0; k < 2; ++k)
        if (b == s.turnBone[k]) g.q = s.turnQ[k] * g.q;
    return g;
}
}  // namespace

void animPalette(const AnimState& s, const CreatureAsset& a, mat4* palette) {
    const int nb = int(a.bones.size());
    Pose local[kMaxCreatureBones], global[kMaxCreatureBones];
    localPoses(s, a, local);
    for (int b = 0; b < nb; ++b) {
        global[b] = globalOf(s, a, global, local[b], b);
        palette[b] = toMat(global[b]) * a.bones[b].invBind;
    }
}

Pose animBoneGlobal(const AnimState& s, const CreatureAsset& a, int bone) {
    const int nb = int(a.bones.size());
    if (bone < 0 || bone >= nb) return {};
    Pose local[kMaxCreatureBones], global[kMaxCreatureBones];
    localPoses(s, a, local);
    for (int b = 0; b <= bone; ++b) global[b] = globalOf(s, a, global, local[b], b);   // parents come first
    return global[bone];
}

void animPaletteRows(const AnimState& s, const CreatureAsset& a, const mat4& world, float* rows) {
    mat4 pal[kMaxCreatureBones];
    animPalette(s, a, pal);
    const int nb = int(a.bones.size());
    for (int b = 0; b < nb; ++b) {
        const mat4 M = world * pal[b];
        float* r = rows + b * 12;
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col) r[row * 4 + col] = M.m[col * 4 + row];
    }
}
