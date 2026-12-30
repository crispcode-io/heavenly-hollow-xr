#include "game/demo.h"
#include "game/meshes.h"
#include "core/log.h"

quat quatFromBasis(const vec3& r, const vec3& u, const vec3& b) {
    // Columns r, u, b of a rotation matrix.
    float m00 = r.x, m11 = u.y, m22 = b.z, tr = m00 + m11 + m22;
    quat q;
    if (tr > 0) {
        float s = std::sqrt(tr + 1) * 2;
        q = {(u.z - b.y) / s, (b.x - r.z) / s, (r.y - u.x) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1 + m00 - m11 - m22) * 2;
        q = {0.25f * s, (u.x + r.y) / s, (b.x + r.z) / s, (u.z - b.y) / s};
    } else if (m11 > m22) {
        float s = std::sqrt(1 + m11 - m00 - m22) * 2;
        q = {(u.x + r.y) / s, 0.25f * s, (b.y + u.z) / s, (b.x - r.z) / s};
    } else {
        float s = std::sqrt(1 + m22 - m00 - m11) * 2;
        q = {(b.x + r.z) / s, (b.y + u.z) / s, 0.25f * s, (r.y - u.x) / s};
    }
    return normalize(q);
}
quat lookRotation(vec3 fwd) {
    vec3 f = normalize(fwd);
    vec3 r = normalize(cross(f, vec3(0, 1, 0)));
    if (length(r) < 1e-4f) r = {1, 0, 0};
    vec3 u = cross(r, f);
    return quatFromBasis(r, u, -f);
}

