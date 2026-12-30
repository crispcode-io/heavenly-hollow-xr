// GLSL sources. A prelude (version, multiview or view-index uniform, precision) is prepended at
// compile time; VIEW_ID selects the eye. Colours are linear; output is tone-mapped in main().
#pragma once

namespace shaders {

static const char* kFrameBlock = R"(
layout(std140) uniform Frame {
    mat4 uViewProj[2];
    mat4 uView[2];
    vec4 uCamPos[2];
    mat4 uSimToWorld;
    mat4 uWorldToSim;
    mat4 uLightVP;      // world -> shadow-map clip space
    vec4 uLightDir;     // world, toward the sun; w = time
    vec4 uLightSim;     // sim space, toward the sun; w = 1 if the shadow map is live
    vec4 uParams;       // x passthrough, y cell size, z box width, w box depth
    vec4 uSunCol;       // rgb radiance; w = night 0..1
    vec4 uSkyCol;       // rgb sky ambient; w = sea level (sim y, < 0 when there is no sea)
    vec4 uGroundCol;    // rgb ground bounce; w = exposure
    vec4 uHorizon;      // rgb horizon (reflections); w = slab (1) or wooden box (0)
    vec4 uPointPos[4];  // torches: sim xyz, w = radius
    vec4 uPointCol[4];  // rgb intensity
    ivec4 uGrid;        // nx, nz, torch count, overcast (0..100)
};
)";

static const char* kNoise = R"(
uint uhash(uvec2 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * 1664525u; v.y += v.x * 1664525u;
    v ^= v >> 16u;
    v.x += v.y * 1664525u; v.y += v.x * 1664525u;
    v ^= v >> 16u;
    return v.x;
}
float hash12(vec2 p) { return float(uhash(uvec2(ivec2(floor(p)) + 32768))) * (1.0 / 4294967296.0); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), f.x), mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), f.x), f.y);
}
)";

// Shared by every lit fragment shader.
static const char* kFSCommon = R"(
uniform highp sampler2D uState;          // r sand top, g water depth, b moisture, a turbidity
uniform mediump sampler2D uShade;        // r sun (sim sweep), g ambient occlusion
uniform mediump sampler2D uFlow;         // rg velocity (x0.25 + 0.5), b foam, a sea
uniform mediump sampler2D uDetail;       // r caustics, g foam cells, b noise, a pebbles
uniform highp sampler2DShadow uShadow;
uniform mediump sampler2D uWaterN;       // rg normal (layer 1), ba normal (layer 2)
uniform mediump sampler2D uGround;          // r dirt, g snow, b turf (0.5 lawn, 1 tall grass)

vec2 simUV(vec2 xz) { return xz / uParams.zw; }
vec3 toSim(vec3 w) { return (uWorldToSim * vec4(w, 1.0)).xyz; }
vec3 hemi(vec3 n) { return mix(uGroundCol.rgb, uSkyCol.rgb, n.y * 0.5 + 0.5); }

float sunShadow(vec3 wp, vec3 nW) {
    if (uLightSim.w < 0.5) return 1.0;
    vec4 lp = uLightVP * vec4(wp + nW * 0.0006, 1.0);
    vec3 c = lp.xyz / lp.w * 0.5 + 0.5;
    if (c.x <= 0.0 || c.y <= 0.0 || c.x >= 1.0 || c.y >= 1.0 || c.z >= 1.0) return 1.0;
    float ts = 1.8 / float(textureSize(uShadow, 0).x);   // a wider kernel: soft painted shadow edges
    float z = c.z - 0.0006;
    float s = texture(uShadow, vec3(c.xy + vec2(-0.7, -0.3) * ts, z));
    s += texture(uShadow, vec3(c.xy + vec2(0.3, -0.7) * ts, z));
    s += texture(uShadow, vec3(c.xy + vec2(0.7, 0.3) * ts, z));
    s += texture(uShadow, vec3(c.xy + vec2(-0.3, 0.7) * ts, z));
    return s * 0.25;
}

// Miniature-scale water: absorbs red fastest, so a few centimetres read as tropical turquoise
// fading to deep blue.
const vec3 kAbsorb = vec3(110.0, 34.0, 19.0);
vec3 waterScatter() { return vec3(0.010, 0.11, 0.15) * (uSunCol.rgb * 0.5 + uSkyCol.rgb * 1.2); }

float caustics(vec2 xz, float t) {
    vec2 uv = xz * 19.0;
    float a = texture(uDetail, uv + vec2(t * 0.035, t * 0.021)).r;
    float b = texture(uDetail, uv * 1.31 + vec2(-t * 0.027, t * 0.041) + 0.37).r;
    return pow(min(a, b), 1.6) * 2.4;
}

// Light lost and gained between a submerged point and the eye (and the sun on its way down).
vec3 waterColumn(vec3 col, vec3 simP, vec3 Vsim, float sun) {
    if (simP.x < 0.0 || simP.z < 0.0 || simP.x > uParams.z || simP.z > uParams.w) return col;
    vec4 st = texture(uState, simUV(simP.xz));
    float depth = st.r + st.g - simP.y;
    if (st.g < 0.00015 || depth <= 0.0 || simP.y < st.r - 0.004) return col;  // not in the water column
    float path = depth / max(Vsim.y, 0.3) + depth * 0.6;
    float turb = clamp(st.a, 0.0, 1.0);
    vec3 T = exp(-(kAbsorb + turb * 280.0) * path);
    vec3 scat = mix(waterScatter(), vec3(0.30, 0.22, 0.12) * (uSunCol.rgb * 0.4 + uSkyCol.rgb), turb);
    float edge = smoothstep(0.00015, 0.0012, st.g);
    return mix(col, col * T + scat * (1.0 - T), edge);
}

vec3 torches(vec3 simP, vec3 nSim, vec3 alb) {
    vec3 acc = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        if (k >= uGrid.z) break;
        vec3 d = uPointPos[k].xyz - simP;
        float r2 = dot(d, d);
        float att = max(0.0, 1.0 - r2 / (uPointPos[k].w * uPointPos[k].w));
        acc += uPointCol[k].rgb * att * att * max(dot(nSim, normalize(d)), 0.0);
    }
    return alb * acc;
}
)";

