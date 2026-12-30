// The cozy room, drawn (2026-11-22, docs/ux/2026-11-22_vr_room, option A: the workroom at Lantern Games; the layout and
// Kuro's behaviour are in game/game_room.cpp). With passthrough off, the table stands in the workroom behind Lantern
// Games: four painted walls, a painted floor and ceiling, a window behind the garden with the harbour town painted
// beyond it (by day and by night, crossfaded by the hour), rain on the glass and tiny letters and numbers sliding down
// it, two lanterns hanging either side of the window, and Kuro lying on the sill. The paintings (art/room/src, made with
// Codex image gen) are ETC2 textures (tools/make_room_art.py); the window's frame and sill, the lanterns and Kuro are
// meshes, lit like the table.
#include <algorithm>
#include <cmath>
#include <cstring>
#include "core/assets.h"
#include "core/log.h"
#include "game/creature_asset.h"
#include "render/renderer.h"
#include "render/shaders.h"

namespace {
const char* const kRoomFiles[Renderer::RtCount] = {"world/room_wall_far.ntx", "world/room_wall_back.ntx", "world/room_wall_left.ntx",
                                                   "world/room_wall_right.ntx", "world/room_floor.ntx", "world/room_ceiling.ntx",
                                                   "world/room_town_day.ntx", "world/room_town_night.ntx"};
struct RV { float x, y, z, u, v; };
void rquad(std::vector<RV>& vs, std::vector<uint32_t>& is, vec3 a, vec3 b, vec3 c, vec3 d, vec2 ta, vec2 tb, vec2 tc, vec2 td) {
    const uint32_t o = uint32_t(vs.size());
    vs.push_back({a.x, a.y, a.z, ta.x, ta.y});
    vs.push_back({b.x, b.y, b.z, tb.x, tb.y});
    vs.push_back({c.x, c.y, c.z, tc.x, tc.y});
    vs.push_back({d.x, d.y, d.z, td.x, td.y});
    is.insert(is.end(), {o, o + 1, o + 2, o, o + 2, o + 3});
}
vec3 lerp3(vec3 a, vec3 b, float t) { return a + (b - a) * clampf(t, 0.f, 1.f); }
UiStyle tint(vec4 c, float a) { UiStyle s; s.colour = {c.x, c.y, c.z, c.w * a}; return s; }
const float kCeil = 2.55f;            // the ceiling, over the floor
const float kTownBack = 6.0f;         // the town painting, behind the window wall
// The two lanterns either side of the window and the shop's doorway behind the player (table frame).
vec3 lanternAt(const Game::RoomLayout& r, int k) { return r.lantern[k]; }
const float kLanternScale = 2.0f;
}  // namespace

