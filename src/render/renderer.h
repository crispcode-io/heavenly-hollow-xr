// Draws the whole scene. prepare() uploads per-frame data and renders the sun's shadow map;
// drawScene() is called once with multiview (both eyes in one pass) or once per eye otherwise.
#pragma once
#include "game/garden_walk.h"
#include <string>
#include <unordered_map>
#include <optional>
#include <vector>
#include "core/math.h"
#include "game/game.h"
#include "game/meshes.h"
#include "game/plant_rig.h"
#include "game/world.h"
#include "render/gl.h"

struct FrameViews {
    mat4 viewProj[2];
    mat4 view[2];
    vec3 camPos[2];
};

struct RenderOptions {
    bool gles = true;
    bool multiview = false;
    bool passthrough = false;
    bool manualGamma = false;  // swapchain is linear UNORM: encode sRGB in the shader
    float floorY = -10;        // virtual floor for opaque (VR) mode
    int shadowSize = 1024;     // 0 disables the shadow map
    int debugSkip = 0;         // bit 1 decorations, 2 water, 4 sand, 8 props/rocks, 32 skinned creatures,
                               // 64 the shadow map is drawn once and kept, 128 no mist or glow (perf bisection)
    bool handCutout = false;   // passthrough: show the real hands through a cut-out instead of drawing gloves
    bool desktopPointer = false;   // the interactive desktop HUD replaces XR controls and the rendered hands
};

// Sun, sky and exposure for a time of day (hours, 0..24), box-local sun direction.
struct SkyLight {
    vec3 sunDir, sun, sky, ground, horizon;
    float night = 0, exposure = 1;
};
// overcast 0 clear .. 1 heavy cloud: the sun weakens and greys, the sky light rises and cools.
SkyLight skyAt(float hours, float overcast = 0);

// The displayed Mac tool shrinks around its working point as the garden camera moves closer.
mat4 pointerToolFrame(const Tool& tool, float scale, bool pouring);


class Renderer {
public:
    bool init(const RenderOptions& opt);
    const GardenWalk* gardenWalk = nullptr;
    void setPropPreview(std::optional<Prop> preview) { propPreview_ = preview; }
    void setPointerToolScale(float scale, ScoopAction scoop) {
        pointerToolScale_ = scale;
        pointerPour_ = scoop == ScoopAction::Pour;
    }
    void setPassthrough(bool on) { opt_.passthrough = on; }
    // A ground hit in world space; clear when the pointer leaves the garden, is over UI, or is orbiting.
    void setGroundCursor(const vec3* worldPoint, bool usingGamepad, float radius = .0156f, std::optional<PlantNeed> cropNeed = {}) {
        groundCursorVisible_ = worldPoint != nullptr;
        desktopGamepad_ = usingGamepad;
        groundCursorRadius_ = radius;
        cropNeed_ = cropNeed;
        if (worldPoint) groundCursor_ = *worldPoint;
    }
    enum RoomTexId { RtFar, RtBack, RtLeft, RtRight, RtFloor, RtCeil, RtTownDay, RtTownNight, RtCount };   // the cozy room's paintings
    // Uploads changed sim bands; call while the sim is idle.
    void uploadSim(SandSim& sim);
    // Per-frame uniforms, instance data and the shadow map. Leaves the framebuffer unbound.
    void prepare(const Game& g, const FrameViews& views, float floorY);
    void drawScene(const Game& g, int viewIndex);
    double lastUploadMs = 0;
    int lastUploadBands = 0;

private:
    struct Program {
        GLuint id = 0;
        GLint viewId = -1, model = -1, mat = -1, tint = -1, extra = -1, water = -1, stride = -1;
    };
    struct GpuMesh {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
    };
    // twoTargets: a raw two-output fragment shader (the ground bake), no tone mapping.
    Program build(const char* vs, const char* fs, const char* name, bool singleView = false, bool twoTargets = false);
    GLint skinToon_ = -1;   // uToon in the skinned program
    void bakeGround();
    // Sand mesh level of detail: flat tiles are drawn with every 2nd or 4th vertex.
    void updateLod(const SandSim& sim, int band0, int band1);
    void rebuildLodMesh(const SandSim& sim);
    std::vector<uint8_t> tileLod_;
    std::vector<uint32_t> lodIdx_;
    GLuint lodVao_ = 0, lodIbo_ = 0;
    GLsizei lodCount_ = 0;
    size_t lodCapacity_ = 0;
    bool lodDirty_ = true;
    // The shadow map is only redrawn when something that casts or the sun has moved.
    double shadowKey_ = -1;
    vec3 shadowSun_{0, 1, 0};   // the sun as the shadow map last saw it (it follows the real sun in 0.3 degree steps)
    int shadowAge_ = 0;
public:
    int statShadowSkips = 0, statSandTris = 0;
private:
    Program bake_;
    GLuint bakeFbo_ = 0, texLit_ = 0, texIrr_ = 0;
    GpuMesh upload(const MeshData& m, bool instanced = false);
    void release(GpuMesh& m);
    void use(const Program& p);
    void drawMesh(const GpuMesh& m, const mat4& model, int mat, vec4 tint, vec4 extra);
    void bindSimTextures();
    bool visiting() const;
    void drawWalkMap(const Game& g);
    void makeDetailTextures();
    void renderShadows(const Game& g);
    void drawDecor(const Program& p, bool shadow);
    void drawProps(const Game& g, bool shadow);
    mat4 propMatrix(const Game& g, const Prop& p) const;
    const GpuMesh& toolMesh(const Tool& t) const;
    float pointerToolScale_ = 1.f;
    bool pointerPour_ = false;
    std::optional<Prop> propPreview_;
    mat4 toolFrame(const Tool& t) const;
    mat4 toolMatrix(const Tool& t) const;
    bool toolVisible(const Tool& tool) const {
        return !opt_.desktopPointer || (groundCursorVisible_ && tool.heldBy >= 0);
    }