// ---------------- Ground bake (one texel per sand cell) ----------------
static const char* kBakeVS = R"(
out vec2 vUV;
void main() {
    vec2 p = vec2(float(gl_VertexID & 1) * 4.0 - 1.0, float(gl_VertexID >> 1) * 4.0 - 1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

static const char* kBakeFS = R"(
// Ground lighting, one texel per sand cell, redone every frame. Everything about the ground that
// doesn't need eye-resolution detail is decided here: material colour, sun and shadow, sky light,
// caustics, torches and the tint of any water on top. The eye pass only reads it back.
in vec2 vUV;
void shade() {
    vec2 texel = 1.0 / vec2(uGrid.xy);
    float dx = uParams.y;
    float hL = texture(uState, vUV - vec2(texel.x, 0.0)).r;
    float hR = texture(uState, vUV + vec2(texel.x, 0.0)).r;
    float hD = texture(uState, vUV - vec2(0.0, texel.y)).r;
    float hU = texture(uState, vUV + vec2(0.0, texel.y)).r;
    vec4 st = texture(uState, vUV);
    vec2 sh = texture(uShade, vUV).rg;
    vec3 nS = normalize(vec3((hL - hR) / (2.0 * dx), 1.0, (hD - hU) / (2.0 * dx)));
    vec3 simP = vec3(vUV.x * uParams.z, st.r, vUV.y * uParams.w);
    vec3 world = (uSimToWorld * vec4(simP, 1.0)).xyz;
    float t = uLightDir.w;
    float m = st.b;
    float depth = st.g;
    float under = smoothstep(0.0002, 0.0015, depth);
    float wet = max(smoothstep(0.10, 0.75, m), under);

    // Base colours (grain, pebbles and grass blades are added per pixel later).
    float patchy = texture(uDetail, simP.xz * 6.0).b;
    // Moonmist ground: river sand rather than beach gold, wet peat, lavender-white snow, and moss in two tones.
    vec3 alb = mix(vec3(0.66, 0.56, 0.41), vec3(0.35, 0.29, 0.23), wet) * (0.92 + 0.16 * patchy);
    vec4 mt = texture(uGround, vUV);
    float dirtK = mt.r, snowK = mt.g;
    float sandK = clamp(1.0 - dirtK - snowK, 0.0, 1.0);
    float clod = vnoise(simP.xz * 85.0);
    // Damp soil darkens clearly but softly, its edge broken by the clods: a watered patch, not a spill.
    float dampK = smoothstep(0.10, 0.80, m + (clod - 0.5) * 0.18) * 0.85 + under * 0.15;
    vec3 dirtC = mix(vec3(0.192, 0.140, 0.102), vec3(0.104, 0.074, 0.051), dampK) * (0.80 + 0.40 * clod);   // wet soil warm brown, not purple
    vec3 snowC = mix(vec3(0.84, 0.87, 0.99), vec3(0.55, 0.63, 0.86), smoothstep(0.5, 0.95, m)) * (0.97 + 0.06 * patchy);
    alb = mix(alb, dirtC, dirtK);
    alb = mix(alb, snowC, snowK);
    float mossy = texture(uDetail, simP.xz * 3.1 + 0.37).b * 0.65 + texture(uDetail, simP.zx * 9.0).b * 0.35;
    vec3 turfC = mix(vec3(0.036, 0.118, 0.058), vec3(0.125, 0.170, 0.046), smoothstep(0.38, 0.66, mossy));   // deep teal moss .. olive moss
    turfC = mix(turfC, vec3(0.026, 0.105, 0.058), smoothstep(0.6, 1.0, mt.b));
    // On dry ground turf is olive and brown, and only dense turf colours the soil (no bright moss rims round a weed
    // clump, no green blots where a little grass is left).
    float dryT = 1.0 - smoothstep(0.06, 0.20, m);
    turfC = mix(turfC, vec3(0.096, 0.106, 0.046) * (0.85 + 0.30 * mossy), dryT * 0.75);   // dry: a muted olive (#747B50), still a lawn
    float turfK = mix(smoothstep(0.03, 0.30, mt.b), smoothstep(0.14, 0.48, mt.b) * 0.90, dryT) * (1.0 - under);
    alb = mix(alb, turfC, turfK);
    float floorK = 1.0 - smoothstep(0.0006, 0.0025, st.r);
    float boards = 0.85 + 0.15 * step(0.5, fract(simP.x * 12.5));
    alb = mix(alb, mix(vec3(0.32, 0.17, 0.075) * boards, vec3(0.30, 0.22, 0.14), uHorizon.w), floorK);

    // Ripple marks on wet and submerged sand.
    float rp = simP.z * 820.0 + 2.5 * sin(simP.x * 45.0 + vnoise(simP.xz * 30.0) * 3.0);
    float ramp = 0.12 * max(smoothstep(0.55, 0.9, m), under) * (1.0 - floorK) * sandK;
    nS = normalize(nS + vec3(0.0, 0.0, cos(rp)) * ramp);

    vec3 N = normalize(mat3(uSimToWorld) * nS);
    vec3 L = uLightDir.xyz;
    // Highlights assume a seated player looking down from the near side.
    const vec3 Vsim = vec3(0.0, 0.62, 0.785);
    vec3 V = normalize(mat3(uSimToWorld) * Vsim);
    float shadow = uLightSim.w > 0.5 ? sunShadow(world, N) : sh.r;
    float ndl = max(dot(N, L), 0.0);
    vec3 col = alb * (uSunCol.rgb * ndl * shadow + hemi(N) * mix(0.55, 1.0, sh.g));
    col += alb * uSunCol.rgb * vec3(1.0, 0.84, 0.66) * (0.33 * (1.0 - shadow) * max(ndl, 0.35));   // warm bounce from the lit sand round a shadow: shade reads as darker soil, not ink
    float gloss = smoothstep(0.55, 0.95, m) * (1.0 - under) * (1.0 - turfK);
    col += uSunCol.rgb * pow(max(dot(N, normalize(L + V)), 0.0), 90.0) * 0.35 * gloss * shadow;
    col += snowK * alb * hemi(N) * 0.30;   // snow scatters sky light back out
    float cz = smoothstep(0.0004, 0.003, depth) * exp(-depth * 40.0);
    col += alb * uSunCol.rgb * shadow * ndl * caustics(simP.xz, t) * cz;
    col += torches(simP, nS, alb);
    col = waterColumn(col, simP, Vsim, shadow);
    oColor = vec4(sqrt(min(col * 0.25, vec3(1.0))), snowK * shadow);

    // Light arriving 3 cm above the ground here, for whatever is planted on it: high enough to
    // clear a plant's own shadow, low enough to sit in the shade of rocks, towers and umbrellas.
    float shUp = uLightSim.w > 0.5 ? sunShadow((uSimToWorld * vec4(simP + vec3(0.0, 0.03, 0.0), 1.0)).xyz, N) : 1.0;
    vec3 irr = uSunCol.rgb * shUp * 0.85 + hemi(vec3(0.0, 1.0, 0.0)) * mix(0.6, 1.0, sh.g) + torches(simP + vec3(0.0, 0.015, 0.0), vec3(0.0, 1.0, 0.0), vec3(1.0));
    oColor1 = vec4(sqrt(min(irr * 0.25, vec3(1.0))), shadow);
}
)";

// ---------------- Sand ----------------
static const char* kSandVS = R"(
uniform highp sampler2D uState;
out vec3 vSim;
out vec3 vWorld;
out vec3 vView;
out vec2 vUV;
void main() {
    int nx = uGrid.x, nz = uGrid.y;
    int i = gl_VertexID % nx;
    int j = gl_VertexID / nx;
    vec4 st = texelFetch(uState, ivec2(i, j), 0);
    float x = (float(i) + 0.5) * uParams.y;
    float z = (float(j) + 0.5) * uParams.y;
    if (i == 0) x = 0.0;
    if (i == nx - 1) x = uParams.z;
    if (j == 0) z = 0.0;
    if (j == nz - 1) z = uParams.w;
    vSim = vec3(x, st.r, z);
    vec4 wp = uSimToWorld * vec4(vSim, 1.0);
    vWorld = wp.xyz;
    vView = uCamPos[VIEW_ID].xyz - wp.xyz;
    vUV = vec2(x / uParams.z, z / uParams.w);
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

static const char* kSandFS = R"(
// The ground at eye resolution: read the baked lighting, add the detail a 2.5 mm texel can't hold.
uniform mediump sampler2D uLit;
in vec3 vSim;
in vec3 vWorld;
in vec3 vView;
in vec2 vUV;
void shade() {
    vec4 lit = texture(uLit, vUV);
    vec3 col = lit.rgb * lit.rgb * 4.0;
    vec4 mt = texture(uGround, vUV);
    float sandK = clamp(1.0 - mt.r - mt.g, 0.0, 1.0);
    float turfK = smoothstep(0.03, 0.30, mt.b);
    // ~1 mm grain that fades before it can shimmer.
    vec2 gp = vSim.xz * 900.0;
    float fw = length(fwidth(gp));
    float grain = mix(hash12(gp), 0.5, smoothstep(0.5, 1.5, fw));
    // Blades on turf, clods on dirt, pebbles and shell grit on sand, from the detail texture.
    vec4 det = texture(uDetail, vSim.xz * 33.0);
    float peb = texture(uDetail, vSim.xz * 11.0).a;
    float fine = mix(0.86 + 0.28 * grain, 0.70 + 0.60 * det.b, max(turfK, mt.r * 0.6));
    col *= fine * mix(1.0, peb * 2.0, sandK * (1.0 - turfK) * (1.0 - smoothstep(0.02, 0.06, fwidth(vSim.x * 11.0))));
    // Dry soil cracks into a crust (an abandoned plot, a drought): thin dark lines between plates about 7 mm across, in
    // patches, only on dirt that is dry and bare; a little water and the crust is gone.
    float dryK = mt.r * (1.0 - turfK) * (1.0 - smoothstep(0.05, 0.10, texture(uState, vUV).b)) * smoothstep(0.47, 0.66, 0.5 * texture(uDetail, vSim.xz * 2.3 + 0.71).b + 0.5 * texture(uDetail, mat2(0.80, 0.60, -0.60, 0.80) * vSim.xz * 1.37 + 0.29).b);   // two scales, turned: no repeat
    if (dryK > 0.01 && fw < 3.0) {
        vec2 cp = vSim.xz * 140.0;
        vec2 ip = floor(cp), fp = fract(cp);
        float d1 = 9.0, d2 = 9.0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
                vec2 o = vec2(float(i), float(j));
                vec2 h = vec2(hash12(ip + o), hash12(ip + o + 17.31));
                float d = length(o + h - fp);
                if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) { d2 = d; }
            }
        float edge = d2 - d1;
        float crack = (1.0 - smoothstep(0.0, 0.07 + fwidth(edge), edge)) * (1.0 - smoothstep(1.5, 3.0, fw));
        col *= mix(1.0, 0.75, crack * dryK) * mix(1.0, 1.04, (1.0 - crack) * dryK);   // softer, in patches: a crust, not a net
    }
    if (lit.a > 0.02) {
        // Snow crystals glint as you move.
        vec3 V = normalize(vView);
        float glint = step(0.988, hash12(floor(vSim.xz * 1300.0) + floor(V.xz * 9.0) * 7.0)) * (1.0 - smoothstep(0.4, 1.2, fw));
        col += uSunCol.rgb * glint * lit.a * 0.9;
    }
    oColor = vec4(col, 1.0);
}
)";

