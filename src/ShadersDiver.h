#pragma once

namespace Shaders {

// ============================================================================
// PROCEDURAL SCUBA DIVER SHADERS (OpenGL 3.3 Core — 64-Bone Skeletal Skinning)
// ============================================================================

inline const char* ShadowDiverVert = R"(#version 330 core
layout(location = 0) in vec3  aPos;
layout(location = 4) in uvec4 aBoneIds;
layout(location = 5) in vec4  aBoneWeights;

uniform mat4 uLightSpaceMatrix;
uniform mat4 uBones[64];

void main() {
    uvec4 ids = min(aBoneIds, uvec4(63u));
    mat4 skinMat = uBones[ids.x] * aBoneWeights.x
                 + uBones[ids.y] * aBoneWeights.y
                 + uBones[ids.z] * aBoneWeights.z
                 + uBones[ids.w] * aBoneWeights.w;

    vec4 worldPos = skinMat * vec4(aPos, 1.0);
    gl_Position = uLightSpaceMatrix * worldPos;
}
)";

inline const char* DiverVert = R"(#version 330 core
layout(location = 0) in vec3  aPos;
layout(location = 1) in vec3  aNormal;
layout(location = 2) in vec3  aColor;
layout(location = 3) in float aMatId;
layout(location = 4) in uvec4 aBoneIds;
layout(location = 5) in vec4  aBoneWeights;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform mat4 uBones[64];

out vec3  vWorldPos;
out vec3  vNormal;
out vec3  vColor;
out float vMatId;
out vec4  vLightSpacePos;
out vec3  vBindPos;
out vec3  vBindNormal;
out float vPartZone; // 0 = torso+legs, 1 = arms+hands, 2 = head/hood

void main() {
    uvec4 ids = min(aBoneIds, uvec4(63u));
    mat4 skinMat = uBones[ids.x] * aBoneWeights.x
                 + uBones[ids.y] * aBoneWeights.y
                 + uBones[ids.z] * aBoneWeights.z
                 + uBones[ids.w] * aBoneWeights.w;

    vec4 worldPos = skinMat * vec4(aPos, 1.0);
    vec3 skinnedN = mat3(skinMat) * aNormal;

    vWorldPos      = worldPos.xyz;
    vNormal        = (length(skinnedN) > 0.0001) ? normalize(skinnedN) : vec3(0.0, 1.0, 0.0);
    vColor         = aColor;
    vMatId         = aMatId;
    vLightSpacePos = uLightSpaceMatrix * worldPos;
    vBindPos       = aPos;
    vBindNormal    = aNormal;

    if (ids.x == 5u) {
        vPartZone = 2.0;
    } else if (ids.x >= 6u && ids.x <= 43u) {
        vPartZone = 1.0;
    } else {
        vPartZone = 0.0;
    }

    gl_Position = uViewProj * worldPos;
}
)";

// Split across 4 raw string literals to stay well below MSVC C2026 16KB single-literal limit
#define DEEPDIVE_DIVER_FRAG_PART1 R"(
in vec3  vWorldPos;
in vec3  vNormal;
in vec3  vColor;
in float vMatId;
in vec4  vLightSpacePos;
in vec3  vBindPos;
in vec3  vBindNormal;
in float vPartZone;

uniform sampler2D uRockTex;
uniform sampler2D uShadowMap;
uniform vec3  uCamPos;
uniform vec3  uSunDir;
uniform vec3  uSunColor;
uniform vec3  uWaterColorDeep;
uniform vec3  uWaterColorShallow;
uniform float uVibrance;
uniform float uFogScale;
uniform float uTime;
uniform float uWaterY;
uniform float uFarPlane;
uniform int   uCamAboveWater;
uniform int   uEnableShadows;
uniform int   uLureCount;
uniform vec3  uLurePos[8];

out vec4 FragColor;

float evalWaveSurfY(vec2 wxz, float t) {
    return uWaterY
         + sin(dot(wxz, vec2(0.112, 0.068)) + t * 2.10) * 0.36
         + sin(dot(wxz, vec2(0.082, 0.165)) + t * 2.65) * 0.24
         + cos(dot(wxz, vec2(0.255, -0.035)) + t * 3.25) * 0.14
         + sin(dot(wxz, vec2(-0.125, 0.370)) - t * 4.10) * 0.07;
}

vec4 sampleTriplanar(sampler2D tex, vec3 p, vec3 blend) {
    vec4 tx = texture(tex, p.yz);
    vec4 ty = texture(tex, p.xz);
    vec4 tz = texture(tex, p.xy);
    return tx * blend.x + ty * blend.y + tz * blend.z;
}

vec3 applyVibrance(vec3 col, float vib) {
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    float sat = max(col.r, max(col.g, col.b)) - min(col.r, min(col.g, col.b));
    float boost = mix(vib, 1.0 + (vib - 1.0) * 0.45, sat);
    return clamp(mix(vec3(lum), col, boost), 0.0, 1.25);
}