    RenderOptions opt_;
    bool groundCursorVisible_ = false;
    bool desktopGamepad_ = false;
    vec3 groundCursor_{};
    float groundCursorRadius_ = .0156f;
    std::optional<PlantNeed> cropNeed_;
#if defined(__APPLE__)
    std::string desktopKuroKey_;
#endif
    Program sand_, water_, mesh_, inst_, particle_, skirt_, shTerrain_, shMesh_, shInst_;
    GLuint ubo_ = 0, texState_ = 0, texShade_ = 0, texFlow_ = 0, texDetail_ = 0, texWaterN_ = 0, texMat_ = 0;
    // Grass tufts over lawn and tall grass: an instance list rebuilt when the sim's turf changes.
    static constexpr int kTuftKinds = 6;   // three grass tufts, then lavender, mushrooms, snowdrops
    GpuMesh tuftMesh_[kTuftKinds];
    GLuint tuftVbo_ = 0;
    size_t tuftCapacity_ = 0;
    int tuftStart_[kTuftKinds] = {}, tuftCount_[kTuftKinds] = {};
    int grassSeen_ = -1, grassWait_ = 0;
    uint32_t bedSig_ = 0;                 // where the low bed plants stand: the grass makes room round them
    std::vector<float> tuftData_;
    void rebuildTufts(const SandSim& sim, const World& world);
    GLuint shadowTex_ = 0, shadowFbo_ = 0;
    GLuint gridVao_ = 0, gridIbo_ = 0, shadowGridIbo_ = 0;
    GLsizei gridIndexCount_ = 0, shadowGridCount_ = 0;
    GLuint skirtVao_ = 0, skirtVbo_ = 0, skirtIbo_ = 0;
    GLsizei skirtCount_ = 0;
    int nx_ = 0, nz_ = 0;
    GLuint partVao_ = 0, partVbo_ = 0;
    size_t partCapacity_ = 0;
    int partOpaque_ = 0, partBlend_ = 0;
    GpuMesh flag_, frame_, contact_, scoop_, dome_, bottle_, trigger_, sphere_, ring_, table_, floor_, text_;
    GpuMesh basket_, messRock_[4];   // the woven basket; the overgrown start's stones (faceted rock, four shapes)
    // Bare hands: a mesh rebuilt from the tracked joints every frame and drawn as a glove, a touch
    // larger than the hand so that in passthrough it covers the real one. What the hand holds is
    // then drawn with it, not hidden behind a view of the room. (RenderOptions::handCutout draws
    // the old way instead: a hole with depth that the real hand shows through.) It casts a shadow.
    GpuMesh handMesh_[2];
    size_t handVCap_[2] = {0, 0}, handICap_[2] = {0, 0};
    MeshData handData_;
    // The lesson's ghost hand (game/tutorial.h): see-through, rebuilt each frame it shows.
    GpuMesh ghostMesh_;
    size_t ghostVCap_ = 0, ghostICap_ = 0;
    bool ghostIsCoach_ = false;   // the ghost hand this frame is a visit's movement coach (drawn through the visit's view)
    void uploadDynamic(GpuMesh& m, size_t& vcap, size_t& icap, const MeshData& d);
    void updateHandMeshes(const Game& g);
    GpuMesh rocks_, bucket_, rake_, hoe_, shears_;
    static constexpr int kLegacyMeshes = 6;   // procedural stand-in bodies (meshes.cpp makeVisitor)
    GpuMesh visitorMesh_[kLegacyMeshes], guideText_;
    std::string guideCached_;
    std::vector<GpuMesh> menuText_;
    GpuMesh menuPanel_;
    GpuMesh propMesh_[Prop::KindCount];
    GpuMesh propGlow_[Prop::KindCount];   // the part of a prop that gives light: lantern panes, the hut's doorway
    float lanternLit_ = 0;                // 0 by day .. 1 at night (and partly under heavy cloud)
    // The ring of mossy stones round a slab, rebuilt when the plot changes size.
    GpuMesh rim_;
    GpuMesh kuroPlank_;           // Kuro's weathered plank beside a garden slab (Game::kuroPlank)
    // A resident's paper lantern (2026-11-23, option A of docs/ux/2026-11-23_resident_lantern): over its bed, or rising
    // into the sky at Lantern Night. Sim space; worked out once for the glows and again for the meshes.
    GpuMesh paperLantern_, paperLanternTrim_;
    struct ResidentLantern { vec3 p, bed; float ground = 0, grow = 1, bright = 1, sway = 0, settled = 1e9f, seed = 0; bool rising = false; };
    std::vector<ResidentLantern> lanterns_;
    void residentLanterns(const Game& g, std::vector<ResidentLantern>& out) const;
    float kuroPlankLen_ = 0;
    float rimW_ = 0, rimD_ = 0;
    GpuMesh pouch_, crabBody_, crabLeg_, crabClaw_, journalText_;
    std::string journalCached_;
    void drawCreatures(const Game& g, bool shadow);
    bool spiritPass_ = false;   // drawCreatures draws the wandering spirits (see-through) instead of the solid ones
    // Skinned creatures (Pottle): one GPU mesh + texture per creature asset, drawn with a bone palette.
    // Each has up to three versions of its mesh (LOD 0 full, then lighter), chosen by distance.
    static constexpr int kSkinLods = 3;
    struct SkinLod { GLuint vao = 0, vbo = 0, ibo = 0; GLsizei count = 0, glassCount = 0; };
    // tex has the clay grain baked in (the fast path); texPlain is the texture as exported (the per-pixel path).
    // bmin/bmax: the model's box in its own units (the bounding sphere for culling, the size of its blob shadow).
    // rig: what its bones are for when it is a plant split into parts (plant_rig.h); rig.ok is false for everything else.
    struct SkinGpu { SkinLod lod[kSkinLods]; int lods = 0; GLuint tex = 0, texPlain = 0; const CreatureAsset* src = nullptr; vec3 bmin, bmax; PlantRig rig; };
    std::vector<SkinGpu> skinGpu_;   // per species
    Program skin_, shSkin_;
    void uploadSkin(SkinGpu& g, const CreatureAsset& a);
    // LOD 2's vertices with their two heaviest bone weights (skinTwoWeights) or as exported; written again when the switch changes.
    std::vector<SkinVertex> lod2Verts(const CreatureAsset& a, bool two, int* many = nullptr) const;
    int twoWeightsUploaded_ = 1;
    // One skinned thing this frame: where it stands, how it is posed (anim null: the rest pose), and which passes draw it.
    struct SkinItem {
        int sp = 0, lod = 0, slot = -1, cacheKind = -1;   // cacheKind: 0 visitor, 1 Scuttlebug, 2 sleeper; -1 the world kit
        float spirit = 0, grey = 0, dist = 0;             // dist: metres from the eye over its size (the LOD measure)
        mat4 M;
        const AnimState* anim = nullptr;
        const PlantLife* plant = nullptr;                 // a plant posed from what it is doing (plant_rig.h), not from clips
        vec3 pos;                                         // sim position (a creature's pose cache checks it is still the same one)
        bool eye = true, shadow = true, blob = false;
    };
    std::vector<SkinItem> skinItems_;
    std::vector<int> skinCursor_;   // per bucket, while the instance stream is filled
    // Far creatures posed at a lower rate (skinAnimRate): at each key the pose a few frames ahead is worked out from the
    // clips, and the frames in between blend towards it from the pose shown at the key, so nothing lags.
    struct PoseCache {
        uint32_t seen = 0, key = 0;     // frames: last posed, last key
        int sp = -1, n = 1;             // its kind; frames from the last key to the next
        int clip = -1, prev = -1, lidClip = -1, lidHold = -1;
        bool loop = true;
        float t = 0;                    // the body clip's time at the last key
        vec3 pos;
        float pal[2][kMaxCreatureBones * 12];   // model-space palette, 3x4 rows a bone: shown at the last key, due at the next
    };
    std::vector<PoseCache> poseCache_[3];   // per cacheKind, by index in its list
    uint32_t skinFrame_ = 0;
    float skinLastTime_ = -1;
    void poseItem(const SkinItem& it, float* rows, float dt);
    // Blob shadows: a thin disc (a flattened sphere) cast into the shadow map for a far creature instead of its body.
    Program shBlob_;
    GLuint blobVao_ = 0, blobVbo_ = 0, blobIbo_ = 0, blobInstVbo_ = 0;
    GLsizei blobCount_ = 0;
    std::vector<float> blobInst_;   // 12 floats a blob: the rows of the matrix that takes the unit sphere to its disc
    // The tools' models fitted to their code boxes (worked out once per model, not every frame).
    struct ToolFit { const CreatureAsset* src = nullptr; quat R; vec3 ce, ext; };
    ToolFit toolFit_[8];
    AnimState bottleSqueeze_;   // referenced while gathering both the visible and shadow instances
    // One frame of skinned creatures. buildSkinFrame poses every creature once, writes its bones into one row of the
    // palette texture, and sorts the creatures into buckets (solid / spirit / shadow caster, by LOD). Each pass then
    // draws a bucket with one instanced call: no per-creature uniforms, and nothing is posed twice.
    static constexpr int kSkinMax = 256;
    struct SkinBucket { int first = 0, count = 0; };
    // Buckets per species and LOD: [species * kSkinLods + lod].
    std::vector<SkinBucket> skinSolid_, skinSpirit_, skinShadow_;
    // Atmosphere: sheets of ground mist and a batch of glows (lantern halos, spirits, fireflies), drawn after
    // everything solid. mistAmount is 0 on a clear day, most at night.
    Program mist_, glow_;
    GLuint glowVao_ = 0, glowVbo_ = 0, mistVao_ = 0;   // the mist sheet has no vertex data: an empty vertex array
    std::vector<float> glowData_;        // 8 floats a glow: sim xyz, radius, rgb, core
    vec3 uiEye_{0, 0, 0};                // the eyes' midpoint this frame: signs keep clear of each other as the player sees them
    vec3 uiFwd_{0, 0, -1};               // where the eyes look
    std::vector<float> shadeData_;       // contact shadows, the same 8 floats: radius < 0, core = -darkness
    float mistAmount_ = 0, mistBase_ = 0;
    int mistClock_ = 0;
    void buildAtmosphere(const Game& g, float night, float lanternLit);
    void drawAtmosphere();
    GLuint palTex_ = 0, skinInstVbo_ = 0;
    bool shadowDrawn_ = false;   // debugSkip 64: the shadow map has been drawn once since play began
    int palW_ = 0;
    vec3 toolBoxMin_[8], toolBoxMax_[8];   // each code tool's box in its tool frame (the models are fitted to it)
    bool toolModelDrawn(const Game& g, const Tool& t) const;
    bool etc2Ok_ = true;              // creature textures upload as ETC2 (always on GLES 3; unpacked on a desktop GL without it)
    std::vector<float> palData_, skinInst_;
    void buildSkinFrame(const Game& g, const FrameViews& v);
    enum class SkinPass { Solid, Shadow, Spirits, Glass };
    void drawSkinned(const Game& g, SkinPass pass);
    // Branded UI: one batch of textured quads, rebuilt each frame (bench, plaques, cards, title, banners).
    Program ui_;
    GLuint uiVao_ = 0, uiVbo_ = 0, uiTex_ = 0;
    size_t uiCapacity_ = 0;
    const UiAtlas* uiSrc_ = nullptr;
    UiBatch uiBatch_;
    std::vector<std::pair<int, int>> uiTop_;   // vertex ranges of uiBatch_ drawn last, over the scene (the garden's signs)
    void uploadUiAtlas(const UiAtlas& a);
    void buildUi(const Game& g);
    void buildWalkUi(const Game& g);
    void buildLevelPlaque(const Game& g);   // the level dial beside NOTES, and its card while it is looked at
    void buildCornerKnobs(const Game& g);   // the two near corners' knobs (pinch one and drag: the table comes along)
    bool signTap(const Game& g, const Pose& f, const std::string& key);   // a task sign as a "!": true while its words show
    struct SignTap { float look = 0, openT = 0, lastSeen = 0; bool read = false; };
    std::unordered_map<std::string, SignTap> signTaps_;
    float signDt_ = 0, signClock_ = -1;
    void pictureCard(const Game& g, const Pose& frame, float scale, int kind, float alpha, bool arrows, float compact);
    void drawUi();
    void uploadUiBatch();   // this frame's UI vertices to the GPU (the end of buildUi)
    // The main menu: the garden journal (renderer_menu.cpp; game/main_menu.h). In Phase::Menu nothing of the garden is
    // drawn: the room (or its stand-in table on the desktop), the hands, and the journal.
    void buildMenuUi(const Game& g);
    void journalPage(const Game& g, JPage page, int side, const Pose& f, float a, const std::vector<JLine>* live);
    void drawMenuScene(const Game& g, const mat4& tableM);
    void buildCreatureNoteUi(const Game& g);   // renderer_note.cpp: a Nuvlet's name tag and its journal page
    // The cozy room (renderer_room.cpp; game/game_room.cpp; docs/ux/2026-11-22_vr_room): painted walls, the harbour town
    // through the window, rain on the glass, two lanterns, Kuro on the sill. Drawn in place of the plain floor while
    // the game shows it (Game::roomShown) and there is no passthrough.
    bool loadNtx(const char* path, GLuint& tex, bool repeat);
    void loadRoom();
    void buildRoom(const Game& g, float floorY);
    void drawRoom(const Game& g, const mat4& tableM, float night);
    void buildRoomUi(const Game& g);
    Program room_;
    GLint roomLightPos_ = -1, roomLightCol_ = -1;
    GLuint roomTex_[8] = {};
    bool roomLoaded_ = false;
    GLuint roomVao_ = 0, roomVbo_ = 0, roomIbo_ = 0;
    struct RoomRange { int first = 0, count = 0; } roomRange_[9];   // each painting's quads, then the glass
    GpuMesh roomWood_, roomLantern_, roomLanternGlass_, catBody_, catHead_, catEye_, catTail_, catMouth_, sillPot_[2];
    float roomBuiltW_ = -1, roomBuiltD_ = -1, roomBuiltFloor_ = 1e9f;
    vec2 cardText(const Pose& frame, const std::string& text, float lineH, bool wide, float alpha = 1);   // returns the card's size
    mat4 creatureMatrix(const Visitor& v, const CreatureAsset& a) const;
    GpuMesh decorMesh_[kDecorBuckets][kDecorDraws];   // [kind][draw]: see game/world.h
    GLuint instVbo_ = 0;
    size_t instCapacity_ = 0;
    int bucketStart_[kDecorBuckets][kDecorDraws] = {}, bucketCount_[kDecorBuckets][kDecorDraws] = {};
    int worldVersion_ = -1;
    const World* worldSeen_ = nullptr;
    std::vector<float> instData_;
    std::string textCached_;
    int curView_ = 0;
    std::vector<uint16_t> staging_;
    std::vector<uint8_t> flowStaging_, matStaging_;
    struct PartGpu { float x, y, z, size, vx, vy, vz, blur; uint8_t r, g, b, a; };
    std::vector<PartGpu> partData_;
    float floorY_ = 0;
    float boxW_ = 0, boxD_ = 0;
public:
    // Rough triangle count of the last frame's main pass (heightfield, water band, tufts, plants).
    int statTris = 0, statTufts = 0;
    // Skinned creatures, per frame (the *Last values are the frame just finished): CPU time spent posing and
    // submitting them, draw calls and triangles over every pass (shadow, each eye, spirits).
    float statSkinMs = 0, statSkinMsLast = 0;
    int statSkinDraws = 0, statSkinDrawsLast = 0, statSkinTris = 0, statSkinTrisLast = 0;
    int statSkinLod[3] = {0, 0, 0};   // how many creatures were drawn at each LOD this frame
    // The crowd's cost in more detail (this frame; the *Last values, the frame just finished): poses worked out from the
    // clips (creatures only, not the world kit), palette rows uploaded, triangles in the eye passes and in the shadow
    // map, creatures culled from the eye passes, and creatures that cast a blob instead of their body.
    int statSkinPoses = 0, statSkinRows = 0, statSkinCulled = 0, statSkinBlobs = 0, statSkinDemoted = 0;   // demoted: by the triangle budget
    float statSkinPoseMs = 0;   // of statSkinMs, the time spent posing (clips sampled, palettes built and blended)
    int statSkinEyeTris = 0, statSkinEyeTrisLast = 0, statSkinShadowTris = 0, statSkinShadowTrisLast = 0;
    int skinLod = -1;                 // -1: by distance; 0..2: every creature at this LOD (for timing)
    int mistSheets = 3;               // sheets of ground mist (0: none)
    int skinFast = 1;                 // 1: grain baked into the texture, ambient/lantern/shadow position per vertex;
                                      // 0: everything per pixel (to compare looks and cost)
    float skinLodNear = 0.28f, skinLodFar = 0.85f;   // metres from the eye: closer than near = LOD 0, beyond far = LOD 2
    // Crowd savings (2026-11-16), each with a switch so its cost can be timed (headset: debug properties, desktop: flags).
    // Film (the store trailer, desktop only): what not to draw. 1 hint, 2 signs, 4 Kuro's card, 8 XP, 16 name tags,
    // 32 banner, 64 ghost hand, 128 basket/buttons/shelf/notes, 256 cards, 512 residents' paper lanterns, 1024 cursors.
    int filmClean = 0;
    // Toon look (2026-11-24, an experiment; desktop): the creatures' light in bands, cleaner textures and normals, an
    // ink line. Set before creatures load (normals and textures are reworked when a creature is uploaded).
    int toonLight = 0;          // 0 the clay look as shipped, 1 two bands, 2 three bands
    int toonNormals = 0;        // 1: smooth normals (welded across seams, then averaged with their neighbours)
    int toonTexture = 0;        // 1: edge-preserving smoothing of the texture (bilateral), 2: flatter (Kuwahara)
    float toonOutline = 0.f;    // ink line width as a fraction of the distance to the eye (0: none; ~0.0009 is ~2.5 px)
    std::string toonDump;       // a folder: write each creature's texture before and after (PPM)
    int skinCull = 1;          // 1: a creature outside both eyes' view is not drawn there, and not posed at all unless its
                               //    shadow can fall in view; 0: every creature drawn and casting (as before)
    float skinBlobFrom = 0.85f;   // this far or further (metres over size, as skinLodFar) a creature casts a blob into the
                               //    shadow map instead of its body; 0: every creature casts its body
    int skinAnimRate = 1;      // 1: creatures at LOD 1 posed from their clips every 2nd frame, LOD 2 every 3rd, blending in
                               //    between; 0: every creature every frame
    int skinTriBudget = 200;   // thousand triangles: when the creatures in view are over it, the furthest go down a LOD; 0: off
    int skinTwoWeights = 1;    // 1: LOD 2 skinned with its two heaviest bone weights; 0: up to four
    struct CrowdSwitches { int cull; float blobFrom; int animRate, triBudget, twoWeights; };
    CrowdSwitches crowdSwitches() const { return {skinCull, skinBlobFrom, skinAnimRate, skinTriBudget, skinTwoWeights}; }
    void setCrowdSwitches(const CrowdSwitches& c) {
        skinCull = c.cull; skinBlobFrom = c.blobFrom; skinAnimRate = c.animRate; skinTriBudget = c.triBudget; skinTwoWeights = c.twoWeights;
        shadowKey_ = -1;   // the shadow map follows at once (it is otherwise kept while nothing moves)
    }
private:
    bool envDirty_ = true;
    bool shadowLive_ = false;
    mat4 simToWorld_;
};