// ---------------- Slab sides (cut-away sand and water) ----------------
static const char* kSkirtVS = R"(
layout(location = 0) in vec4 aEdge;   // sim x, sim z, top flag, edge id (0 -z, 1 +x, 2 +z, 3 -x)
uniform highp sampler2D uState;
uniform int uWater;
out vec3 vSim;
out vec3 vWorld;
out vec3 vView;
out vec3 vNrm;
out float vTop;
out float vSurf;
out float vSand;
out vec3 vMat;
uniform mediump sampler2D uGround;
void main() {
    int nx = uGrid.x, nz = uGrid.y;
    ivec2 cell = ivec2(clamp(int(aEdge.x / uParams.y), 0, nx - 1), clamp(int(aEdge.y / uParams.y), 0, nz - 1));
    vec4 st = texelFetch(uState, cell, 0);
    vMat = texelFetch(uGround, cell, 0).rgb;
    float y;
    if (uWater == 1) {
        float d = st.g > 0.0003 ? st.g : 0.0;
        y = aEdge.z > 0.5 ? st.r + d : st.r;
    } else {
        y = aEdge.z > 0.5 ? st.r : -0.012;
    }
    vSim = vec3(aEdge.x, y, aEdge.y);
    vSurf = st.r + st.g;
    vSand = st.r;
    vTop = aEdge.z;
    int e = int(aEdge.w + 0.5);
    vec3 n = e == 0 ? vec3(0, 0, -1) : e == 1 ? vec3(1, 0, 0) : e == 2 ? vec3(0, 0, 1) : vec3(-1, 0, 0);
    vNrm = mat3(uSimToWorld) * n;
    vec4 wp = uSimToWorld * vec4(vSim, 1.0);
    vWorld = wp.xyz;
    vView = uCamPos[VIEW_ID].xyz - wp.xyz;
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

static const char* kSkirtFS = R"(
in vec3 vSim;
in vec3 vWorld;
in vec3 vView;
in vec3 vNrm;
in float vTop;
in float vSurf;
in float vSand;
in vec3 vMat;
uniform int uWater;
void shade() {
    vec3 N = normalize(vNrm);
    vec3 L = uLightDir.xyz;
    float ndl = max(dot(N, L), 0.0);
    float along = vSim.x + vSim.z;
    if (uWater == 1) {
        // Water seen through the glass: lighter near the top, deep blue below, a bright meniscus.
        float below = max(vSurf - vSim.y, 0.0);
        vec3 T = exp(-kAbsorb * (below * 1.6 + 0.012));
        vec3 col = waterScatter() * 3.2 * (1.0 - T) + vec3(0.02, 0.07, 0.10) * T;
        float lip = 1.0 - smoothstep(0.0, 0.0012, below);
        col += vec3(0.75, 0.9, 1.0) * lip * (uSunCol.rgb * 0.4 + uSkyCol.rgb);
        oColor = vec4(col * 0.85, 0.82);
        return;
    }
    // Sand strata: wavy bands, darker and redder with depth, a damp band near the waterline.
    float y = vSim.y;
    float wob = vnoise(vec2(along * 18.0, 3.0)) * 0.006 + sin(along * 25.0) * 0.0015;
    float band = fract((y + wob) * 70.0);
    float layer = hash12(vec2(floor((y + wob) * 70.0), 5.0));
    vec3 c0 = vec3(0.34, 0.27, 0.22), c1 = vec3(0.24, 0.19, 0.17), c2 = vec3(0.15, 0.13, 0.135);   // peat over slate
    vec3 alb = mix(c0, c1, layer);
    alb = mix(alb, c2, smoothstep(0.03, -0.012, y) * 0.6);
    alb *= 0.92 + 0.08 * smoothstep(0.0, 0.15, band) * (1.0 - smoothstep(0.85, 1.0, band));
    alb *= 0.9 + 0.2 * vnoise(vec2(along * 400.0, y * 400.0));
    alb = mix(alb, alb * vec3(0.62, 0.58, 0.55), smoothstep(vSurf + 0.004, vSurf - 0.002, y) * (uSkyCol.w > 0.0 ? 1.0 : 0.0));
    // Soil profile under dirt: dark earth; a snow pack on top where it has snowed; a turf line.
    alb = mix(alb, alb * vec3(0.50, 0.40, 0.34), vMat.r);
    alb = mix(alb, vec3(0.86, 0.90, 0.97), vMat.g * smoothstep(vSand - 0.010, vSand - 0.006, y));
    float topLip = smoothstep(vSand - 0.0015, vSand, y);
    vec3 lipC = mix(mix(vec3(0.66, 0.56, 0.41), vec3(0.215, 0.155, 0.125), vMat.r), vec3(0.10, 0.22, 0.08), smoothstep(0.1, 0.4, vMat.b));
    alb = mix(alb, lipC, topLip * 0.6 * (1.0 - vMat.g));
    vec3 col = alb * (uSunCol.rgb * ndl + hemi(N) * 0.9);
    oColor = vec4(col, 1.0);
}
)";

// ---------------- Water surface ----------------
static const char* kWaterVS = R"(
uniform highp sampler2D uState;
out vec3 vSim;
out vec3 vWorld;
out vec3 vView;
out vec2 vUV;
void main() {
    int nx = uGrid.x, nz = uGrid.y;
    int i = gl_VertexID % nx;
    int j = gl_VertexID / nx;
    vec4 st = texelFetch(uState, ivec2(i, j), 0);
    float x = (float(i) + 0.5) * uParams.y;
    float z = (float(j) + 0.5) * uParams.y;
    if (i == 0) x = 0.0;
    if (i == nx - 1) x = uParams.z;
    if (j == 0) z = 0.0;
    if (j == nz - 1) z = uParams.w;
    float d = st.g;
    float y = d > 0.0002 ? st.r + d : st.r - 0.0015;
    vSim = vec3(x, y, z);
    vec4 wp = uSimToWorld * vec4(vSim, 1.0);
    vWorld = wp.xyz;
    vView = uCamPos[VIEW_ID].xyz - wp.xyz;
    vUV = vec2(x / uParams.z, z / uParams.w);
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

static const char* kWaterFS = R"(
uniform mediump sampler2D uIrr;
in vec3 vSim;
in vec3 vWorld;
in vec3 vView;
in vec2 vUV;
void shade() {
    vec4 st = texture(uState, vUV);
    float d = st.g;
    if (d < 0.00012) discard;
    vec2 texel = 1.0 / vec2(uGrid.xy);
    float dx = uParams.y;
    vec2 a = texture(uState, vUV - vec2(texel.x, 0.0)).rg;
    vec2 b = texture(uState, vUV + vec2(texel.x, 0.0)).rg;
    vec2 c = texture(uState, vUV - vec2(0.0, texel.y)).rg;
    vec2 e = texture(uState, vUV + vec2(0.0, texel.y)).rg;
    // Surface slope; where a neighbour is dry, fall back to this cell (no cliffs at the shore).
    float sC = st.r + d;
    float sa = a.y > 0.0002 ? a.x + a.y : sC, sb = b.y > 0.0002 ? b.x + b.y : sC;
    float sc = c.y > 0.0002 ? c.x + c.y : sC, se = e.y > 0.0002 ? e.x + e.y : sC;
    vec3 nS = normalize(vec3((sa - sb) / (2.0 * dx), 1.0, (sc - se) / (2.0 * dx)));

    vec4 fl = texture(uFlow, vUV);
    vec2 vel = (fl.rg - 0.5) * 4.0;
    float t = uLightDir.w;
    // Flow-mapped ripples (two phases), plus a slow swell layer on open water.
    vec2 uvw = vSim.xz * 26.0;
    float p0 = fract(t * 0.45), p1 = fract(t * 0.45 + 0.5);
    vec2 n0 = texture(uWaterN, uvw - vel * p0 * 1.2).rg * 2.0 - 1.0;
    vec2 n1 = texture(uWaterN, uvw - vel * p1 * 1.2 + 0.5).rg * 2.0 - 1.0;
    vec2 rn = mix(n0, n1, abs(p0 * 2.0 - 1.0));
    vec2 sw = texture(uWaterN, vSim.xz * 9.0 + vec2(t * 0.020, t * 0.013)).ba * 2.0 - 1.0;
    float calm = smoothstep(0.0003, 0.004, d);
    nS = normalize(nS + vec3(rn.x, 0.0, rn.y) * 0.10 * calm + vec3(sw.x, 0.0, sw.y) * 0.16 * calm);

    vec3 N = normalize(mat3(uSimToWorld) * nS);
    vec3 V = normalize(vView);
    vec3 L = uLightDir.xyz;
    float ndv = max(dot(N, V), 0.0);
    float F = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    vec3 R = reflect(-V, N);
    vec3 env = mix(uHorizon.rgb, uSkyCol.rgb * 2.2, clamp(R.y * 1.2, 0.0, 1.0));
    float shadow = texture(uIrr, vUV).a;
    float spec = pow(max(dot(R, L), 0.0), 400.0) * 18.0 + pow(max(dot(R, L), 0.0), 40.0) * 0.25;

    // Foam: breaking water from the sim, plus a thin lace along every waterline.
    float edgeFoam = (1.0 - smoothstep(0.0003, 0.0018, d)) * uHorizon.w;
    float foam = clamp(fl.b * 0.75 + edgeFoam * 0.6, 0.0, 0.82);
    vec2 fuv = vSim.xz * 9.0 - vel * t * 0.06;
    float cells = texture(uDetail, fuv).g * 0.6 + texture(uDetail, fuv * 1.9 + 0.31).g * 0.4;
    float soft = 0.22 + fwidth(cells) * 1.5;
    float fm = smoothstep(1.0 - foam, 1.0 - foam + soft, cells) * smoothstep(0.0, 0.08, foam);
    vec3 foamCol = vec3(0.95, 0.97, 0.98) * (uSunCol.rgb * (max(dot(N, L), 0.0) * 0.8 + 0.2) * shadow + hemi(N));

    vec3 rgb = env * F + uSunCol.rgb * spec * shadow;
    float alpha = F;
    // A little body colour so open water reads as a surface and not as glass.
    float body = smoothstep(0.002, 0.02, d) * 0.12;
    rgb += waterScatter() * body;
    alpha += body;
    rgb = mix(rgb, foamCol, fm);
    alpha = mix(alpha, 0.95, fm);
    // Night: breaking water glows (bioluminescent plankton).
    float glow = uSunCol.w * smoothstep(0.18, 0.7, fl.b + edgeFoam * 0.4) * (0.4 + 0.6 * cells);
    rgb += vec3(0.10, 0.65, 1.0) * glow * 1.3;
    alpha = max(alpha, glow * 0.6);
    float edge = smoothstep(0.00012, 0.0005, d);
    oColor = vec4(rgb * edge, clamp(alpha, 0.0, 1.0) * edge);
}
)";