vec3 computeUnderwaterFogColor(vec3 rayDir, vec3 L, float heightFactor, float abyssMask) {
    float viewUp = clamp(rayDir.y * 0.5 + 0.5, 0.0, 1.0);
    float upBlend = clamp(pow(viewUp, 1.15) * 0.70 + heightFactor * 0.34, 0.0, 1.0);
    vec3 fogCol = mix(uWaterColorDeep * 0.86, uWaterColorShallow * 1.14, upBlend);

    float sunDot = clamp(dot(rayDir, L), 0.0, 1.0);
    float sunGlow = (sunDot * sunDot * sunDot) * 0.38;
    float zenithGlow = smoothstep(0.04, 0.85, rayDir.y) * 0.24 * heightFactor;
    fogCol += uSunColor * (sunGlow + zenithGlow) * (1.0 - abyssMask * 0.92);

    return mix(fogCol, vec3(0.004, 0.014, 0.028), abyssMask * 0.92);
}

vec3 computeDayAerialHaze(vec3 rayDir, vec3 L) {
    float elev = clamp(rayDir.y, 0.0, 1.0);
    vec3 zenith  = vec3(0.032, 0.175, 0.66);
    vec3 midSky  = vec3(0.15,  0.49,  0.95);
    vec3 horizon = vec3(0.74,  0.91,  1.04);

    vec3 haze = mix(horizon, midSky, smoothstep(0.0, 0.24, elev));
    haze = mix(haze, zenith, pow(elev, 0.56));
    float sunDot = clamp(dot(rayDir, L), 0.0, 1.0);
    haze += vec3(2.75, 2.48, 2.02) * (pow(sunDot, 5.0) * 0.16);
    return haze;
}

vec3 applyAboveWaterMist(vec3 litCol, vec3 worldPos, vec3 rayDir, float dist, vec3 L) {
    float y0 = max(uCamPos.y - uWaterY, 0.0);
    float y1 = max(worldPos.y - uWaterY, 0.0);
    float dy = y1 - y0;

    const float k = 0.055;
    float heightIntegral = (abs(dy) > 0.02)
        ? (exp(-k * y0) - exp(-k * y1)) / (k * dy)
        : exp(-k * 0.5 * (y0 + y1));

    float mistNoise = texture(uRockTex, worldPos.xz * 0.0026 + vec2(uTime * 0.0055, uTime * 0.0032)).a;
    float mistMod = mix(0.84, 1.18, mistNoise);

    float effDist  = max(dist - 32.0, 0.0);
    float tauAir   = dist * 0.00046;
    float tauMist  = effDist * 0.00092 * heightIntegral * mistMod;
    float tauTotal = tauAir + tauMist;

    float fogFactor = 1.0 - exp(-tauTotal);
    float farFade = smoothstep(uFarPlane * 0.80, uFarPlane * 0.98, dist);
    fogFactor = clamp(max(fogFactor, farFade), 0.0, 1.0);

    vec3 airHaze = computeDayAerialHaze(rayDir, L);
    float sunDot = clamp(dot(rayDir, L), 0.0, 1.0);
    vec3 marineMistCol = vec3(0.76, 0.91, 1.02) + vec3(2.75, 2.48, 2.02) * (pow(sunDot, 5.0) * 0.16);

    float mistShare = clamp(tauMist / max(tauTotal, 0.0001), 0.0, 1.0);
    float colorBlend = mix(mistShare * 0.72, 0.74, farFade);
    vec3 finalHazeCol = mix(airHaze, marineMistCol, colorBlend);

    return mix(litCol, finalHazeCol, fogFactor);
}

float sampleDiverShadow(vec4 lightSpacePos, vec3 N, vec3 L) {
    if (uEnableShadows == 0) return 1.0;
    vec3 projCoords = lightSpacePos.xyz / max(lightSpacePos.w, 0.0001);
    projCoords = projCoords * 0.5 + 0.5;
    if (projCoords.z > 0.999 || projCoords.x < 0.001 || projCoords.x > 0.999
        || projCoords.y < 0.001 || projCoords.y > 0.999) {
        return 1.0;
    }

    float bias = max(0.0035 * (1.0 - clamp(dot(N, L), 0.0, 1.0)), 0.0012);
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float d = texture(uShadowMap, projCoords.xy + vec2(x, y) * texelSize * 1.8).r;
            shadow += (projCoords.z - bias > d) ? 0.24 : 1.0;
        }
    }
    return shadow / 9.0;
}

float aaStep(float sdf) {
    float w = max(fwidth(sdf), 0.0022);
    return smoothstep(-w, w, sdf);
}
)"