// ---- desktop "hand" that drives the game like a controller would ----
void HandDriver::drive(Game& g, int tool, Mode mode, vec3 targetSim, float camYaw) {
    using namespace ToolGeo;
    hand.valid = true;
    hand.aimValid = false;
    hand.use = 0;
    if (tool != heldTool) {
        // Release, then reach for the new tool and squeeze.
        if (heldTool != 0 && grabStage == 0) { hand.grab = 0; grabStage = 1; return; }
        if (tool == 0) { heldTool = 0; grabStage = 0; hand.grab = 0; }
        else {
            const Tool& t = g.tools[tool - 1];
            hand.grip = t.pose;
            if (tool == 2) { hand.aimValid = true; hand.aim = t.pose; }
            if (grabStage < 2) { hand.grab = 0; grabStage = 2; return; }
            hand.grab = 1;
            heldTool = tool;
            grabStage = 0;
            return;
        }
    }
    quat yaw = quat::axisAngle({0, 1, 0}, camYaw);
    float surf = g.sim.surfaceAt(clampf(targetSim.x, 0, g.sim.width()), clampf(targetSim.z, 0, g.sim.depth()));
    if (mode != Plunge) plunging = false;
    if (tool == 1) {
        float pitch = 0.05f, roll = 0, y = surf + 0.06f;
        if (mode == Dig) { pitch = -0.45f; y = std::max(0.004f, surf - 0.016f); }
        if (mode == Plunge) {
            if (!plunging) { plunging = true; plungeY = g.sim.sandAt(targetSim.x, targetSim.z) - 0.020f; }
            pitch = -0.45f;
            y = plungeY;
        }
        if (mode == Pour) { roll = 2.3f; y = surf + 0.10f; }
        // Partial tilt: a slow, even stream (the same flow whether the scoop starts to pour at 30 degrees or, as before 2026-11-17, at 66).
        if (mode == PourLine) { roll = g.acts.pourDeg > 0 ? (g.acts.pourDeg + 22.6f) * kPi / 180.f : 1.45f; y = surf + 0.07f; }
        quat q = yaw * quat::axisAngle({1, 0, 0}, pitch) * quat::axisAngle({0, 0, 1}, roll);
        vec3 c = {0, kBowlYc - kBowlR * 0.5f, 0.5f * (kBowlBack + kBowlFront)};
        vec3 T = g.simToWorld({targetSim.x, y, targetSim.z});
        Pose tool = {T - g.boxPose.q.rotate(q.rotate(c)), g.boxPose.q * q};
        hand.grip = tool * Pose{vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, 0.6f)};
        hand.grab = 1;
    } else if (tool == 3) {
        // Bucket: upright and pushed in to fill it; turned over and lowered to stamp a tower.
        quat q = yaw;
        float y = surf + 0.05f;
        if (mode == Dig) y = surf + kBucketH - kBucketRimY - 0.022f;
        if (mode == Stamp) { q = yaw * quat::axisAngle({0, 0, 1}, kPi); y = surf + kBucketRimY - 0.002f; }
        if (mode == Carry && g.tools[2].load > 0) q = yaw * quat::axisAngle({0, 0, 1}, kPi), y = surf + 0.06f;
        Pose tool = {g.simToWorld({targetSim.x, y, targetSim.z}), g.boxPose.q * q};
        hand.grip = tool * Pose{vec3(0, -0.005f, -0.045f), quat()}.inverse();
        hand.grab = 1;
    } else if (tool == 5) {
        // Seed pouch: mouth a few centimetres over the target; trigger to drop.
        g.tools[4].species = mode == SowGrass ? int(SeedKind::Grass) : int(SeedKind::Sunbell);
        quat q = yaw * quat::axisAngle({1, 0, 0}, -1.25f);
        vec3 mouth = q.rotate({0, 0.05f, 0});
        Pose tool = {g.simToWorld({targetSim.x - mouth.x, surf + 0.04f - mouth.y, targetSim.z - mouth.z}), g.boxPose.q * q};
        hand.grip = tool * Pose{vec3(0, -0.01f, -0.03f), quat::axisAngle({1, 0, 0}, -1.25f)}.inverse();
        hand.grab = 1;
        hand.use = (mode == Sow || mode == SowGrass) ? 1.f : 0.f;
    } else if (tool == 4) {
        // Rake: tines in the sand while digging, lifted otherwise.
        float y = mode == Dig ? surf - kRakeTineY - 0.0025f : surf + 0.05f;
        quat q = yaw * quat::axisAngle({1, 0, 0}, 0.0f);
        vec3 headOff = q.rotate({0, 0, kRakeHeadZ});
        Pose tool = {g.simToWorld({targetSim.x - headOff.x, y, targetSim.z - headOff.z}), g.boxPose.q * q};
        hand.grip = tool * Pose{vec3(0, 0, 0), quat::axisAngle({1, 0, 0}, -0.6f)}.inverse();
        hand.grab = 1;
    } else if (tool == 2) {
        vec3 T = g.simToWorld({targetSim.x, surf, targetSim.z});
        vec3 back = yaw.rotate({0, 0, 1});
        vec3 side = yaw.rotate({1, 0, 0});
        vec3 P = T + vec3(0, 0.16f, 0) + g.boxPose.q.rotate(back * 0.05f + side * 0.13f);
        quat q = lookRotation(T - P);
        hand.aimValid = true;
        hand.aim = {P - q.rotate(kNozzle), q};
        hand.grip = hand.aim;
        hand.grab = 1;
        hand.use = mode == Jet ? 1.0f : (mode == Mist ? 0.35f : 0.f);
    } else if (mode == Poke) {
        // Fingertip (the controller's aim tip) pushed 12 mm into the ground, trigger held.
        hand.aimValid = true;
        hand.aim = {g.simToWorld({targetSim.x, surf - 0.004f, targetSim.z}), quat()};
        hand.grip = {hand.aim.p + vec3(0, 0.03f, 0.05f), quat()};
        hand.grab = 0;
        hand.use = 1;
    } else {
        float y = mode == Push ? std::max(0.02f, surf + 0.012f - 0.02f) : surf + 0.08f;
        hand.grip = {g.simToWorld({targetSim.x, y + 0.012f, targetSim.z}), quat()};
        hand.grab = 0;
    }
}