// ---------------- Meshes ----------------
static const char* kMeshVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec4 aCol;
uniform mat4 uModel;
out vec3 vNrm;
out vec4 vCol;
out vec3 vObj;
out vec3 vWorld;
out vec3 vView;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vNrm = mat3(uModel) * aNrm;
    vCol = vec4(pow(aCol.rgb, vec3(2.2)), aCol.a);
    vObj = aPos;
    vWorld = wp.xyz;
    vView = uCamPos[VIEW_ID].xyz - wp.xyz;
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

static const char* kMeshFS = R"(
uniform int uMat;      // 0 plastic, 1 wood, 2 unlit, 3 shadow, 4 rock, 5 cloth (two-sided, translucent)
uniform vec4 uTint;    // rgb + mix amount
uniform vec4 uExtra;   // x brightness, y alpha, z rim highlight, w wood half-width
in vec3 vNrm;
in vec4 vCol;
in vec3 vObj;
in vec3 vWorld;
in vec3 vView;
void shade() {
    vec3 N = normalize(vNrm);
    if (!gl_FrontFacing) N = -N;
    vec3 base = vCol.rgb;
    if (uMat == 3) { oColor = vec4(0.0, 0.0, 0.0, vCol.a * uExtra.y); return; }
    if (uMat == 6) { oColor = vec4(0.0); return; }   // a hole in the picture: passthrough shows the real hand
    if (uMat == 1) {
        bool side = abs(vObj.x) > uExtra.w;
        float along = side ? vObj.z : vObj.x;
        float across = side ? vObj.x : vObj.z;
        float g = across * 140.0 + vObj.y * 50.0 + vnoise(vec2(along * 7.0, across * 30.0)) * 3.0;
        float rings = 0.5 + 0.5 * sin(g * 6.2831);
        base *= (0.82 + 0.22 * rings) * (0.92 + 0.16 * vnoise(vec2(along * 40.0, across * 300.0)));
    }
    vec3 simP = toSim(vWorld);
    vec3 nSim = normalize(mat3(uWorldToSim) * N);
    if (uMat == 4) {
        // Rock: mottled, sand caught on the flat tops, darker where it has been wet.
        float mott = vnoise(simP.xz * 300.0 + simP.y * 200.0) * 0.5 + vnoise(simP.xz * 70.0) * 0.5;
        base *= 0.85 + 0.3 * mott;
        float dust = smoothstep(0.72, 0.92, nSim.y) * smoothstep(0.35, 0.6, vnoise(simP.xz * 160.0));
        base = mix(base, vec3(0.80, 0.66, 0.44), dust * 0.8);
        float wetLine = uSkyCol.w > 0.0 ? smoothstep(uSkyCol.w + 0.004, uSkyCol.w - 0.001, simP.y) : 0.0;
        base *= mix(1.0, 0.6, wetLine);
    }
    base = mix(base, uTint.rgb, uTint.a);
    if (uMat == 7) {
        // A heap of loose stuff (sand, soil, snow): every grain a little lighter or darker than the next, the lumps
        // shaded by the mesh. The grains ride with the heap, so they do not swim as the hand moves.
        float grain = hash12(floor(vObj.xz * 36.0) + floor(vObj.y * 16.0) * 13.0);
        float fleck = step(0.93, hash12(floor(vObj.xz * 23.0) + 71.0));
        base = uTint.rgb * vCol.rgb * (0.74 + 0.44 * grain + 0.30 * fleck);
    }
    if (uMat == 2) {
        if (uExtra.z > 0.0) {   // a ghost: one soft cool silhouette, brighter and more solid at its edge
            float e = pow(1.0 - abs(dot(N, normalize(vView))), 2.0);
            oColor = vec4(base * uExtra.x * (0.85 + 0.55 * e), vCol.a * uExtra.y * (0.45 + 0.75 * e));
            return;
        }
        oColor = vec4(base * uExtra.x, vCol.a * uExtra.y); return;
    }
    // Moonmist Clay: no colour straight from the tube and nothing shiny. Toy primaries settle into slate blue,
    // mustard and brick; light wraps round the form; the sky puts a soft cool edge on it.
    if (uMat != 4 && uMat != 7) {
        float bl = dot(base, vec3(0.30, 0.59, 0.11));
        base = mix(vec3(bl), base, 0.78) * 0.90;
    }
    vec3 L = uLightDir.xyz;
    vec3 V = normalize(vView);
    float ndl = dot(N, L);
    float shadow = sunShadow(vWorld, N);
    float diff = (uMat == 4 || uMat == 7) ? max(ndl, 0.0) : clamp((ndl + 0.30) / 1.30, 0.0, 1.0);
    if (uMat == 5) diff = max(ndl, 0.0) + max(-ndl, 0.0) * 0.45;
    vec3 col = base * (uSunCol.rgb * diff * shadow + hemi(N) * (uMat == 4 ? 0.85 : 1.0));
    if (uMat != 4) col += base * uSunCol.rgb * vec3(1.0, 0.84, 0.66) * (0.22 * (1.0 - shadow) * max(diff, 0.35));   // warm bounce in shade
    float specK = uMat == 0 ? 0.07 : 0.04;
    col += specK * uSunCol.rgb * shadow * pow(max(dot(N, normalize(L + V)), 0.0), uMat == 0 ? 14.0 : 12.0);
    float edge = pow(1.0 - max(dot(N, V), 0.0), 3.0);
    if (uMat != 7) col += base * (uSkyCol.rgb * 0.45 + uSunCol.rgb * 0.06) * edge;
    col += uExtra.z * vec3(1.0, 0.85, 0.5) * pow(1.0 - max(dot(N, V), 0.0), 2.0);
    col += torches(simP, nSim, base);
    if (uSkyCol.w > 0.0 || uMat == 4) col = waterColumn(col, simP, normalize(mat3(uWorldToSim) * V), shadow);
    oColor = vec4(col * uExtra.x, uExtra.y);
}
)";