#define DEEPDIVE_DIVER_FRAG_LOGO R"(
float sdSegSq(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    vec2 d = pa - ba * h;
    return dot(d, d);
}

float sdRoundBox2D(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// Exact symmetric diving whale-fluke SDF matching AppIcon.h [0..100] coordinate space
float sdWhaleFluke(vec2 p) {
    vec2 q = vec2(abs(p.x - 50.0), p.y);
    const int N = 16;
    vec2 poly[N];
    poly[0]  = vec2(0.00, 36.50);
    poly[1]  = vec2(5.20, 32.78);
    poly[2]  = vec2(11.26, 30.15);
    poly[3]  = vec2(17.44, 28.81);
    poly[4]  = vec2(23.22, 28.74);
    poly[5]  = vec2(28.13, 29.87);
    poly[6]  = vec2(31.50, 32.00);
    poly[7]  = vec2(26.60, 36.61);
    poly[8]  = vec2(19.77, 40.48);
    poly[9]  = vec2(12.43, 42.98);
    poly[10] = vec2(6.00, 44.50);
    poly[11] = vec2(4.73, 48.52);
    poly[12] = vec2(4.48, 55.02);
    poly[13] = vec2(4.94, 61.77);
    poly[14] = vec2(5.50, 68.00);
    poly[15] = vec2(0.00, 68.00);

    float d2 = 1e9;
    float s  = 1.0;
    for (int i = 0; i < N - 1; ++i) {
        vec2 a = poly[i];
        vec2 b = poly[i + 1];
        d2 = min(d2, sdSegSq(q, a, b));

        bool c1 = (q.y >= a.y);
        bool c2 = (q.y <  b.y);
        bool c3 = ((b.x - a.x) * (q.y - a.y) > (b.y - a.y) * (q.x - a.x));
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) {
            s = -s;
        }
    }
    return s * sqrt(d2);
}

// Evaluates monochrome / suit-accent Deep Dive emblem in [0..100] space (y top-to-bottom).
// Returns vec3(inkAlpha, highlightWeight, badgeInteriorMask).
vec3 evalDeepDiveLogo(vec2 p, float pxW) {
    float dBadge = sdRoundBox2D(p - vec2(50.0, 50.0), vec2(45.5, 45.5), 21.5);
    float badgeInside = 1.0 - smoothstep(-pxW, pxW, dBadge);
    float borderMask  = 1.0 - smoothstep(-pxW, pxW, abs(dBadge) - 1.75);

    if (badgeInside < 0.001 && borderMask < 0.001) {
        return vec3(0.0);
    }

    // Inner depth-gauge ring + 3 compass ticks
    float dRing = abs(length(p - vec2(50.0, 48.0)) - 34.5) - 0.95;
    float dTick = sqrt(min(
        sdSegSq(p, vec2(50.0, 11.2), vec2(50.0, 16.0)),
        min(sdSegSq(p, vec2(86.8, 48.0), vec2(82.0, 48.0)),
            sdSegSq(p, vec2(13.2, 48.0), vec2(18.0, 48.0)))
    )) - 0.95;
    float ringMask = (1.0 - smoothstep(-pxW, pxW, min(dRing, dTick))) * badgeInside;

    // Layered ocean waves in the lower third
    float yBackWave  = 62.2 - 2.6 * sin((p.x - 10.0) * 0.115);
    float yFrontWave = 73.0 + 2.8 * sin((p.x - 5.0)  * 0.112);

    float backWaveFill   = smoothstep(yBackWave - pxW, yBackWave + pxW, p.y) * badgeInside;
    float backWaveCrest  = (1.0 - smoothstep(-pxW, pxW, abs(p.y - yBackWave) - 1.15)) * badgeInside;
    float frontWaveFill  = smoothstep(yFrontWave - pxW, yFrontWave + pxW, p.y) * badgeInside;
    float frontWaveCrest = (1.0 - smoothstep(-pxW, pxW, abs(p.y - yFrontWave) - 1.60)) * badgeInside;

    // Diving whale fluke (stem dives cleanly behind the back wave)
    float dFluke    = sdWhaleFluke(p);
    float flukeMask = (1.0 - smoothstep(-pxW, pxW, dFluke)) * (1.0 - backWaveFill * 0.92) * badgeInside;
    float flukeHi   = clamp(1.0 - (p.y - 28.0) / 34.0, 0.0, 1.0);

    // 4 bioluminescent bubbles
    float dBub = min(
        min(length(p - vec2(28.5, 51.0)) - 2.9, length(p - vec2(73.0, 48.0)) - 2.5),
        min(length(p - vec2(64.5, 22.5)) - 2.1, length(p - vec2(35.5, 21.0)) - 1.8)
    );
    float bubMask = (1.0 - smoothstep(-pxW, pxW, dBub)) * badgeInside;

    float waveTint = backWaveFill * (1.0 - frontWaveFill) * 0.24 + frontWaveFill * 0.12;
    float ink = waveTint;
    ink = max(ink, ringMask * 0.48 * (1.0 - backWaveFill * 0.70));
    ink = max(ink, backWaveCrest * 0.58);
    ink = max(ink, bubMask * 0.85);
    ink = max(ink, borderMask * 0.86);
    ink = max(ink, frontWaveCrest * 0.95);
    ink = max(ink, flukeMask);

    float hi = max(flukeMask * (0.35 + 0.65 * flukeHi), max(frontWaveCrest * 0.65, bubMask * 0.55));
    return vec3(clamp(ink, 0.0, 1.0), clamp(hi, 0.0, 1.0), badgeInside);
}
)"