std::vector<Seg> demoSegments() {
    return {
        {0, 15, 1, Carry, .25f, .30f, .25f, .30f},
        {15, 145, 1, Dig, .10f, .30f, .62f, .30f},
        {145, 175, 1, Carry, .62f, .30f, .30f, .68f},
        {175, 270, 1, Pour, .30f, .68f, .30f, .68f},
        {270, 290, 2, Carry, .75f, .62f, .75f, .62f},
        {290, 500, 2, Mist, .66f, .58f, .90f, .66f},
        {500, 520, 1, Carry, .70f, .60f, .70f, .60f},
        {520, 600, 1, Dig, .66f, .60f, .90f, .60f},
        {600, 630, 1, Carry, .90f, .60f, .52f, .80f},
        {630, 720, 1, Pour, .52f, .80f, .52f, .80f},
        {720, 740, 1, Carry, .52f, .80f, .70f, .62f},
        {740, 810, 1, Dig, .64f, .62f, .90f, .64f},
        {810, 840, 1, Carry, .90f, .64f, .52f, .80f},
        {840, 930, 1, Pour, .52f, .80f, .52f, .80f},
        {930, 950, 2, Carry, .30f, .55f, .30f, .55f},
        {950, 1200, 2, Jet, .26f, .66f, .36f, .66f},
        {1200, 1600, 0, Idle, .5f, .2f, .5f, .2f},
    };
}

bool demoStep(Game& g, HandDriver& driver, const std::vector<Seg>& segs, int frame, float camYaw) {
    if (segs.empty() || frame >= segs.back().f1) return false;
    const Seg* s = &segs.back();
    for (const Seg& sg : segs)
        if (frame >= sg.f0 && frame < sg.f1) { s = &sg; break; }
    float t = s->f1 > s->f0 ? clampf(float(frame - s->f0) / (s->f1 - s->f0), 0, 1) : 0;
    vec3 target = {lerpf(s->ax, s->bx, t) * Game::kW, 0, lerpf(s->az, s->bz, t) * Game::kD};
    driver.drive(g, s->tool, s->mode, target, camYaw);
    return true;
}

std::vector<Seg> castleSegments() {
    std::vector<Seg> s;
    int f = 0;
    auto add = [&](int frames, int tool, Mode m, float ax, float az, float bx, float bz) {
        s.push_back({f, f + frames, tool, m, ax, az, bx, bz});
        f += frames;
    };
    const float towers[4][2] = {{0.40f, 0.74f}, {0.56f, 0.74f}, {0.40f, 0.88f}, {0.56f, 0.88f}};
    for (int k = 0; k < 4; ++k) {
        float dx = 0.26f + 0.14f * k, dz = 0.64f;
        add(20, 3, Carry, dx, dz, dx, dz);
        add(24, 3, Dig, dx, dz, dx + 0.02f, dz);
        add(30, 3, Carry, dx + 0.02f, dz, towers[k][0], towers[k][1]);
        add(14, 3, Stamp, towers[k][0], towers[k][1], towers[k][0], towers[k][1]);
        add(10, 3, Carry, towers[k][0], towers[k][1], towers[k][0], towers[k][1]);
    }
    // Put the bucket down out of the way, then rake two lines.
    add(20, 3, Carry, 0.56f, 0.88f, 0.72f, 0.80f);
    add(20, 4, Carry, 0.20f, 0.68f, 0.20f, 0.68f);
    add(90, 4, Dig, 0.20f, 0.68f, 0.34f, 0.95f);
    add(20, 4, Carry, 0.34f, 0.95f, 0.64f, 0.68f);
    add(90, 4, Dig, 0.64f, 0.68f, 0.64f, 0.95f);
    add(20, 0, Idle, 0.5f, 1.3f, 0.5f, 1.3f);
    return s;
}