// ---------------- Skinned creatures (creature_asset.h): bone palette + one texture ----------------
static const char* kSkinVS = R"(
// Skinned creatures, instanced. Every creature's bones for this frame are one row of a float texture: three texels
// a bone (the rows of a 3x4 matrix that already includes the creature's place in the world).
// Light that changes slowly over a body 4 cm tall is worked out here, per vertex, and interpolated: the sky and
// ground ambient, the lanterns, and where the point falls in the shadow map.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aJoints;
layout(location = 4) in vec4 aWeights;
layout(location = 5) in vec4 aInst;        // per creature: palette row, spirit (1 wandering .. 0 bloomed), grey, 1 if its bones carry tints
uniform highp sampler2D uPalette;
uniform vec4 uToon;                        // x light bands (0 off), y ink width / distance, z 1 in the ink pass
out vec3 vNrm;
out vec2 vUV;
out vec3 vWorld;
out vec3 vView;
out float vSpirit;
out float vGrey;
out vec4 vPart;                             // a plant's part: rgb multiplies its colour, a dries it to brown
out vec3 vAmb;
out vec3 vLamp;
out vec4 vShadow;
void main() {
    int row = int(aInst.x + 0.5);
    ivec4 j = ivec4(aJoints + 0.5) * 3;
    vPart = vec4(1.0, 1.0, 1.0, 0.0);
    if (aInst.w > 0.5) {   // a plant split into parts: one tint texel a bone, after the bones' rows
        ivec4 jt = ivec4(aJoints + 0.5) + 96;
        vPart = texelFetch(uPalette, ivec2(jt.x, row), 0) * aWeights.x;
        if (aWeights.y > 0.0) vPart += texelFetch(uPalette, ivec2(jt.y, row), 0) * aWeights.y;
        if (aWeights.z > 0.0) vPart += texelFetch(uPalette, ivec2(jt.z, row), 0) * aWeights.z;
        if (aWeights.w > 0.0) vPart += texelFetch(uPalette, ivec2(jt.w, row), 0) * aWeights.w;
    }
    // Weights come sorted, heaviest first, and rigid parts (shell, eyes) hang on one bone: stop at the first zero.
    vec4 r0 = texelFetch(uPalette, ivec2(j.x, row), 0) * aWeights.x;
    vec4 r1 = texelFetch(uPalette, ivec2(j.x + 1, row), 0) * aWeights.x;
    vec4 r2 = texelFetch(uPalette, ivec2(j.x + 2, row), 0) * aWeights.x;
    if (aWeights.y > 0.0) {
        r0 += texelFetch(uPalette, ivec2(j.y, row), 0) * aWeights.y;
        r1 += texelFetch(uPalette, ivec2(j.y + 1, row), 0) * aWeights.y;
        r2 += texelFetch(uPalette, ivec2(j.y + 2, row), 0) * aWeights.y;
        if (aWeights.z > 0.0) {
            r0 += texelFetch(uPalette, ivec2(j.z, row), 0) * aWeights.z;
            r1 += texelFetch(uPalette, ivec2(j.z + 1, row), 0) * aWeights.z;
            r2 += texelFetch(uPalette, ivec2(j.z + 2, row), 0) * aWeights.z;
            if (aWeights.w > 0.0) {
                r0 += texelFetch(uPalette, ivec2(j.w, row), 0) * aWeights.w;
                r1 += texelFetch(uPalette, ivec2(j.w + 1, row), 0) * aWeights.w;
                r2 += texelFetch(uPalette, ivec2(j.w + 2, row), 0) * aWeights.w;
            }
        }
    }
    vec4 p = vec4(aPos, 1.0);
    vec4 wp = vec4(dot(r0, p), dot(r1, p), dot(r2, p), 1.0);
    vNrm = vec3(dot(r0.xyz, aNrm), dot(r1.xyz, aNrm), dot(r2.xyz, aNrm));
    // The ink pass: the body pushed out along its normal by a constant angle as seen from the eye (back faces only
    // are drawn, so what shows is a line round the silhouette and the inner folds).
    if (uToon.z > 0.5) wp.xyz += normalize(vNrm) * uToon.y * length(uCamPos[VIEW_ID].xyz - wp.xyz);
    vUV = aUV;
    vWorld = wp.xyz;
    vView = uCamPos[VIEW_ID].xyz - wp.xyz;
    vSpirit = aInst.y;
    vGrey = aInst.z;
    vec3 nW = normalize(vNrm);
    vAmb = mix(uGroundCol.rgb, uSkyCol.rgb, nW.y * 0.5 + 0.5);
    vec3 simP = (uWorldToSim * wp).xyz;
    vec3 nSim = normalize(mat3(uWorldToSim) * nW);
    vec3 acc = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        if (k >= uGrid.z) break;
        vec3 d = uPointPos[k].xyz - simP;
        float att = max(0.0, 1.0 - dot(d, d) / (uPointPos[k].w * uPointPos[k].w));
        acc += uPointCol[k].rgb * att * att * max(dot(nSim, normalize(d)), 0.0);
    }
    vLamp = acc;
    vShadow = uLightVP * vec4(wp.xyz + nW * 0.0006, 1.0);
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

// uExtra: x brightness, y alpha, z rim, w clay (0 smooth toy .. 1 stop-motion clay: wrap light, grain, low gloss).
static const char* kSkinFS = R"(
uniform mediump sampler2D uAlbedo;     // sRGB texture: sampled as linear
uniform vec4 uTint;                    // rgb: a spirit's light; a: 1 = the fast path (see below)
uniform vec4 uExtra;
uniform vec4 uToon;                    // x light bands (0: the clay look), z 1 in the ink pass
in vec3 vNrm;
in vec2 vUV;
in vec3 vWorld;
in vec3 vView;
in float vSpirit;
in float vGrey;
in vec4 vPart;
in vec3 vAmb;
in vec3 vLamp;
in vec4 vShadow;
// The sun's shadow from a shadow-map position worked out per vertex.
float sunShadowAt(vec4 lp) {
    if (uLightSim.w < 0.5) return 1.0;
    vec3 c = lp.xyz / lp.w * 0.5 + 0.5;
    if (c.x <= 0.0 || c.y <= 0.0 || c.x >= 1.0 || c.y >= 1.0 || c.z >= 1.0) return 1.0;
    float ts = 1.8 / float(textureSize(uShadow, 0).x);   // a wider kernel: soft painted shadow edges
    float z = c.z - 0.0006;
    float s = texture(uShadow, vec3(c.xy + vec2(-0.7, -0.3) * ts, z));
    s += texture(uShadow, vec3(c.xy + vec2(0.3, -0.7) * ts, z));
    s += texture(uShadow, vec3(c.xy + vec2(0.7, 0.3) * ts, z));
    s += texture(uShadow, vec3(c.xy + vec2(-0.3, 0.7) * ts, z));
    return s * 0.25;
}
void shade() {
    vec3 N = normalize(vNrm);
    if (!gl_FrontFacing) N = -N;
    if (uExtra.w < 0.0) {
        // Cobalt glass transmits the contents and the garden. The curved foot and side walls
        // catch more sky light at grazing angles than the thin, forward-facing wall.
        vec3 V = normalize(vView);
        vec3 ink = texture(uAlbedo, vUV - vec2(1.0, 0.0)).rgb;
        float rim = pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 2.4);
        float glint = pow(max(dot(N, normalize(uLightDir.xyz + V)), 0.0), 85.0);
        float alpha = 0.64 + 0.30 * rim;
        vec3 col = ink * (0.28 + 0.65 * vAmb + 0.20 * uSunCol.rgb) + 0.16 * rim * uSkyCol.rgb + 0.55 * glint * uSunCol.rgb;
        oColor = vec4(col * alpha, alpha);
        return;
    }
    vec3 base = texture(uAlbedo, vUV).rgb;
    base *= vPart.rgb;                                                     // (a plant's part: an unripe fruit is greener)
    float lum = dot(base, vec3(0.3, 0.6, 0.1));
    base = mix(base, vec3(0.50, 0.34, 0.13) * (0.35 + 1.25 * lum), vPart.a);   // and a wilted leaf dries to brown
    if (vGrey > 2.0) base = mix(base, vec3(0.34, 0.23, 0.15) * (0.45 + 0.75 * lum), 0.94);        // weathered wood (the overgrown start's log)
    else if (vGrey > 1.01) base = mix(base, vec3(0.30, 0.315, 0.36) * (0.42 + 0.60 * lum), 0.88); // weathered slate (its stones)
    else base = mix(base, vec3(lum), vGrey * 0.85);   // a resident gone grey (its home is missing)
    float spirit = vSpirit;                 // 1: a wandering spirit, a faint cool light .. 0: bloomed
    float clay = uExtra.w;
    vec3 L = uLightDir.xyz;
    vec3 V = normalize(vView);
    float ndl = dot(N, L);
    float shadow;
    vec3 amb, lamp;
    if (uTint.a > 0.5) {
        // The fast path: the clay grain is baked into the texture (it stays on the body and fades cleanly with
        // distance), and ambient light, lantern light and the shadow-map position come from the vertices.
        shadow = sunShadowAt(vShadow);
        amb = vAmb;
        lamp = base * vLamp;
    } else {
        // Everything per pixel (kept to compare against: Renderer::skinFast = 0).
        vec3 simP = toSim(vWorld);
        vec3 nSim = normalize(mat3(uWorldToSim) * N);
        float grain = vnoise(simP.xz * 900.0 + simP.y * 700.0) * 0.5 + vnoise(vec2(simP.x + simP.z, simP.y) * 2300.0) * 0.5;
        base *= mix(1.0, 0.91 + 0.18 * grain, clay);
        shadow = sunShadow(vWorld, N);
        amb = hemi(N);
        lamp = torches(simP, nSim, base);
    }
    vec3 col;
    if (uToon.z > 0.5) {
        // The ink line: the body's own colour, very dark, a touch of the ambient so it is not dead black.
        oColor = vec4(base * (vec3(0.16, 0.13, 0.15) + amb * 0.10) * uExtra.x, uExtra.y);
        return;
    }
    if (uToon.x > 0.5) {
        // Toon light: the sun in two or three flat bands with soft, anti-aliased edges; the shaded side takes a cool
        // violet (the brand's dusky violet), the lit side the sun; a crisp rim from the sky and a small highlight.
        // Mode 1: two bands with a wide, soft edge (painted); mode 2: three crisp bands (cel).
        float e = uToon.x < 1.5 ? 0.16 : max(fwidth(ndl) * 1.2, 0.015);
        float sh = smoothstep(0.30, 0.70, shadow);
        float ramp;
        if (uToon.x < 1.5) ramp = smoothstep(0.0 - e, 0.0 + e, ndl);
        else ramp = 0.5 * smoothstep(-0.30 - e, -0.30 + e, ndl) + 0.5 * smoothstep(0.38 - e, 0.38 + e, ndl);
        ramp *= sh;
        vec3 shadeTint = vec3(0.66, 0.62, 0.86);
        vec3 lit = base * (uSunCol.rgb * 0.92 + amb);
        vec3 shade = base * (amb * 1.20 + uSunCol.rgb * 0.10) * shadeTint;
        col = mix(shade, lit, ramp);
        float fr = 1.0 - max(dot(N, V), 0.0);
        float er = max(fwidth(fr), 0.01);
        col += base * (uSkyCol.rgb * 0.45 + uSunCol.rgb * 0.10) * smoothstep(0.66 - er, 0.66 + er, fr) * (0.35 + 0.65 * ramp);
        if (uToon.x > 1.5) {
            // Cel only: a small highlight in the body's own colour (a white one drew grey ovals on dark fur).
            float nh = max(dot(N, normalize(L + V)), 0.0);
            float eh = max(fwidth(nh), 0.004);
            col += base * uSunCol.rgb * 0.35 * smoothstep(0.975 - eh, 0.975 + eh, nh) * ramp;
        }
        col += lamp;
    } else {
        float diff = mix(max(ndl, 0.0), clamp((ndl + 0.35) / 1.35, 0.0, 1.0), clay);
        col = base * (uSunCol.rgb * diff * shadow + amb);
        col += mix(0.25, 0.05, clay) * uSunCol.rgb * shadow * pow(max(dot(N, normalize(L + V)), 0.0), mix(48.0, 10.0, clay));
        col += base * (uExtra.z + uSkyCol.rgb * 0.6 + uSunCol.rgb * 0.08) * pow(1.0 - max(dot(N, V), 0.0), 3.0);
        col += lamp;
    }
    if (uSkyCol.w > 0.0) col = waterColumn(col, toSim(vWorld), normalize(mat3(uWorldToSim) * V), shadow);
    if (spirit > 0.001) {
        // Light from within: bright at the rim, a little of its true colour showing through, see-through.
        float rim = pow(1.0 - max(dot(N, V), 0.0), 1.6);
        float lum = dot(base, vec3(0.3, 0.6, 0.1));
        vec3 glow = uTint.rgb * (0.30 + 1.25 * rim) + base * 0.25 + vec3(lum) * 0.15;
        float pulse = 0.92 + 0.08 * sin(uLightDir.w * 2.3 + toSim(vWorld).x * 40.0);
        col = mix(col, glow * pulse / max(uGroundCol.w, 0.2), spirit);
        float alpha = mix(1.0, 0.34 + 0.50 * rim, spirit);
        oColor = vec4(col * uExtra.x * alpha, alpha * uExtra.y);
        return;
    }
    oColor = vec4(col * uExtra.x, uExtra.y);
}
)";