#define DEEPDIVE_DIVER_FRAG_PART2 R"(
void main() {
    vec3 N = (length(vNormal) > 0.0001) ? normalize(vNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) N = -N;

    vec3 viewVec = uCamPos - vWorldPos;
    float dist = length(viewVec);
    vec3 V = (dist > 0.0001) ? (viewVec / dist) : vec3(0.0, 0.0, 1.0);
    vec3 L = normalize(uSunDir);

    bool isWetsuit = (vMatId < 0.5);
    bool isAccent  = (vMatId > 0.5 && vMatId < 1.5);
    bool isGlass   = (vMatId > 1.5 && vMatId < 2.5);
    bool isMetal   = (vMatId > 2.5 && vMatId < 3.5);
    bool isRubber  = (vMatId > 3.5 && vMatId < 4.5);
    bool isSkin    = (vMatId > 4.5);

    vec3 bindN = (length(vBindNormal) > 0.0001) ? normalize(vBindNormal) : vec3(0.0, 1.0, 0.0);

    // Analytic pixel-crisp wetsuit paneling (zero polygon stair-steps, zero material-ID halo!)
    vec3 surfaceCol = vColor;
    float accentFactor = isAccent ? 1.0 : 0.0;
    float rubberFactor = isRubber ? 1.0 : 0.0;
    float seamDarken   = 1.0;

    if (isWetsuit) {
        vec3 accentCol = clamp(vColor, 0.0, 1.0);
        bool isFemale  = (accentCol.r > accentCol.b);
        float invScale = isFemale ? (1.0 / 0.95) : (1.0 / 1.06);
        vec3 bp = vBindPos * invScale;
        float ax = abs(bp.x);
        float outX = (bp.x >= 0.0) ? bindN.x : -bindN.x;
        float bpPix = max(length(fwidth(bp.xy)), 0.00025);

        vec3 suitBase   = isFemale ? vec3(0.095, 0.098, 0.125) : vec3(0.090, 0.106, 0.134);
        vec3 suitPanel  = isFemale ? vec3(0.148, 0.145, 0.178) : vec3(0.138, 0.160, 0.196);
        vec3 padRubber  = vec3(0.068, 0.075, 0.092);
        vec3 accentHi   = mix(accentCol, vec3(1.0), 0.18);

        surfaceCol = suitBase;

        if (vPartZone < 0.5) {
            // --- TORSO + LEGS ---
            float techLeg = smoothstep(-0.52, -0.58, bp.y) * smoothstep(-0.88, -0.84, bp.y);
            float techChest = smoothstep(0.06, 0.10, bp.y) * smoothstep(0.42, 0.38, bp.y)
                            * smoothstep(0.62, 0.48, outX);
            surfaceCol = mix(surfaceCol, suitPanel, clamp(techLeg + techChest * 0.65, 0.0, 1.0));

            // Smooth continuous side accent stripe (armpit -> waist -> outer hip -> outer thigh)
            float yTopTaper = 1.0 - smoothstep(0.455, 0.395, bp.y);
            float yBotTaper = 1.0 - smoothstep(-0.435, -0.320, bp.y);
            float waistPinch = 0.045 * exp(-pow((bp.y - 0.165) / 0.115, 2.0));
            float chestGuard = smoothstep(0.19, 0.30, bp.y) * smoothstep(0.015, 0.085, bp.z) * 0.28;
            float sideThresh = (isFemale ? 0.760 : 0.785) + waistPinch + chestGuard + 0.22 * yBotTaper + 0.18 * yTopTaper;
            float sideEdge = outX - sideThresh;
            float sideCap  = min(0.452 - bp.y, bp.y + 0.440);
            float sideSDF  = min(sideEdge, sideCap * 4.5);
            float sideMask = aaStep(sideSDF);

            // Curved shoulder yoke (strictly above the female bust -> bust stays crisp dark neoprene)
            float spanX = isFemale ? 0.165 : 0.220;
            float xAng  = clamp(ax / spanX, 0.0, 1.0) * 3.1415926;
            float yokeFrontY = (isFemale ? 0.456 : 0.450) + 0.022 * cos(xAng);
            float yokeBackY  = 0.440 + 0.016 * cos(xAng);
            float yokeBotY   = mix(yokeBackY, yokeFrontY, smoothstep(-0.25, 0.25, bindN.z));
            float yokeSDF    = min(bp.y - yokeBotY, 0.538 - bp.y);
            float yokeMask   = aaStep(yokeSDF);

            // Neck collar accent ring & ankle cuff accent rings
            float collarSDF  = 0.010 - abs(bp.y - 0.562);
            float collarMask = aaStep(collarSDF);

            float ankleSDF   = 0.015 - abs(bp.y + 0.865);
            float ankleMask  = aaStep(ankleSDF);

            // Smooth oval dark-rubber knee pads (zero metallic/glass halo)
            vec2 kpCoord = vec2((bp.y + 0.486) / 0.052, (1.0 - clamp(bindN.z, 0.0, 1.0)) / 0.38);
            float kpSDF  = (1.0 - length(kpCoord)) * 0.06;
            float kpMask = aaStep(kpSDF) * smoothstep(0.15, 0.30, bindN.z);

            float combAccent = max(max(sideMask, yokeMask), max(collarMask, ankleMask));
            vec3 accTint = mix(accentCol, accentHi, smoothstep(0.42, 0.55, bp.y) * 0.35);

            surfaceCol   = mix(surfaceCol, accTint, combAccent);
            surfaceCol   = mix(surfaceCol, padRubber, kpMask);
            accentFactor = combAccent;
            rubberFactor = kpMask;

            // --- DEEP DIVE WETSUIT LOGOS (left chest small + centered back large) ---
            vec3 logoRes = vec3(0.0);

            float frontMask = smoothstep(0.25, 0.55, bindN.z);
            if (frontMask > 0.001) {
                vec2 chestCenter = isFemale ? vec2(0.054, 0.400) : vec2(0.068, 0.392);
                vec2 chestHalf   = isFemale ? vec2(0.0195, 0.0170) : vec2(0.0225, 0.0215);
                vec2 cUV = (bp.xy - chestCenter) / chestHalf;
                if (abs(cUV.x) < 1.12 && abs(cUV.y) < 1.12) {
                    vec2 iconP = vec2(50.0 + cUV.x * 50.0, 50.0 - cUV.y * 50.0);
                    float pxW = clamp(bpPix * (50.0 / chestHalf.x) * 0.90, 0.32, 3.2);
                    logoRes = evalDeepDiveLogo(iconP, pxW) * frontMask;
                }
            }

            float backMask = smoothstep(-0.30, -0.60, bindN.z);
            if (backMask > 0.001) {
                vec2 backCenter = isFemale ? vec2(0.0, 0.315) : vec2(0.0, 0.310);
                vec2 backHalf   = isFemale ? vec2(0.082, 0.082) : vec2(0.095, 0.095);
                vec2 bUV = (bp.xy - backCenter) / backHalf;
                if (abs(bUV.x) < 1.12 && abs(bUV.y) < 1.12) {
                    vec2 iconP = vec2(50.0 - bUV.x * 50.0, 50.0 - bUV.y * 50.0);
                    float pxW = clamp(bpPix * (50.0 / backHalf.x) * 0.90, 0.30, 3.2);
                    vec3 backLogo = evalDeepDiveLogo(iconP, pxW) * backMask;
                    if (backLogo.x > logoRes.x || backLogo.z > logoRes.z) {
                        logoRes = max(logoRes, backLogo);
                    }
                }
            }

            if (logoRes.z > 0.001 || logoRes.x > 0.001) {
                surfaceCol = mix(surfaceCol, suitBase * 0.84, logoRes.z * 0.45 * (1.0 - combAccent));
                vec3 logoTint = mix(accentCol, accentHi, logoRes.y * 0.55);
                surfaceCol   = mix(surfaceCol, logoTint, logoRes.x);
                accentFactor = max(accentFactor, logoRes.x);
            }

            float seamDist = min(min(abs(sideSDF) * 0.18, abs(yokeSDF)), min(abs(collarSDF), abs(kpSDF)));
            seamDarken = mix(0.76, 1.0, smoothstep(0.001, 0.008, seamDist));
        } else if (vPartZone < 1.5) {
            // --- ARMS & GLOVES ---
            float forearmPanel = smoothstep(0.19, 0.15, bp.y) * smoothstep(-0.04, -0.01, bp.y);
            surfaceCol = mix(surfaceCol, suitPanel, forearmPanel * 0.80);

            float deltSDF  = min(bp.y - (0.395 - 0.025 * outX), outX - 0.10);
            float deltMask = aaStep(deltSDF) * step(-0.05, bp.y);

            float fArmTaper = 1.0 - smoothstep(-0.010, 0.045, bp.y) * smoothstep(0.205, 0.155, bp.y);
            float fArmSDF   = min(outX - (0.76 + 0.22 * fArmTaper),
                                  min(0.205 - bp.y, bp.y + 0.010) * 5.0);
            float fArmMask  = aaStep(fArmSDF);

            float wristSDF  = 0.012 - abs(bp.y + 0.036);
            float wristMask = aaStep(wristSDF);

            float combAccent = max(max(deltMask, fArmMask), wristMask);
            surfaceCol   = mix(surfaceCol, accentCol, combAccent);
            accentFactor = combAccent;

            float seamDist = min(abs(wristSDF), abs(deltSDF));
            seamDarken = mix(0.80, 1.0, smoothstep(0.001, 0.007, seamDist));
        } else {
            // --- HOOD ---
            surfaceCol = suitBase;
        }
    }

    vec3 worldBlend = max(abs(N), vec3(0.0001));
    worldBlend = worldBlend * worldBlend;
    worldBlend /= (worldBlend.x + worldBlend.y + worldBlend.z);

    // Bind-space triplanar micro-grain locked to the suit
    float microGrain = 0.5;
    if (!isGlass && !isMetal) {
        vec3 bindBlend = max(abs(bindN), vec3(0.0001));
        bindBlend = bindBlend * bindBlend;
        bindBlend /= (bindBlend.x + bindBlend.y + bindBlend.z);
        vec4 gSample = sampleTriplanar(uRockTex, vBindPos * 9.5, bindBlend);
        microGrain = gSample.a;
        vec3 microPerturb = (gSample.rgb * 2.0 - 1.0) * (isSkin ? 0.022 : 0.042);
        N = normalize(N + microPerturb);
    }

    float waveSurfY = evalWaveSurfY(vWorldPos.xz, uTime);
    float aboveWaterMask = smoothstep(waveSurfY - 0.16, waveSurfY + 0.28, vWorldPos.y);
    float underwaterMask = 1.0 - aboveWaterMask;

    float shadow = sampleDiverShadow(vLightSpacePos, N, L);
    float abyssDark = smoothstep(-22.0, -56.0, vWorldPos.y);
    float sunSurvival = mix(1.0, 0.05, abyssDark);
    float ambSurvival = mix(1.0, 0.10, abyssDark);

    vec3 H = normalize(L + V + vec3(0.0001));
    float specBase = clamp(dot(N, H), 0.0, 1.0);
    float rimBase  = clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0);
    float hemi     = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);

    vec2 caustUV = vWorldPos.xz * 0.13 + vec2(uTime * 0.05, -uTime * 0.04);
    float h1 = texture(uRockTex, caustUV).a;
    float h2 = texture(uRockTex, caustUV * 1.4 - vec2(uTime * 0.04)).a;
    float caust = pow(clamp(1.0 - abs(h1 - h2) * 2.1, 0.0, 1.0), 4.0)
                * clamp(N.y * 0.75 + 0.25, 0.0, 1.0) * shadow * underwaterMask * (1.0 - abyssDark);

    float depthAtten = clamp((vWorldPos.y + 34.0) / 58.0, 0.08, 1.0);
    vec3 bounceCol = uWaterColorShallow * 0.56;
    vec3 skyAmbCol = uWaterColorShallow * 1.08;
    vec3 ambient = mix(mix(uWaterColorDeep * 0.85, bounceCol, clamp(-N.y, 0.0, 1.0) * 0.55),
                       skyAmbCol, hemi) * (0.55 + 0.45 * depthAtten) * ambSurvival;
    vec3 abyssFloorAmb = mix(vec3(0.0), vec3(0.040, 0.054, 0.072), abyssDark);
    vec3 sunColor = uSunColor;
    vec3 envRefl = mix(uWaterColorDeep * 0.85, uWaterColorShallow * 1.35 + sunColor * 0.35, hemi) * ambSurvival;

    vec3 fillDir = normalize(vec3(-L.x * 0.6, -0.72, -L.z * 0.6));
    float fillDiff = clamp(dot(N, fillDir), 0.0, 1.0) * 0.28 * depthAtten * ambSurvival;
    vec3 Hfill = normalize(fillDir + V + vec3(0.0001));
    float fillSpec = pow(max(clamp(dot(N, Hfill), 0.0, 1.0), 0.0001), 22.0) * 0.045 * depthAtten * ambSurvival;

    float vib = mix(mix(1.0, uVibrance, 0.42), max(uVibrance, 1.24), accentFactor);
    vec3 baseCol = applyVibrance(clamp(surfaceCol, 0.0, 1.0), vib) * seamDarken;
    if (!isGlass && !isMetal) {
        baseCol *= (0.95 + microGrain * 0.10);
    }

    float diff = clamp((dot(N, L) + 0.34) / 1.34, 0.0, 1.0) * shadow * sunSurvival;
    float fresnel = pow(rimBase, 3.8);
)"