std::vector<Seg> gardenSegments() {
    std::vector<Seg> s;
    int f = 0;
    auto add = [&](int frames, int tool, Mode m, float ax, float az, float bx, float bz) {
        s.push_back({f, f + frames, tool, m, ax, az, bx, bz});
        f += frames;
    };
    // The same half-second plunge into four kinds of ground (frames 20-56, 96-132, 172-208, 248-284).
    const float spots[4][2] = {{0.58f, 0.80f}, {0.70f, 0.62f}, {0.25f, 0.82f}, {0.17f, 0.20f}};   // bed, lawn, sand, snow
    for (int k = 0; k < 4; ++k) {
        add(20, 1, Carry, spots[k][0], spots[k][1], spots[k][0], spots[k][1]);
        add(36, 1, Plunge, spots[k][0], spots[k][1], spots[k][0], spots[k][1]);
        add(20, 1, Carry, spots[k][0], spots[k][1], spots[k][0], spots[k][1]);
    }
    // Empty the scoop (snow) off to the side, then dig soil from the bed to cover the seed with.
    add(60, 1, PourLine, 0.34f, 0.26f, 0.46f, 0.20f);
    add(20, 1, Carry, 0.52f, 0.78f, 0.52f, 0.78f);
    add(70, 1, Dig, 0.50f, 0.78f, 0.56f, 0.78f);
    add(20, 1, Carry, 0.56f, 0.78f, 0.66f, 0.86f);
    // Poke a hole, drop a sunbell seed in, cover it with the soil.
    add(15, 0, Idle, 0.66f, 0.80f, 0.66f, 0.80f);
    add(70, 0, Poke, 0.66f, 0.80f, 0.66f, 0.80f);
    add(15, 0, Idle, 0.66f, 0.80f, 0.66f, 0.80f);
    add(20, 5, Carry, 0.66f, 0.80f, 0.66f, 0.80f);
    add(12, 5, Sow, 0.66f, 0.80f, 0.66f, 0.80f);
    add(20, 5, Carry, 0.66f, 0.80f, 0.66f, 0.80f);
    add(20, 1, Carry, 0.66f, 0.86f, 0.66f, 0.80f);
    add(9, 1, Pour, 0.66f, 0.80f, 0.66f, 0.80f);
    add(30, 1, Carry, 0.66f, 0.80f, 0.80f, 0.92f);
    // Sprinkle grass seed along the bare bed, then water everything.
    add(20, 5, Carry, 0.46f, 0.84f, 0.46f, 0.84f);
    add(90, 5, SowGrass, 0.46f, 0.84f, 0.56f, 0.84f);
    add(20, 2, Carry, 0.50f, 0.82f, 0.50f, 0.82f);
    add(260, 2, Mist, 0.46f, 0.82f, 0.68f, 0.80f);
    add(30, 0, Idle, 0.5f, 1.3f, 0.5f, 1.3f);
    return s;
}

std::vector<Seg> tideSegments(bool defend) {
    if (!defend) return {{0, 10000, 0, Idle, .5f, .95f, .5f, .95f}};
    // Castle at (.50, .52). Moats nearer the sea, walls between the moats and the castle.
    return {
        {0, 15, 1, Carry, .30f, 0.26f, .30f, 0.26f},
        {15, 145, 1, Dig, .20f, 0.26f, .80f, 0.26f},
        {145, 170, 1, Carry, .80f, 0.26f, .76f, 0.36f},
        {170, 300, 1, PourLine, .76f, 0.36f, .24f, 0.36f},
        {300, 325, 1, Carry, .24f, 0.36f, .24f, 0.23f},
        {325, 455, 1, Dig, .24f, 0.23f, .76f, 0.23f},
        {455, 480, 1, Carry, .76f, 0.23f, .74f, 0.37f},
        {480, 610, 1, PourLine, .74f, 0.37f, .26f, 0.37f},
        {610, 635, 1, Carry, .26f, 0.37f, .28f, 0.20f},
        {635, 765, 1, Dig, .28f, 0.20f, .72f, 0.20f},
        {765, 790, 1, Carry, .72f, 0.20f, .72f, 0.38f},
        {790, 920, 1, PourLine, .72f, 0.38f, .28f, 0.38f},
        {920, 10000, 0, Idle, .5f, .95f, .5f, .95f},
    };
}