// ---------------- Branded UI (game/ui.h): textured quads from the atlas, placed in the world ----------------
static const char* kUiVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aCol;
layout(location = 3) in vec4 aFx;      // x: slate turns teal (chosen), y: warm lantern glow (hover)
out vec2 vUV;
out vec4 vCol;
out vec2 vFx;
void main() {
    vUV = aUV;
    vCol = vec4(pow(aCol.rgb, vec3(2.2)), aCol.a);
    vFx = aFx.xy;
    gl_Position = uViewProj[VIEW_ID] * vec4(aPos, 1.0);
}
)";

// The art is shown as painted (the tone mapping every shader ends with is undone first), dimmed and cooled by the
// time of day so that the UI sits in the room, and warmed again by a lantern glow where it is hovered.
static const char* kUiFS = R"(
uniform mediump sampler2D uAtlas;      // premultiplied, linear after the sRGB decode
in vec2 vUV;
in vec4 vCol;
in vec2 vFx;
vec3 invAces(vec3 y) {
    y = clamp(y, 0.0, 0.79);
    vec3 a = 2.43 * y - 2.51, b = 0.59 * y - 0.03, c = 0.14 * y;
    return (-b - sqrt(max(b * b - 4.0 * a * c, 0.0))) / (2.0 * a);
}
void shade() {
    vec4 t = texture(uAtlas, vUV);
    float a = max(t.a, 1e-4);
    vec3 s = t.rgb / a;
    float mx = max(s.r, max(s.g, s.b)), mn = min(s.r, min(s.g, s.b));
    float slate = (1.0 - smoothstep(0.02, 0.07, mx - mn)) * (1.0 - smoothstep(0.08, 0.20, mx));
    s = mix(s, vec3(0.010, 0.135, 0.115) * (0.55 + 9.0 * mx), slate * vFx.x);
    s += vFx.y * vec3(1.0, 0.70, 0.30) * (0.035 + 0.30 * mx);
    float night = uSunCol.w;
    vec3 light = mix(vec3(1.0), vec3(0.50, 0.58, 0.74), night);
    light += vFx.y * vec3(0.30, 0.20, 0.08) * night;
    vec3 col = s * vCol.rgb * light;
    float alpha = t.a * vCol.a;
    oGrade = 0.0;   // the art is already in the brand's colours
    oColor = vec4(invAces(col) / max(uGroundCol.w, 0.01) * alpha, alpha);
}
)";

// ---------------- Instanced decorations (plants, coral, shells) ----------------
static const char* kInstVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec4 aCol;
layout(location = 3) in vec4 iPos;    // sim x, sim z, yaw, scale
layout(location = 4) in vec4 iData;   // root y, fade, sway, tint
uniform highp sampler2D uState;
uniform mediump sampler2D uFlow;
uniform mediump sampler2D uIrr;
out vec3 vCol;
// Plants are lit per vertex from the light baked for the ground they stand on.
void main() {
    ivec2 cell = clamp(ivec2(iPos.xy / uParams.y), ivec2(0), uGrid.xy - 1);
    vec4 st = texelFetch(uState, cell, 0);
    float s = iPos.w * iData.y;
    float cy = cos(iPos.z), sy = sin(iPos.z);
    float droop = iData.z < 0.0 ? 1.0 : 0.0;          // a sick plant: sway is sent as -(sway + 1)
    float swayK = iData.z < 0.0 ? -iData.z - 1.0 : iData.z;
    vec3 p = aPos * s;
    p.z += droop * p.y * p.y * 22.0;                  // it leans over, more toward the top
    p.y *= 1.0 - 0.25 * droop;
    p.xz = vec2(cy * p.x - sy * p.z, sy * p.x + cy * p.z);
    vec3 n = aNrm;
    n.xz = vec2(cy * n.x - sy * n.z, sy * n.x + cy * n.z);
    // Sway: wind on land, the current (and a slow surge) under water.
    float t = uLightDir.w;
    float bend = aPos.y * aPos.y * 900.0 * swayK;
    vec2 wind = vec2(sin(t * 1.9 + iPos.x * 37.0 + iPos.y * 23.0), cos(t * 1.4 + iPos.x * 29.0)) * 0.0012;
    if (swayK > 1.5) {
        vec2 vel = (texelFetch(uFlow, cell, 0).rg - 0.5) * 4.0;
        wind = vel * 0.012 + vec2(sin(t * 0.9 + iPos.x * 20.0), cos(t * 0.7 + iPos.y * 20.0)) * 0.0016;
    }
    p.xz += wind * bend;
    vec3 simP = vec3(iPos.x, st.r - 0.0008 * iPos.w, iPos.y) + p;
    vec4 wp = uSimToWorld * vec4(simP, 1.0);

    vec4 ir = texelFetch(uIrr, cell, 0);
    vec3 irr = ir.rgb * ir.rgb * 4.0;
    float ndl = dot(normalize(mat3(uSimToWorld) * n), uLightDir.xyz);
    float facing = 0.80 + 0.22 * ndl;                                   // leaves pass light: gentle falloff
    float ao = mix(0.55, 1.0, clamp(aPos.y / 0.03, 0.0, 1.0));          // the base of a clump is in its own shade
    // Painted like the set: colour pulled a little toward moss, roots deep and cool, tips light and warm.
    vec3 base = pow(aCol.rgb, vec3(2.2));
    float bl = dot(base, vec3(0.30, 0.59, 0.11));
    base = mix(vec3(bl), base, 0.86) * vec3(0.90, 0.95, 0.86);
    base *= mix(vec3(0.46, 0.66, 0.60), vec3(1.10, 1.06, 0.80), clamp(aPos.y / 0.022, 0.0, 1.0));
    // Grass on dry ground goes olive and straw at the tips (an abandoned plot, a lawn left unwatered).
    float dry = 1.0 - smoothstep(0.05, 0.16, st.b);
    base = mix(base, vec3(0.110, 0.112, 0.046) * mix(0.70, 1.35, clamp(aPos.y / 0.03, 0.0, 1.0)), dry * 0.60);   // dry blades olive, lighter at the root
    float petal = step(aCol.a, 0.5);                   // petals and caps: their own colour, untouched
    base = mix(base, pow(aCol.rgb, vec3(2.2)), petal);
    vec3 col = base * iData.w * irr * facing * mix(ao, 1.0, petal);
    col += base * petal * uSunCol.w * 0.05;             // and they hold a little light after dark
    // Under water: light lost and gained between here and a seated viewer.
    float depth = st.r + st.g - simP.y;
    if (st.g > 0.00015 && depth > 0.0) {
        vec3 T = exp(-vec3(110.0, 34.0, 19.0) * depth * 2.2);
        vec3 scat = vec3(0.010, 0.11, 0.15) * (uSunCol.rgb * 0.5 + uSkyCol.rgb * 1.2);
        col = col * T + scat * (1.0 - T);
    }
    vCol = col;
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

static const char* kInstFS = R"(
in vec3 vCol;
void shade() { oColor = vec4(vCol, 1.0); }
)";