#define DEEPDIVE_DIVER_FRAG_PART3 R"(
    vec3 lit;
    if (isGlass) {
        float gSpec  = pow(max(specBase, 0.0001), 128.0) * step(0.0002, specBase) * 1.95 * shadow * sunSurvival;
        float gBroad = pow(max(specBase, 0.0001), 24.0)  * step(0.0002, specBase) * 0.36 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.45 + sunColor * diff * 0.45)
            + mix(envRefl, vec3(0.72, 0.92, 1.0), 0.38) * (0.28 + 0.84 * pow(rimBase, 3.0))
            + sunColor * (gSpec + gBroad + caust * 0.45);
    } else if (isMetal) {
        float mTight = pow(max(specBase, 0.0001), 64.0) * step(0.0002, specBase) * 1.35 * shadow * sunSurvival;
        float mBroad = pow(max(specBase, 0.0001), 18.0) * step(0.0002, specBase) * 0.40 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.56 + abyssFloorAmb + sunColor * diff * 0.92)
            + mix(baseCol, sunColor, 0.55) * (mTight + mBroad)
            + envRefl * (0.28 + 0.56 * fresnel)
            + sunColor * caust * 0.62;
    } else if (isSkin) {
        float skinDiff = clamp((dot(N, L) + 0.48) / 1.48, 0.0, 1.0) * shadow * sunSurvival;
        float sSpec = pow(max(specBase, 0.0001), 24.0) * step(0.0002, specBase) * 0.24 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.78 + abyssFloorAmb + sunColor * skinDiff * 1.02 + bounceCol * fillDiff)
            + sunColor * (sSpec + caust * 0.48)
            + uWaterColorShallow * (fresnel * 0.20 * ambSurvival);
    } else {
        // Unified neoprene / accent / rubber shading with clean per-pixel transitions
        float specPow  = mix(20.0, 28.0, accentFactor);
        float specStr  = mix(mix(0.24, 0.36, accentFactor), 0.20, rubberFactor);
        float rimStr   = mix(mix(0.16, 0.22, accentFactor), 0.14, rubberFactor);
        float caustStr = mix(mix(0.48, 0.58, accentFactor), 0.38, rubberFactor);

        float sp = pow(max(specBase, 0.0001), specPow) * step(0.0002, specBase) * specStr * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.74 + abyssFloorAmb * (1.0 + 0.15 * accentFactor)
                         + sunColor * diff * (1.00 + 0.06 * accentFactor)
                         + bounceCol * fillDiff)
            + sunColor * (sp + caust * caustStr)
            + uWaterColorShallow * (fillSpec + fresnel * rimStr * ambSurvival);
    }

    // Wet glistening HDR daylight shading when surfacing on the ocean waves
    if (aboveWaterMask > 0.005) {
        vec3 hdrSun  = vec3(2.80, 2.50, 2.02);
        vec3 skyFill = mix(vec3(0.08, 0.28, 0.44), vec3(0.30, 0.56, 0.92), hemi);
        float dayDiff = clamp((dot(N, L) + 0.22) / 1.22, 0.0, 1.0) * mix(0.16, 1.0, shadow);

        float wetPow = isGlass ? 128.0 : (isMetal ? 72.0 : 54.0);
        float wetStr = isGlass ? 2.40  : (isMetal ? 1.80 : 0.75);
        float wetGlint = pow(max(specBase, 0.0001), wetPow) * step(0.0002, specBase) * wetStr * shadow;
        float wetFres  = pow(rimBase, 3.6) * (isGlass ? 0.80 : 0.30);

        vec3 dayLit = baseCol * (skyFill * 0.64 + hdrSun * dayDiff * 0.92)
                    + hdrSun * wetGlint
                    + mix(vec3(0.42, 0.72, 0.96), vec3(0.86, 0.95, 1.06), hemi) * wetFres;
        lit = mix(lit, dayLit, aboveWaterMask);
    }

    // Anglerfish lure point lights in the abyssal trench
    vec3 lureCol = vec3(0.45, 1.25, 1.15);
    for (int i = 0; i < uLureCount; ++i) {
        vec3 toL = uLurePos[i] - vWorldPos;
        float d2 = dot(toL, toL);
        if (d2 < 900.0) {
            float d = sqrt(max(d2, 0.01));
            vec3 lDir = toL / d;
            float pulse = 0.84 + 0.16 * sin(uTime * 3.1 + float(i) * 1.9);
            float atten = pulse / (1.0 + 0.032 * d2);
            float ndl = clamp((dot(N, lDir) + 0.35) / 1.35, 0.0, 1.0);
            vec3 hL = normalize(lDir + V + vec3(0.0001));
            float spL = pow(max(clamp(dot(N, hL), 0.0, 1.0), 0.0001), 24.0) * (isMetal ? 0.85 : 0.38);
            lit += (baseCol * ndl + vec3(spL)) * lureCol * (atten * 3.2) * underwaterMask;
        }
    }

    // Waterline foam ribbon when swimming at the surface
    float belowSurf = waveSurfY - vWorldPos.y;
    if (belowSurf > -0.35 && belowSurf < 1.8) {
        float band = (1.0 - smoothstep(0.0, 1.7, max(belowSurf, 0.0))) * smoothstep(-0.35, 0.06, belowSurf);
        vec4 b1 = sampleTriplanar(uRockTex, vWorldPos * 0.55 + vec3(0.0, -uTime * 0.18, 0.0), worldBlend);
        float foamRibbon = (1.0 - smoothstep(0.0, 0.45, abs(belowSurf))) * (0.45 + 0.55 * b1.a);
        float surfFoam = clamp(foamRibbon * 0.85 + smoothstep(0.46, 0.84, b1.a) * band * 0.65, 0.0, 1.0);

        vec3 uwFoamCol  = mix(uWaterColorShallow * 1.30, vec3(0.95, 1.02, 1.05), 0.72)
                        * mix(vec3(1.0), uSunColor, 0.55);
        vec3 dayFoamCol = mix(vec3(0.44, 0.62, 0.82), vec3(1.55, 1.60, 1.66), 0.35 + 0.65 * clamp(dot(N, L), 0.0, 1.0));
        lit = mix(lit, mix(uwFoamCol, dayFoamCol, float(uCamAboveWater)), surfFoam * 0.72);
    }

    vec3 outCol;
    if (uCamAboveWater == 1) {
        outCol = applyAboveWaterMist(lit, vWorldPos, -V, dist, L);
        FragColor = vec4(clamp(outCol, 0.0, 32.0), 1.0);
    } else {
        float fogDensity = mix(0.0155 * uFogScale, 0.0220, abyssDark);
        vec3 transmittance = exp(-dist * fogDensity * vec3(1.85, 1.06, 0.86));

        float camHeightFactor = clamp((uCamPos.y + 34.0) / 62.0, 0.06, 1.0);
        float fogHeightFactor = mix(camHeightFactor, depthAtten, 0.35);
        vec3 fogColor = computeUnderwaterFogColor(-V, L, fogHeightFactor, abyssDark);

        outCol = lit * transmittance + fogColor * (1.0 - transmittance);
        FragColor = vec4(clamp(outCol, 0.0, 8.0), 1.0);
    }
}
)"