// ---- bare-hand test script ----
namespace {
struct HandKey {
    int f;
    int where;       // 0 sand at (x, z) as fractions of the plot; 1 the scoop's handle; 2 menu button 9 (MOVE); 3 the table top by the old near edge;
                     // 4 the spray bottle's neck; 5 held 20 cm over the middle of the plot; 6 the rake's handle; 7 the bucket
    int joint;       // the joint that is put on the target
    float x, z, y;   // target, and height above it (m)
    float pitch, roll;   // fingers tipped down; rolled over (pi = palm up)
    float curl[5];
    float spread;
};
const float kOpen[5] = {0, 0, 0, 0, 0};
#define POINT {0.7f, 0, 1, 1, 1}
#define CLAW {0.3f, 0.35f, 0.35f, 0.35f, 0.35f}
#define FLAT {0, 0, 0, 0, 0}
#define CUP {0.2f, 0.3f, 0.3f, 0.3f, 0.3f}
#define FIST {0.8f, 1, 1, 1, 1}
#define PINCH {0.85f, 0.62f, 0.25f, 0.25f, 0.25f}
#define NEARPINCH {0.4f, 0.35f, 0.25f, 0.25f, 0.25f}
const HandKey kHandKeys[] = {
    // Poke a hole with the index finger.
    {0, 0, HJ_IndexTip, 0.30f, 0.80f, 0.06f, 0.9f, 0, POINT, 0.1f},
    {30, 0, HJ_IndexTip, 0.30f, 0.80f, 0.06f, 0.9f, 0, POINT, 0.1f},
    {55, 0, HJ_IndexTip, 0.30f, 0.80f, -0.012f, 0.9f, 0, POINT, 0.1f},
    {75, 0, HJ_IndexTip, 0.30f, 0.80f, -0.012f, 0.9f, 0, POINT, 0.1f},
    {95, 0, HJ_IndexTip, 0.30f, 0.80f, 0.06f, 0.9f, 0, POINT, 0.1f},
    // Rake four furrows with spread fingers, toward the near edge.
    {120, 0, HJ_MiddleTip, 0.45f, 0.64f, 0.05f, 0.5f, 0, CLAW, 0.9f},
    {140, 0, HJ_MiddleTip, 0.45f, 0.64f, -0.010f, 0.5f, 0, CLAW, 0.9f},
    {215, 0, HJ_MiddleTip, 0.45f, 0.92f, -0.010f, 0.5f, 0, CLAW, 0.9f},
    {235, 0, HJ_MiddleTip, 0.45f, 0.92f, 0.06f, 0.5f, 0, CLAW, 0.9f},
    // Pat with a flat palm.
    {260, 0, HJ_Palm, 0.60f, 0.80f, 0.05f, 0, 0, FLAT, 0.2f},
    {280, 0, HJ_Palm, 0.60f, 0.80f, 0.004f, 0, 0, FLAT, 0.2f},
    {300, 0, HJ_Palm, 0.60f, 0.80f, 0.004f, 0, 0, FLAT, 0.2f},
    {320, 0, HJ_Palm, 0.60f, 0.80f, 0.06f, 0, 0, FLAT, 0.2f},
    // Scoop a handful, palm up, carry it, then turn the hand over.
    {340, 0, HJ_Palm, 0.72f, 0.92f, 0.04f, 0.45f, kPi, CUP, 0},
    {355, 0, HJ_Palm, 0.72f, 0.90f, -0.015f, 0.45f, kPi, CUP, 0},
    {400, 0, HJ_Palm, 0.72f, 0.74f, -0.015f, 0.45f, kPi, CUP, 0},
    {420, 0, HJ_Palm, 0.72f, 0.74f, 0.10f, 0.1f, kPi, CUP, 0},
    {450, 0, HJ_Palm, 0.86f, 0.80f, 0.10f, 0.1f, kPi, CUP, 0},
    {480, 0, HJ_Palm, 0.86f, 0.80f, 0.10f, 0.1f, kPi, CUP, 0},
    {510, 0, HJ_Palm, 0.86f, 0.80f, 0.10f, 0.1f, 0, CUP, 0},
    {540, 0, HJ_Palm, 0.86f, 0.80f, 0.10f, 0.1f, 0, FLAT, 0.2f},
    // Close the hand on the scoop, lift it, let go.
    {570, 1, HJ_Palm, 0, 0, 0.10f, 0, 0, FLAT, 0.2f},
    {600, 1, HJ_Palm, 0, 0, 0.030f, 0, 0, FLAT, 0.2f},
    {612, 1, HJ_Palm, 0, 0, 0.030f, 0, 0, FIST, 0},
    // Carry it over the plot and turn the fist thumb-up, as you would hold a trowel.
    {650, 5, HJ_Palm, 0, 0, 0.20f, 0, 0, FIST, 0},
    {680, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {700, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {712, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FLAT, 0.2f},
    // The spray bottle: close the hand on its neck, lift it thumb-up, then curl the index finger.
    {740, 4, HJ_Palm, 0, 0, 0.10f, 0, 0, FLAT, 0.2f},
    {765, 4, HJ_Palm, 0, 0, 0.020f, 0, 0, FLAT, 0.2f},
    {777, 4, HJ_Palm, 0, 0, 0.020f, 0, 0, FIST, 0},
    {810, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {825, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, {0.8f, 0, 1, 1, 1}, 0},
    {840, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, {0.8f, 0, 1, 1, 1}, 0},
    {850, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {870, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {880, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FLAT, 0.2f},
    // Pinch the rake, palm down: its tines turn to the ground. Drag it through the sand, let go.
    {900, 6, HJ_ThumbTip, 0, 0, 0.06f, 0.5f, 0, NEARPINCH, 0.1f},
    {925, 6, HJ_ThumbTip, 0, 0, 0.004f, 0.5f, 0, NEARPINCH, 0.1f},
    {935, 6, HJ_ThumbTip, 0, 0, 0.004f, 0.5f, 0, PINCH, 0.1f},
    {960, 0, HJ_ThumbTip, 0.40f, 0.45f, 0.045f, 0.5f, 0, PINCH, 0.1f},
    {975, 0, HJ_ThumbTip, 0.40f, 0.45f, 0.020f, 0.5f, 0, PINCH, 0.1f},
    {1030, 0, HJ_ThumbTip, 0.40f, 0.80f, 0.020f, 0.5f, 0, PINCH, 0.1f},
    {1045, 0, HJ_ThumbTip, 0.40f, 0.80f, 0.08f, 0.5f, 0, PINCH, 0.1f},
    {1055, 0, HJ_ThumbTip, 0.40f, 0.80f, 0.08f, 0.5f, 0, NEARPINCH, 0.1f},
    // Take the bucket in the fist, carry it, and turn the wrist a quarter turn: it tips right over.
    {1080, 7, HJ_Palm, 0, 0, 0.10f, 0, -1.4f, FLAT, 0.2f},
    {1100, 7, HJ_Palm, 0, 0, 0.0f, 0, -1.4f, FLAT, 0.2f},
    {1112, 7, HJ_Palm, 0, 0, 0.0f, 0, -1.4f, FIST, 0},
    {1140, 5, HJ_Palm, 0, 0, 0.20f, 0, -1.4f, FIST, 0},
    {1170, 5, HJ_Palm, 0, 0, 0.20f, 0, 0.17f, FIST, 0},
    {1190, 5, HJ_Palm, 0, 0, 0.20f, 0, 0.17f, FIST, 0},
    {1205, 5, HJ_Palm, 0, 0, 0.20f, 0, 0.17f, FLAT, 0.2f},
    // Poke SETTINGS on the bench, fingertip first, then MOVE on the panel it opens.
    {1210, 2, HJ_IndexTip, 0, 0, 0.05f, 0, 0, POINT, 0.1f},
    {1220, 2, HJ_IndexTip, 0, 0, 0.020f, 0, 0, POINT, 0.1f},
    {1228, 2, HJ_IndexTip, 0, 0, 0.004f, 0, 0, POINT, 0.1f},
    {1236, 2, HJ_IndexTip, 0, 0, 0.05f, 0, 0, POINT, 0.1f},
    {1244, 8, HJ_IndexTip, 0, 0, 0.05f, 0, 0, POINT, 0.1f},
    {1254, 8, HJ_IndexTip, 0, 0, 0.020f, 0, 0, POINT, 0.1f},
    {1262, 8, HJ_IndexTip, 0, 0, 0.004f, 0, 0, POINT, 0.1f},
    {1270, 8, HJ_IndexTip, 0, 0, 0.05f, 0, 0, POINT, 0.1f},
    // Rest the hand on the table 10 cm to the right of the old near edge, and hold still.
    {1300, 3, HJ_Palm, 0.10f, 0, 0.08f, 0, 0, FLAT, 0.2f},
    {1320, 3, HJ_Palm, 0.10f, 0, 0.012f, 0, 0, FLAT, 0.2f},
    {1490, 3, HJ_Palm, 0.10f, 0, 0.012f, 0, 0, FLAT, 0.2f},
    {1505, 3, HJ_Palm, 0.10f, 0, 0.10f, 0, 0, FLAT, 0.2f},
    {kHandsScriptFrames, 3, HJ_Palm, 0.10f, 0, 0.10f, 0, 0, FLAT, 0.2f},
};
}  // namespace

bool handsScript(Game& g, int frame, FrameInput& in, vec3& focus) {
    static Pose box0;
    static bool have0 = false;
    if (!have0 || frame <= 0) { box0 = g.boxPose; have0 = true; }
    const int n = int(sizeof(kHandKeys) / sizeof(kHandKeys[0]));
    if (frame >= kHandKeys[n - 1].f) return false;
    int k = 0;
    while (k + 2 < n && frame >= kHandKeys[k + 1].f) ++k;
    const HandKey& a = kHandKeys[k];
    const HandKey& b = kHandKeys[k + 1];
    float t = clampf(float(frame - a.f) / std::max(1, b.f - a.f), 0.f, 1.f);
    t = t * t * (3 - 2 * t);
    // Where a key wants its joint, in world space, and how the palm is turned there.
    // A real hand goes to a height and stops; it does not follow the sand down as it gives way.
    // So each key's surface height is read once, before the hand gets there.
    static float surf[64];
    static bool surfOk[64];
    if (frame <= 0) for (bool& o : surfOk) o = false;
    for (int kk : {k, k + 1}) {
        const HandKey& key = kHandKeys[kk];
        if (surfOk[kk] || key.where != 0) continue;
        bool same = kk > 0 && surfOk[kk - 1] && kHandKeys[kk - 1].where == 0 && kHandKeys[kk - 1].x == key.x && kHandKeys[kk - 1].z == key.z;
        surf[kk] = same ? surf[kk - 1] : g.sim.sandAt(key.x * g.sim.width(), key.z * g.sim.depth());
        surfOk[kk] = true;
    }
    auto target = [&](const HandKey& key, vec3& p, quat& q) {
        q = g.boxPose.q * quat::axisAngle({1, 0, 0}, -key.pitch) * quat::axisAngle({0, 0, 1}, key.roll);
        if (key.where == 0) {
            float x = key.x * g.sim.width(), z = key.z * g.sim.depth();
            p = g.simToWorld({x, surf[&key - kHandKeys] + key.y, z});
        } else if (key.where == 1) {
            p = g.tools[0].pose.p + vec3(0, key.y, 0);
        } else if (key.where == 4) {
            p = g.tools[1].pose.transform({0, 0.01f, 0}) + vec3(0, key.y, 0);
        } else if (key.where == 5) {
            p = g.boxPose.transform({0, key.y, 0.05f});
        } else if (key.where == 6) {
            p = g.tools[3].pose.transform({0, 0, -0.03f}) + vec3(0, key.y, 0);
        } else if (key.where == 7) {
            p = g.tools[2].pose.p + g.boxPose.q.rotate({0.045f, 0, 0}) + vec3(0, key.y, 0);
        } else if (key.where == 2) {
            const MenuButton* found = &g.menu.back();
            for (const MenuButton& m : g.menu) if (m.action == MenuButton::Settings) found = &m;
            const MenuButton& mb = *found;
            Pose bp = g.menuWorld(mb);
            p = bp.transform({0, 0, key.y});
            q = bp.q;   // fingers along the button's inward normal
        } else if (key.where == 8) {
            // MOVE on the settings panel (it stands over the bench once SETTINGS has been poked).
            Pose bp = g.settingsPose;
            for (const Game::SettingRow& r : g.settingsRows)
                if (r.kind == Game::SettingRow::MoveTable && !r.choices.empty()) bp = g.settingsWorld(r.choices[0].c);
            p = bp.transform({0, 0, key.y});
            q = bp.q;
        } else {
            p = box0.transform({key.x, -Game::kFloorT + key.y, Game::kD * 0.5f + Game::kWallT});
            q = box0.q;
        }
    };
    vec3 pa, pb;
    quat qa, qb;
    target(a, pa, qa);
    target(b, pb, qb);
    float curl[5];
    for (int f = 0; f < 5; ++f) curl[f] = lerpf(a.curl[f], b.curl[f], t);
    Pose palm = {vec3(0, 0, 0), slerp(qa, qb, t)};
    // Slide the hand so the chosen joint sits on the target.
    HandSkeleton sk = makeHand(palm, true, curl, lerpf(a.spread, b.spread, t));
    vec3 want = lerp(pa, pb, t);
    int joint = t < 0.5f ? a.joint : b.joint;
    vec3 off = lerp(sk.p[a.joint], sk.p[b.joint], t);
    (void)joint;
    palm.p = want - off;
    sk = makeHand(palm, true, curl, lerpf(a.spread, b.spread, t));
    HandInput& hi = in.hands[1];
    hi = HandInput{};
    hi.bare = true;
    hi.skel = sk;
    for (float& r : hi.skel.r) r = 0.015f;   // what the PICO runtime reports for every joint
    focus = sk.p[HJ_Palm];
    if (frame == 1) {
        // The conventions the game relies on, checked on both hands held palm down.
        for (int right = 0; right < 2; ++right) {
            HandSkeleton s = makeHand({vec3(0, 0, 0), quat()}, right != 0, kOpen, 0.2f);
            HandPose hp = readHand(s, right != 0);
            Pose gp = gripFromHand(s, right != 0);
            vec3 gx = gp.q.rotate({1, 0, 0}), gz = gp.q.rotate({0, 0, 1});
            LOGI("hands: %s palm-out y %.2f (want -1), fingers z %.2f (want -1), grip +X y %.2f (want %d), grip -Z x %.2f (want %d, toward the thumb), pinch %.2f grasp %.2f",
                 right ? "right" : "left", hp.palmOut.y, hp.fingers.z, gx.y, right ? 1 : -1, -gz.x, right ? -1 : 1, hp.pinch, hp.grasp);
        }
    }
    return true;
}