// ---------------- Atmosphere: ground mist and glow ----------------
// Mist is a few flat sheets over the plot. Each knows how high the ground under it is (the sim's height texture), so
// it lies thick in the hollows and over the pond, thins to nothing where the land rises through it, and spills a
// little way over the rim. No depth buffer is read. It drifts, takes the sky's colour, and warms near a lantern.
static const char* kMistVS = R"(
uniform vec4 uExtra;   // x density, y sheet height (sim), z how far it spills over the rim, w sheet number
out vec3 vSim;
out vec3 vView;
void main() {
    vec2 c = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
    vSim = vec3(mix(-uExtra.z, uParams.z + uExtra.z, c.x), uExtra.y, mix(-uExtra.z, uParams.w + uExtra.z, c.y));
    vec4 wp = uSimToWorld * vec4(vSim, 1.0);
    vView = uCamPos[VIEW_ID].xyz - wp.xyz;
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";
static const char* kMistFS = R"(
uniform vec4 uExtra;
uniform vec4 uTint;    // rgb: the mist's own tint
in vec3 vSim;
in vec3 vView;
void shade() {
    vec2 uv = clamp(vSim.xz / uParams.zw, 0.0, 1.0);
    vec4 st = texture(uState, uv);
    float ground = st.r + st.g;
    vec2 over = max(max(-vSim.xz, vSim.xz - uParams.zw), 0.0);
    float od = length(over);
    float thick = clamp((uExtra.y - ground) / 0.010, 0.0, 1.0);
    if (od > 0.0) thick = max(thick, 0.75);                    // past the rim nothing holds it down
    float t = uLightDir.w;
    float n = texture(uDetail, vSim.xz * 1.7 + vec2(t * 0.011, t * 0.006) + uExtra.w * 0.31).b *
              texture(uDetail, vSim.zx * 4.3 - vec2(t * 0.017, -t * 0.009)).b;
    float a = uExtra.x * thick * (1.0 - smoothstep(0.0, uExtra.z, od)) * smoothstep(0.03, 0.55, n);
    a *= smoothstep(0.03, 0.14, length(vView));                // never a wall in the face
    vec3 col = (uSkyCol.rgb * 1.5 + uSunCol.rgb * 0.26) * uTint.rgb + torches(vSim, vec3(0.0, 1.0, 0.0), vec3(1.0)) * 0.45;
    oColor = vec4(col * a, a);
}
)";

// Glow: soft round lights that add to the picture: a lantern's halo, a spirit's shine, fireflies. One instanced draw.
static const char* kGlowVS = R"(
layout(location = 0) in vec4 iPosSize;   // sim xyz, radius (m)
layout(location = 1) in vec4 iCol;       // rgb light, a: how much of a bright core it has
out vec2 vUV;
out vec4 vCol;
void main() {
    vec2 c = vec2(float(gl_VertexID & 1) * 2.0 - 1.0, float(gl_VertexID >> 1) * 2.0 - 1.0);
    vec3 wp;
    if (iPosSize.w < 0.0) {   // a contact shadow: lies flat on the ground, a little longer than wide
        wp = (uSimToWorld * vec4(iPosSize.xyz + vec3(c.x * 1.0, 0.0, c.y * 0.82) * -iPosSize.w, 1.0)).xyz;
    } else {
        wp = (uSimToWorld * vec4(iPosSize.xyz, 1.0)).xyz;
        mat4 V = uView[VIEW_ID];
        wp += (vec3(V[0][0], V[1][0], V[2][0]) * c.x + vec3(V[0][1], V[1][1], V[2][1]) * c.y) * iPosSize.w;
    }
    vUV = c;
    vCol = iCol;
    gl_Position = uViewProj[VIEW_ID] * vec4(wp, 1.0);
}
)";
static const char* kGlowFS = R"(
in vec2 vUV;
in vec4 vCol;
void shade() {
    float f = max(1.0 - dot(vUV, vUV), 0.0);
    if (vCol.a < 0.0) { oColor = vec4(0.0, 0.0, 0.0, -vCol.a * f * f * (3.0 - 2.0 * f)); return; }   // shadow: darkens
    float halo = f * f * f;
    float core = pow(f, 24.0) * vCol.a * 6.0;
    oColor = vec4(vCol.rgb * (halo + core), 0.0);
}
)";

// ---------------- Particles ----------------
static const char* kParticleVS = R"(
layout(location = 0) in vec4 iPosSize;
layout(location = 1) in vec4 iVel;      // sim-space velocity, xyz; w = motion-blur seconds
layout(location = 2) in vec4 iColor;
out vec2 vUV;
out vec4 vCol;
out vec3 vSim;
void main() {
    vec2 c = vec2(float(gl_VertexID & 1) * 2.0 - 1.0, float(gl_VertexID >> 1) * 2.0 - 1.0);
    vec3 wp = (uSimToWorld * vec4(iPosSize.xyz, 1.0)).xyz;
    vec3 toCam = normalize(uCamPos[VIEW_ID].xyz - wp);
    vec3 vw = mat3(uSimToWorld) * iVel.xyz;
    vec3 along = vw - toCam * dot(vw, toCam);
    float speed = length(along);
    vec3 axis, side;
    float len = iPosSize.w;
    if (speed * iVel.w > iPosSize.w * 0.5) {
        axis = along / speed;
        side = normalize(cross(axis, toCam));
        len = iPosSize.w + speed * iVel.w;
        wp -= axis * speed * iVel.w * 0.5;  // streak trails behind the particle
    } else {
        mat4 V = uView[VIEW_ID];
        side = vec3(V[0][0], V[1][0], V[2][0]);
        axis = vec3(V[0][1], V[1][1], V[2][1]);
    }
    wp += side * c.x * iPosSize.w + axis * c.y * len;
    vUV = c;
    vCol = vec4(pow(iColor.rgb, vec3(2.2)), iColor.a);
    vSim = iPosSize.xyz;
    gl_Position = uViewProj[VIEW_ID] * vec4(wp, 1.0);
}
)";

static const char* kParticleFS = R"(
in vec2 vUV;
in vec4 vCol;
in vec3 vSim;
void shade() {
    // A visible plant seed is almond-shaped, with a curved crease along its coat.
    bool kernel = abs(vCol.a - 240.0/255.0) < .001;
    vec2 uv = kernel ? mat2(.86,-.51,.51,.86) * vUV : vUV;
    if (kernel) uv.x *= 1.35 + .30 * uv.y;
    float r2 = dot(uv, uv);
    if (r2 > 1.0) discard;
    vec3 n = vec3(uv, sqrt(1.0 - r2));
    float lit = 0.55 + 0.45 * clamp(dot(n, normalize(vec3(-0.4, 0.6, 0.7))), 0.0, 1.0);
    float spec = pow(clamp(dot(n, normalize(vec3(-0.3, 0.5, 1.0))), 0.0, 1.0), 24.0) * (1.0 - vCol.a) * 1.5;
    vec3 amb = uSunCol.rgb * 0.7 + uSkyCol.rgb;
    vec3 col = vCol.rgb * lit * amb + vec3(spec) * amb;
    if (kernel) {
        float seam = (1.0-smoothstep(.035,.13,abs(uv.x-.16*(1.0-uv.y*uv.y)))) *
                     (1.0-smoothstep(.65,.90,abs(uv.y)));
        oColor = vec4(col * (1.0-.46*seam),1.0);
        return;
    }
    // Flames and embers (alpha 0.5 marker) glow on their own.
    if (vCol.a > 0.45 && vCol.a < 0.55) { oColor = vec4(vCol.rgb * 3.0 * (1.0 - r2), 1.0 - r2); return; }
    oColor = vec4(col, max(vCol.a, spec));
}
)";

