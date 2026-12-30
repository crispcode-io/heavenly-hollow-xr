// Skinned, animated creatures exported from Blender (art/recipe/blender/creature_export.py, docs/ANIMATION.md).
// A CreatureAsset holds one creature: a skinned mesh, one texture, the bone tree and its clips. An AnimState is one
// living creature's playback: a body clip (crossfading from the last one) plus an eyelid layer that blinks on its own.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "core/math.h"

struct SkinVertex {
    float px, py, pz, nx, ny, nz, u, v;
    uint8_t joints[4], weights[4];
};

struct CreatureAsset {
    struct Bone { std::string name; int parent = -1; mat4 invBind; Pose rest; bool lid = false; };
    struct Clip { std::string name; float fps = 24; int frames = 0; uint32_t mask = 0; std::vector<Pose> data; };  // frames x bones
    std::vector<SkinVertex> verts;
    std::vector<uint16_t> idx;
    // Lighter versions of the same mesh for creatures further off (art/recipe/anim/nuv_lods.py): lods[0] is LOD 1.
    // They share the bones, the clips and the texture.
    struct Lod { std::vector<SkinVertex> verts; std::vector<uint16_t> idx; };
    std::vector<Lod> lods;
    std::vector<Bone> bones;
    std::vector<Clip> clips;
    int texW = 0, texH = 0;
    std::vector<uint8_t> texRGB;              // NUV1: the texture as raw RGB8
    // NUV2 (art/recipe/anim/nuv_compress.py): an ETC2 RGB8 (sRGB) mip chain with the Moonmist grain already baked in;
    // texRGB is then empty. ETC1 blocks, so etc1DecodeRGBA can unpack them where the GL has no ETC2.
    struct TexLevel { int w = 0, h = 0; std::vector<uint8_t> data; };
    std::vector<TexLevel> texLevels;
    float minY = 0, height = 1, length = 1;   // model units (the export is 1 unit tall)
    uint32_t lidMask = 0;
    bool ok() const { return !verts.empty(); }
    bool inToolGripSpace() const { return !bones.empty() && bones.front().name == "garden_grip"; }
    bool load(const std::vector<uint8_t>& bytes);
    int clip(const char* name) const;                         // -1 if missing
    float duration(int c) const { return c < 0 ? 0.f : (clips[c].frames - 1) / clips[c].fps; }
    // Local (parent-relative) bone poses of clip c at time t seconds.
    void sample(int c, float t, bool loop, Pose* out) const;
};

constexpr int kMaxCreatureBones = 32;

// Unpacks ETC1 blocks (w x h texels, blocks of 4x4 in rows) to RGBA8 with alpha 255.
void etc1DecodeRGBA(const uint8_t* blocks, int w, int h, uint8_t* rgba);

struct AnimState {
    int clip = -1, prev = -1;
    float t = 0, prevT = 0, fade = 1, fadeLen = 0.25f;
    bool loop = true, prevLoop = true;
    float rate = 1;                 // playback speed of the body clip (gaits follow ground speed)
    int lidClip = -1;               // a lid clip playing once (a blink)
    float lidT = 0;
    int lidHold = -1;               // a held lid pose (sleepy, wide), or -1 for relaxed
    float blinkIn = 2.5f;
    uint32_t seed = 1;
    // Live layers over the clips (2026-11-22, Kuro; no other creature sets them): up to two bones turned in the model's
    // own frame about their joints (his neck and head, toward the player), and one bone's pose taken from another clip
    // by an amount (his jaw, opened as loud as his voice is). -1: none.
    int turnBone[2] = {-1, -1};
    quat turnQ[2];
    int mixBone = -1, mixClip = -1;
    float mixAmt = 0;
};

// Starts clip c (no restart if it is already playing), crossfading from the current one.
void animPlay(AnimState& s, int c, bool loop, float fade = 0.25f);
// Advances time; fires blinks every 2-6 s (blinkClip, -1 for none).
void animAdvance(AnimState& s, const CreatureAsset& a, float dt, int blinkClip);
bool animDone(const AnimState& s, const CreatureAsset& a);   // a one-shot clip has reached its end
// Skinning palette (model space): one matrix per bone.
void animPalette(const AnimState& s, const CreatureAsset& a, mat4* palette);
// The same with `world` applied, as the three rows of each bone's 3x4 matrix: 12 floats a bone. This is what the
// instanced shader reads from the palette texture, so a creature needs no uniforms of its own.
void animPaletteRows(const AnimState& s, const CreatureAsset& a, const mat4& world, float* rows);
// One bone's pose in the model's frame as it is drawn now (its joint, and its turn), for aiming a live layer.
Pose animBoneGlobal(const AnimState& s, const CreatureAsset& a, int bone);