bool Renderer::loadNtx(const char* path, GLuint& tex, bool repeat) {
    std::vector<uint8_t> b;
    if (!loadAsset(path, b) || b.size() < 12 || std::memcmp(b.data(), "NTX1", 4) != 0) return false;
    uint32_t fmt = 0, levels = 0;
    std::memcpy(&fmt, &b[4], 4);
    std::memcpy(&levels, &b[8], 4);
    if (fmt != 1 || levels == 0 || levels > 16) return false;
    struct Lv { uint32_t w, h, n; const uint8_t* d; };
    std::vector<Lv> ls;
    size_t o = 12;
    for (uint32_t l = 0; l < levels; ++l) {
        if (o + 12 > b.size()) return false;
        Lv x{};
        std::memcpy(&x.w, &b[o], 4);
        std::memcpy(&x.h, &b[o + 4], 4);
        std::memcpy(&x.n, &b[o + 8], 4);
        o += 12;
        if (o + x.n > b.size()) return false;
        x.d = &b[o];
        o += x.n;
        ls.push_back(x);
    }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    bool compressed = etc2Ok_;
    while (glGetError() != GL_NO_ERROR) {}
    for (size_t l = 0; l < ls.size() && compressed; ++l) {
        glCompressedTexImage2D(GL_TEXTURE_2D, GLint(l), GL_COMPRESSED_SRGB8_ETC2, GLsizei(ls[l].w), GLsizei(ls[l].h), 0, GLsizei(ls[l].n), ls[l].d);
        if (glGetError() != GL_NO_ERROR) compressed = false;
    }
    if (!compressed) {   // a desktop GL without ETC2: unpacked on the CPU
        std::vector<uint8_t> rgba;
        for (size_t l = 0; l < ls.size(); ++l) {
            rgba.resize(size_t(ls[l].w) * ls[l].h * 4);
            etc1DecodeRGBA(ls[l].d, int(ls[l].w), int(ls[l].h), rgba.data());
            glTexImage2D(GL_TEXTURE_2D, GLint(l), GL_SRGB8_ALPHA8, GLsizei(ls[l].w), GLsizei(ls[l].h), 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        }
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(ls.size()) - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

void Renderer::loadRoom() {
    room_ = build(shaders::kRoomVS, shaders::kRoomFS, "room");
    roomLightPos_ = glGetUniformLocation(room_.id, "uRoomLight");
    roomLightCol_ = glGetUniformLocation(room_.id, "uRoomLightCol");
    int got = 0;
    for (int k = 0; k < RtCount; ++k) got += loadNtx(kRoomFiles[k], roomTex_[k], k == RtFloor || k == RtCeil) ? 1 : 0;
    roomLoaded_ = got == RtCount && room_.id;
    catBody_ = upload(makeSillCatBody());
    catHead_ = upload(makeSillCatHead());
    catEye_ = upload(makeSillCatEye());
    catTail_ = upload(makeSillCatTailHang());
    catMouth_ = upload(makeSillCatMouth());
    sillPot_[0] = upload(makeSillPot(0));
    sillPot_[1] = upload(makeSillPot(1));
    roomLanternGlass_ = upload(makeHangingLanternGlass());
    LOGI("Room: %d of %d paintings%s", got, int(RtCount), roomLoaded_ ? "" : " (the plain floor stands in)");
}

void Renderer::buildRoom(const Game& g, float fy) {
    const Game::RoomLayout r = g.roomLayout();
    roomBuiltW_ = r.tw;
    roomBuiltD_ = r.td;
    roomBuiltFloor_ = fy;
    const float cy = fy + kCeil, H = kCeil;
    const float hw = r.hw, zf = r.zFar, zb = r.zBack, wh = r.winHalf, wb = r.winB, wt = r.winT;
    std::vector<RV> vs;
    std::vector<uint32_t> is;
    auto start = [&](int k) { roomRange_[k].first = int(is.size()); };
    auto end = [&](int k) { roomRange_[k].count = int(is.size()) - roomRange_[k].first; };
    // The window wall, around the window: u across from the left, v down from the top (the painting's own way up).
    auto farUV = [&](float x, float y) { return vec2((x + hw) / (2 * hw), (cy - y) / H); };
    auto farQuad = [&](float x0, float x1, float y0, float y1) {
        rquad(vs, is, {x0, y0, zf}, {x1, y0, zf}, {x1, y1, zf}, {x0, y1, zf}, farUV(x0, y0), farUV(x1, y0), farUV(x1, y1), farUV(x0, y1));
    };
    start(RtFar);
    farQuad(-hw, -wh, fy, cy);
    farQuad(wh, hw, fy, cy);
    farQuad(-wh, wh, fy, wb);
    farQuad(-wh, wh, wt, cy);
    end(RtFar);
    // The wall behind the player (seen facing +z: its left is +x).
    start(RtBack);
    rquad(vs, is, {hw, fy, zb}, {-hw, fy, zb}, {-hw, cy, zb}, {hw, cy, zb}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
    end(RtBack);
    // The side walls (the left one seen facing -x: its left is the back; the right one facing +x: its left is the window).
    start(RtLeft);
    rquad(vs, is, {-hw, fy, zb}, {-hw, fy, zf}, {-hw, cy, zf}, {-hw, cy, zb}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
    end(RtLeft);
    start(RtRight);
    rquad(vs, is, {hw, fy, zf}, {hw, fy, zb}, {hw, cy, zb}, {hw, cy, zf}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
    end(RtRight);
    // Floor and ceiling: the boards repeat every 1.3 m.
    const float rep = 1.3f;
    start(RtFloor);
    rquad(vs, is, {-hw, fy, zb}, {hw, fy, zb}, {hw, fy, zf}, {-hw, fy, zf}, {-hw / rep, zb / rep}, {hw / rep, zb / rep}, {hw / rep, zf / rep}, {-hw / rep, zf / rep});
    end(RtFloor);
    start(RtCeil);
    rquad(vs, is, {-hw, cy, zf}, {hw, cy, zf}, {hw, cy, zb}, {-hw, cy, zb}, {-hw / rep, zf / rep}, {hw / rep, zf / rep}, {hw / rep, zb / rep}, {-hw / rep, zb / rep});
    end(RtCeil);
    // The town, far beyond the window, sized so that its whole width (the bridge, the pier, the town on its hill) fits
    // the window from the seat, its waterline a little under the eyes; its sky carried on above it and its water below
    // (the painting's own top and bottom rows, blurred), so that no edge shows through the window.
    const float tz = zf - kTownBack, tw = 10.7f, th = tw * 9.f / 16.f, eye = r.top + 0.47f;
    const float tTop = eye - 0.38f + 0.62f * th, tBot = tTop - th;
    start(RtTownDay);
    rquad(vs, is, {-tw * 0.5f, tBot, tz}, {tw * 0.5f, tBot, tz}, {tw * 0.5f, tTop, tz}, {-tw * 0.5f, tTop, tz}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
    end(RtTownDay);
    start(RtTownNight);   // (its range: the sky above and the water below)
    rquad(vs, is, {-tw * 0.5f, tTop, tz}, {tw * 0.5f, tTop, tz}, {tw * 0.5f, tTop + 5.f, tz}, {-tw * 0.5f, tTop + 5.f, tz}, {0, 0.002f}, {1, 0.002f}, {1, 0}, {0, 0});
    rquad(vs, is, {-tw * 0.5f, tBot - 4.f, tz}, {tw * 0.5f, tBot - 4.f, tz}, {tw * 0.5f, tBot, tz}, {-tw * 0.5f, tBot, tz}, {0, 1}, {1, 1}, {1, 0.998f}, {0, 0.998f});
    end(RtTownNight);
    // The glass, in the middle of the window's depth; its uv is metres from the window's bottom left (the rain).
    const float gz = zf - 0.065f;
    start(RtCount);
    rquad(vs, is, {-wh, wb, gz}, {wh, wb, gz}, {wh, wt, gz}, {-wh, wt, gz}, {0, 0}, {2 * wh, 0}, {2 * wh, wt - wb}, {0, wt - wb});
    end(RtCount);
    if (!roomVao_) {
        glGenVertexArrays(1, &roomVao_);
        glGenBuffers(1, &roomVbo_);
        glGenBuffers(1, &roomIbo_);
    }
    glBindVertexArray(roomVao_);
    glBindBuffer(GL_ARRAY_BUFFER, roomVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vs.size() * sizeof(RV)), vs.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, roomIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(is.size() * sizeof(uint32_t)), is.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(RV), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(RV), (void*)12);
    glBindVertexArray(0);

    // The window's wood: its jambs and head (the wall's thickness), a casing on the room's side, the mullions that make
    // six panes, the deep sill and the apron under it.
    MeshData w;
    const Rgba wood = rgb(0.25f, 0.19f, 0.15f), woodLight = rgb(0.31f, 0.24f, 0.18f), woodDark = rgb(0.18f, 0.14f, 0.11f);
    const float zo = zf - 0.16f;   // the wall's outside face
    appendBox(w, {-wh - 0.06f, wb, zo}, {-wh, wt, zf + 0.01f}, wood);
    appendBox(w, {wh, wb, zo}, {wh + 0.06f, wt, zf + 0.01f}, wood);
    appendBox(w, {-wh - 0.06f, wt, zo}, {wh + 0.06f, wt + 0.06f, zf + 0.01f}, wood);
    appendBox(w, {-wh - 0.13f, wb - 0.02f, zf}, {-wh - 0.05f, wt + 0.13f, zf + 0.03f}, woodDark);   // the casing
    appendBox(w, {wh + 0.05f, wb - 0.02f, zf}, {wh + 0.13f, wt + 0.13f, zf + 0.03f}, woodDark);
    appendBox(w, {-wh - 0.13f, wt + 0.05f, zf}, {wh + 0.13f, wt + 0.14f, zf + 0.03f}, woodDark);
    for (float sx : {-1.f, 1.f}) appendBox(w, {sx * wh / 3.f - 0.018f, wb, gz - 0.025f}, {sx * wh / 3.f + 0.018f, wt, gz + 0.025f}, wood);
    const float ym = wb + 0.55f * (wt - wb);
    appendBox(w, {-wh, ym - 0.018f, gz - 0.025f}, {wh, ym + 0.018f, gz + 0.025f}, wood);
    appendBox(w, {-wh - 0.16f, wb - 0.055f, zo - 0.02f}, {wh + 0.16f, wb, zf + r.sillDepth}, woodLight);   // the sill
    appendBox(w, {-wh - 0.10f, wb - 0.17f, zf}, {wh + 0.10f, wb - 0.055f, zf + 0.025f}, woodDark);       // the apron
    release(roomWood_);
    roomWood_ = upload(w);
    // The lanterns hang from the ceiling.
    release(roomLantern_);
    roomLantern_ = upload(makeHangingLantern(std::max(0.2f, (cy - lanternAt(r, 0).y) / kLanternScale - 0.104f)));
    LOGI("Room: built for a %.2f x %.2f m table (room %.1f x %.1f m, window %.2f m wide)", r.tw, r.td, 2 * hw, zb - zf, 2 * wh);
}

void Renderer::drawRoom(const Game& g, const mat4& tableM, float night) {
    const Game::RoomLayout r = g.roomLayout();
    const float on = smoothstep(0.f, 1.f, g.roomAppear);
    const vec4 noTint(0, 0, 0, 0);
    // The room's own light: the rainy afternoon it is painted in, dimmer and bluer by night, a little dimmer under heavy
    // cloud; the lanterns pool warm on the walls, much more so at night, and the shop's doorway glows behind the player.
    vec3 light = lerp3(vec3(0.97f, 0.98f, 1.0f), vec3(0.20f, 0.20f, 0.26f), night) * (1.f - 0.12f * g.weather.overcast * (1.f - night)) * on;
    const float lamp = (0.25f + 1.25f * lanternLit_) * on;
    float lp[12], lc[12];
    for (int k = 0; k < 3; ++k) {
        const vec3 p = k < 2 ? g.tablePose.transform(lanternAt(r, k)) : g.tablePose.transform({0.f, r.top + 0.55f, r.zBack - 0.10f});
        const vec3 c = k < 2 ? vec3(1.0f, 0.62f, 0.28f) * (0.85f * lamp) : vec3(1.0f, 0.70f, 0.40f) * (0.45f * lamp);
        lp[k * 4] = p.x; lp[k * 4 + 1] = p.y; lp[k * 4 + 2] = p.z; lp[k * 4 + 3] = k < 2 ? 2.1f : 1.9f;
        lc[k * 4] = c.x; lc[k * 4 + 1] = c.y; lc[k * 4 + 2] = c.z; lc[k * 4 + 3] = 0;
    }
    use(room_);
    glUniformMatrix4fv(room_.model, 1, GL_FALSE, tableM.m);
    glUniform4fv(roomLightPos_, 3, lp);
    glUniform4fv(roomLightCol_, 3, lc);
    glUniform4f(room_.tint, light.x, light.y, light.z, 1);
    glBindVertexArray(roomVao_);
    auto draw = [&](int k) { glDrawElements(GL_TRIANGLES, roomRange_[k].count, GL_UNSIGNED_INT, (void*)(size_t(roomRange_[k].first) * 4)); };
    for (int k = RtFar; k <= RtCeil; ++k) {
        glActiveTexture(GL_TEXTURE9);
        glBindTexture(GL_TEXTURE_2D, roomTex_[k]);
        glUniform4f(room_.extra, 1, 0, 0, 0);
        draw(k);
    }
    // The town: its day painting, its night one over it as the night comes; lit by its own sky, not the room's lamps.
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, roomTex_[RtTownDay]);
    glActiveTexture(GL_TEXTURE11);
    glBindTexture(GL_TEXTURE_2D, roomTex_[RtTownNight]);
    glUniform4f(room_.tint, on, on, on, 1);
    glUniform4fv(roomLightCol_, 3, std::vector<float>(12, 0.f).data());
    glUniform4f(room_.extra, 1, smoothstep(0.15f, 0.85f, night), 0, 0);
    draw(RtTownDay);
    glUniform4f(room_.extra, 1, smoothstep(0.15f, 0.85f, night), 0, 4.5f);   // its edges carried on, blurred
    draw(RtTownNight);
    glActiveTexture(GL_TEXTURE0);

    // The window's wood, the lanterns and Kuro, lit like the table.
    use(mesh_);
    drawMesh(roomWood_, tableM, 0, noTint, {on, 1, 0, 0});
    for (int k = 0; k < 2; ++k) {
        const mat4 lm = tableM * mat4::translation(lanternAt(r, k)) * mat4::scaling({kLanternScale, kLanternScale, kLanternScale});
        drawMesh(roomLantern_, lm, 0, noTint, {on, 1, 0, 0});
        drawMesh(roomLanternGlass_, lm, 2, noTint, {(0.42f + 1.5f * lanternLit_) * on, 1, 0, 0});
    }
    // Two clay pots on the sill, as in the design: flowers to the left, a trailing plant at the right-hand end.
    drawMesh(sillPot_[0], tableM * mat4::translation({-r.winHalf + 0.30f, r.winB, r.zFar + 0.09f}), 0, noTint, {on, 1, 0, 0});
    drawMesh(sillPot_[1], tableM * mat4::translation({r.winHalf - 0.06f, r.winB, r.zFar + 0.08f}), 0, noTint, {on, 1, 0, 0});
    // Kuro: breathing, the end of his tail swaying over the sill's edge, his head resting turned to the room; looked at,
    // he looks back (and blinks slowly); now and then he washes. (The stand-in: with his model in, his 3D body lies here,
    // drawn with the creatures.)
    if (!g.kuroModelShown()) {
        const Game::SillCat& c = g.sillCat;
        const Pose base = g.tablePose * Pose{r.kuro, quat::axisAngle({0, 1, 0}, -kPi * 0.5f)};
        const float breathe = 1.f + 0.012f * std::sin(float(g.time) * 1.7f);
        const mat4 bm = mat4::fromPose(base);
        drawMesh(catBody_, bm * mat4::scaling({1.f, breathe, 1.f}), 0, noTint, {on, 1, 0.03f * on, 0});
        drawMesh(catTail_, bm * mat4::translation({0.112f, 0.004f, -0.055f}) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, 0.18f * std::sin(float(g.time) * 0.9f))}),
                 0, noTint, {on, 1, 0.03f * on, 0});
        const vec3 neck = {0.f, 0.128f * breathe, 0.118f};
        const vec3 eye = base.inverseTransform(g.headNow.p) - neck;
        const float lookYaw = clampf(std::atan2(eye.x, eye.z), -0.35f, 1.65f);
        const float lookPitch = clampf(std::atan2(eye.y, std::sqrt(eye.x * eye.x + eye.z * eye.z)), -0.45f, 0.55f);
        const float groom = c.groom > 0 ? std::min(1.f, std::min(c.groom, 3.5f - c.groom) * 3.f) : 0.f;
        float yaw = 0.95f + (lookYaw - 0.95f) * c.look, pitch = -0.12f + (lookPitch + 0.12f) * c.look;
        yaw += (0.35f - yaw) * groom;
        pitch += (-0.62f + 0.08f * std::sin(float(g.time) * 8.f) - pitch) * groom;
        // Talking: his voice nods his head a little with the words and opens his mouth (Game::KuroGuide::mouth).
        const float mo = g.kuro.mouth;
        pitch += 0.06f * mo;
        const mat4 hm = bm * mat4::translation(neck) * mat4::fromPose({vec3(0, 0, 0), quat::axisAngle({0, 1, 0}, yaw) * quat::axisAngle({1, 0, 0}, -pitch)});
        drawMesh(catHead_, hm, 0, noTint, {on, 1, 0.03f * on, 0});
        const float lid = std::max(0.08f, 1.f - 0.92f * std::max(c.blink, groom));
        for (float sx : {-1.f, 1.f})
            drawMesh(catEye_, hm * mat4::translation({sx * 0.030f, 0.042f, 0.086f}) * mat4::scaling({1.f, lid, 1.f}), 2, noTint, {0.85f * on, 1, 0, 0});
        if (mo > 0.02f)
            drawMesh(catMouth_, hm * mat4::translation({0.f, 0.0015f - 0.004f * mo, 0.1045f}) * mat4::scaling({1.f, 0.15f + 0.95f * mo, 1.f}), 0, noTint, {on, 1, 0, 0});
    }

    // Last, the glass: rain over the town (premultiplied, nothing written to depth).
    use(room_);
    glUniformMatrix4fv(room_.model, 1, GL_FALSE, tableM.m);
    const vec3 gt = lerp3(vec3(0.95f, 0.97f, 1.0f), vec3(0.42f, 0.36f, 0.34f), night) * on;   // at night the drops catch the lamps
    glUniform4f(room_.tint, gt.x, gt.y, gt.z, 1);
    glUniform4f(room_.extra, 1, 0, 1, 0);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDepthMask(GL_FALSE);
    glBindVertexArray(roomVao_);
    draw(RtCount);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void Renderer::buildRoomUi(const Game& g) {
    if (opt_.passthrough || !roomLoaded_ || !g.roomShown() || g.roomAppear <= 0.01f) return;
    UiBatch& b = uiBatch_;
    const Game::RoomLayout r = g.roomLayout();
    const float on = smoothstep(0.f, 1.f, g.roomAppear);
    // The Hollow's rain: tiny letters and numbers sliding down the glass, each its own pace, a new one at the top as one
    // reaches the bottom.
    static const char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    const float zGlass = r.zFar - 0.065f + 0.006f, H = r.winT - r.winB - 0.08f;
    for (int i = 0; i < 30; ++i) {
        const float u = std::fmod(0.137f + 0.618034f * float(i), 1.f);
        const float x = -r.winHalf + 0.05f + u * (2.f * r.winHalf - 0.10f);
        if (std::fabs(std::fabs(x) - r.winHalf / 3.f) < 0.03f) continue;   // not on a mullion
        const float sp = 0.010f + 0.014f * std::fmod(0.31f + 0.7548f * float(i), 1.f);
        const float cyc = (float(g.time) * sp + std::fmod(0.53f * float(i), 1.f) * H) / H;
        const int lap = int(std::floor(cyc));
        const float f = cyc - float(lap);
        const float y = r.winT - 0.04f - f * H;
        const char ch = kChars[unsigned(i * 7 + lap * 13) % 36u];
        const float a = on * 0.62f * std::min(1.f, f * 10.f) * std::min(1.f, (1.f - f) * 10.f);
        const Pose p{g.tablePose.transform({x, y, zGlass}), g.tablePose.q};
        b.sprite(p, "glow", {0, 0}, 0.034f, tint({0.70f, 0.80f, 0.92f, 1}, a * 0.45f), -0.0004f);   // the drop it is in
        b.text(p, std::string(1, ch), {0, 0}, 0.022f, tint({0.84f, 0.92f, 1.0f, 1}, a), 0, 0.f, 0.f);
    }
    // The lanterns' light.
    for (int k = 0; k < 2; ++k) {
        const Pose p{g.tablePose.transform(lanternAt(r, k)), g.tablePose.q};
        b.sprite(p, "glow", {0, 0}, 0.52f, tint({1.0f, 0.74f, 0.38f, 1}, (0.32f + 0.40f * lanternLit_) * on), 0.f);
    }
}