// ---------------- Shadow map (depth only, single view) ----------------
static const char* kShadowTerrainVS = R"(
uniform highp sampler2D uState;
uniform int uStride;
void main() {
    int nx = uGrid.x, nz = uGrid.y;
    int cols = (nx - 1) / uStride + 1;
    int i = min((gl_VertexID % cols) * uStride, nx - 1);
    int j = min((gl_VertexID / cols) * uStride, nz - 1);
    vec4 st = texelFetch(uState, ivec2(i, j), 0);
    vec3 p = vec3((float(i) + 0.5) * uParams.y, st.r, (float(j) + 0.5) * uParams.y);
    gl_Position = uLightVP * (uSimToWorld * vec4(p, 1.0));
}
)";
static const char* kShadowMeshVS = R"(
layout(location = 0) in vec3 aPos;
uniform mat4 uModel;
void main() { gl_Position = uLightVP * (uModel * vec4(aPos, 1.0)); }
)";
static const char* kShadowSkinVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec4 aJoints;
layout(location = 4) in vec4 aWeights;
layout(location = 5) in vec4 aInst;
uniform highp sampler2D uPalette;
void main() {
    int row = int(aInst.x + 0.5);
    ivec4 j = ivec4(aJoints + 0.5) * 3;
    // Weights come sorted, heaviest first, and rigid parts (shell, eyes) hang on one bone: stop at the first zero.
    vec4 r0 = texelFetch(uPalette, ivec2(j.x, row), 0) * aWeights.x;
    vec4 r1 = texelFetch(uPalette, ivec2(j.x + 1, row), 0) * aWeights.x;
    vec4 r2 = texelFetch(uPalette, ivec2(j.x + 2, row), 0) * aWeights.x;
    if (aWeights.y > 0.0) {
        r0 += texelFetch(uPalette, ivec2(j.y, row), 0) * aWeights.y;
        r1 += texelFetch(uPalette, ivec2(j.y + 1, row), 0) * aWeights.y;
        r2 += texelFetch(uPalette, ivec2(j.y + 2, row), 0) * aWeights.y;
        if (aWeights.z > 0.0) {
            r0 += texelFetch(uPalette, ivec2(j.z, row), 0) * aWeights.z;
            r1 += texelFetch(uPalette, ivec2(j.z + 1, row), 0) * aWeights.z;
            r2 += texelFetch(uPalette, ivec2(j.z + 2, row), 0) * aWeights.z;
            if (aWeights.w > 0.0) {
                r0 += texelFetch(uPalette, ivec2(j.w, row), 0) * aWeights.w;
                r1 += texelFetch(uPalette, ivec2(j.w + 1, row), 0) * aWeights.w;
                r2 += texelFetch(uPalette, ivec2(j.w + 2, row), 0) * aWeights.w;
            }
        }
    }
    vec4 p = vec4(aPos, 1.0);
    gl_Position = uLightVP * vec4(dot(r0, p), dot(r1, p), dot(r2, p), 1.0);
}
)";
// A far creature's blob shadow: a unit sphere flattened into a disc low on its body and drawn out away from the sun
// (three matrix rows per instance, Renderer::buildSkinFrame), cast into the shadow map instead of its skinned body.
static const char* kShadowBlobVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 5) in vec4 iRow0;
layout(location = 6) in vec4 iRow1;
layout(location = 7) in vec4 iRow2;
void main() {
    vec4 p = vec4(aPos, 1.0);
    gl_Position = uLightVP * vec4(dot(iRow0, p), dot(iRow1, p), dot(iRow2, p), 1.0);
}
)";
static const char* kShadowInstVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec4 iPos;
layout(location = 4) in vec4 iData;
uniform highp sampler2D uState;
void main() {
    float h = texelFetch(uState, clamp(ivec2(iPos.xy / uParams.y), ivec2(0), uGrid.xy - 1), 0).r;
    float s = iPos.w * iData.y;
    float cy = cos(iPos.z), sy = sin(iPos.z);
    float droop = iData.z < 0.0 ? 1.0 : 0.0;          // a sick plant: sway is sent as -(sway + 1)
    float swayK = iData.z < 0.0 ? -iData.z - 1.0 : iData.z;
    vec3 p = aPos * s;
    p.z += droop * p.y * p.y * 22.0;                  // it leans over, more toward the top
    p.y *= 1.0 - 0.25 * droop;
    p.xz = vec2(cy * p.x - sy * p.z, sy * p.x + cy * p.z);
    vec3 simP = vec3(iPos.x, h, iPos.y) + p;
    gl_Position = uLightVP * (uSimToWorld * vec4(simP, 1.0));
}
)";
static const char* kShadowFS = R"(
void shade() { oColor = vec4(1.0); }
)";

// ---------------- The cozy room (2026-11-22, docs/ux/2026-11-22_vr_room) ----------------
// The workroom's walls, floor and ceiling and the harbour town through the window are paintings, shown as painted (the
// tone mapping undone, like the UI), lit by the hour (uTint) and by warm pools of lantern light (uRoomLight). The town
// crossfades from its day painting (uAlbedo) to its night one (uPalette) by uExtra.y. uExtra.z = 1: the window glass,
// rain on it (aUV is then metres on the glass from its bottom left), premultiplied over what is behind.
static const char* kRoomVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
uniform mat4 uModel;
out vec2 vUV;
out vec3 vWorld;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vUV = aUV;
    vWorld = wp.xyz;
    gl_Position = uViewProj[VIEW_ID] * wp;
}
)";

static const char* kRoomFS = R"(
uniform mediump sampler2D uAlbedo;
uniform mediump sampler2D uPalette;
uniform vec4 uTint;            // rgb: the room's light at this hour
uniform vec4 uExtra;           // x: brightness, y: night (the town), z: 1 = the glass, w: a blur (mip level) for the town's edges
uniform vec4 uRoomLight[3];    // world xyz, w: radius
uniform vec4 uRoomLightCol[3];
in vec2 vUV;
in vec3 vWorld;
vec3 invAcesRoom(vec3 y) {
    y = clamp(y, 0.0, 0.79);
    vec3 a = 2.43 * y - 2.51, b = 0.59 * y - 0.03, c = 0.14 * y;
    return (-b - sqrt(max(b * b - 4.0 * a * c, 0.0))) / (2.0 * a);
}
float rain(vec2 p, float t) {
    // Beads: one in some cells of a 2 cm grid, each a little off centre and its own size.
    vec2 q = p / 0.02;
    vec2 c = floor(q), f = fract(q) - 0.5;
    vec2 o = (vec2(hash12(c + 17.3), hash12(c + 41.9)) - 0.5) * 0.6;
    float r = 0.10 + 0.14 * hash12(c + 5.1);
    float bead = step(0.86, hash12(c)) * (1.0 - smoothstep(r * 0.55, r, length(f - o)));
    // Runs: in some 1.2 cm columns a drop slides down, a thin wet trail above it.
    float col = floor(p.x / 0.012);
    float live = step(0.74, hash12(vec2(col, 3.0)));
    float sp = 0.03 + 0.05 * hash12(vec2(col, 7.0));
    float yh = fract(hash12(vec2(col, 9.0)) - t * sp / 1.3) * 1.3;
    float x = (fract(p.x / 0.012) - 0.5) * 0.012;
    float dy = p.y - yh;
    float head = live * (1.0 - smoothstep(0.0016, 0.0030, length(vec2(x, dy > 0.0 ? dy * 0.8 : dy * 1.6))));
    float trail = live * step(0.0, dy) * (1.0 - smoothstep(0.0, 0.16, dy)) * (1.0 - smoothstep(0.0003, 0.0008, abs(x)));
    return clamp(bead * 0.55 + head + trail * 0.40, 0.0, 1.0);
}
void shade() {
    oGrade = 0.0;   // painted in the brand's colours already
    if (uExtra.z > 0.5) {
        float d = rain(vUV, uLightDir.w);
        float a = 0.035 + 0.22 * d;
        vec3 col = mix(vec3(0.55, 0.62, 0.72), vec3(0.76, 0.82, 0.90), d) * uTint.rgb * 1.3;
        oColor = vec4(invAcesRoom(col) / max(uGroundCol.w, 0.01) * a, a);
        return;
    }
    vec3 s = uExtra.w > 0.0 ? textureLod(uAlbedo, vUV, uExtra.w).rgb : texture(uAlbedo, vUV).rgb;
    if (uExtra.y > 0.0) s = mix(s, uExtra.w > 0.0 ? textureLod(uPalette, vUV, uExtra.w).rgb : texture(uPalette, vUV).rgb, uExtra.y);
    vec3 col = s * uTint.rgb;
    for (int k = 0; k < 3; ++k) {
        vec3 d = uRoomLight[k].xyz - vWorld;
        float att = max(0.0, 1.0 - dot(d, d) / (uRoomLight[k].w * uRoomLight[k].w));
        col += s * uRoomLightCol[k].rgb * att * att;
    }
    oColor = vec4(invAcesRoom(col * uExtra.x) / max(uGroundCol.w, 0.01), 1.0);
}
)";

}  // namespace shaders