inline const char* DiverFrag =
    "#version 330 core\n"
    DEEPDIVE_DIVER_FRAG_PART1
        DEEPDIVE_DIVER_FRAG_LOGO
            DEEPDIVE_DIVER_FRAG_PART2
                DEEPDIVE_DIVER_FRAG_PART3;

#undef DEEPDIVE_DIVER_FRAG_PART1
#undef DEEPDIVE_DIVER_FRAG_LOGO
#undef DEEPDIVE_DIVER_FRAG_PART2
#undef DEEPDIVE_DIVER_FRAG_PART3

// ============================================================================
// MULTIPLAYER DIVER AURA SHELL VERTEX SHADER (paired with Shaders::AuraShellFrag)
// ============================================================================

inline const char* DiverAuraVert = R"(#version 330 core
layout(location = 0) in vec3  aPos;
layout(location = 1) in vec3  aNormal;
layout(location = 4) in uvec4 aBoneIds;
layout(location = 5) in vec4  aBoneWeights;

uniform mat4  uViewProj;
uniform mat4  uBones[64];
uniform vec3  uCamPos;
uniform float uAuraExpand;

out vec3 vWorldPos;
out vec3 vNormal;

void main() {
    uvec4 ids = min(aBoneIds, uvec4(63u));
    mat4 skinMat = uBones[ids.x] * aBoneWeights.x
                 + uBones[ids.y] * aBoneWeights.y
                 + uBones[ids.z] * aBoneWeights.z
                 + uBones[ids.w] * aBoneWeights.w;

    vec3 worldPos = (skinMat * vec4(aPos, 1.0)).xyz;
    vec3 skinnedN = mat3(skinMat) * aNormal;
    vec3 N = (length(skinnedN) > 0.0001) ? normalize(skinnedN) : vec3(0.0, 1.0, 0.0);

    float dist = length(uCamPos - worldPos);
    float expand = uAuraExpand + clamp(dist * 0.0022, 0.0, 0.24);
    worldPos += N * expand;

    vWorldPos = worldPos;
    vNormal   = N;
    gl_Position = uViewProj * vec4(worldPos, 1.0);
}
)";

} // namespace Shaders
