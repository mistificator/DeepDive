#pragma once

namespace Shaders {

// ============================================================================
// SHADOW MAP PASS SHADERS (OpenGL 3.3 Core)
// ============================================================================

inline const char* ShadowEnvVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec2 aParam; // x: 0=rock, 1=wood, 2=reef/grass, 3=kelp, 4=abyssalGlow, 5=kelpVesicle, 6=cliffGrass, 7=gold, 8=iron; y: sway

uniform mat4 uLightSpaceMatrix;
uniform float uTime;

void main() {
    vec3 pos = aPos;

    if ((aParam.x > 4.5 && aParam.x < 5.5) || (aParam.x > 2.5 && aParam.x < 3.5)) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.15 + pos.x * 0.12 + pos.z * 0.10;
        float hCurve = h * sqrt(h);
        float swayX = sin(phase + h * 3.0) * 1.35 * hCurve;
        float swayZ = cos(phase * 0.8 + h * 4.2) * 0.82 * (h * h);
        float flutter = sin(uTime * 2.8 + pos.y * 1.1 + pos.x * 0.5) * 0.14 * h;
        pos.x += swayX + flutter;
        pos.z += swayZ + flutter;
    } else if (aParam.x > 3.5 && aParam.x < 4.5) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.45 + pos.x * 0.25 + pos.z * 0.22;
        pos.x += sin(phase + h * 2.4) * 0.24 * (h * h);
        pos.z += cos(phase * 0.85 + h * 2.8) * 0.20 * (h * h);
    } else if (aParam.x > 1.5 && aParam.x < 2.5 && aParam.y > 0.01) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.85 + pos.x * 0.28 + pos.z * 0.24;
        float bend = h * sqrt(h);
        pos.x += sin(phase + h * 2.1) * 0.28 * bend;
        pos.z += cos(phase * 0.82 + h * 2.5) * 0.24 * bend;
    }

    gl_Position = uLightSpaceMatrix * vec4(pos, 1.0);
}
)";

inline const char* ShadowInstPropVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec2 aParam;
layout(location = 4) in vec4 aInstPosScaleXZ; // xyz: worldPos, w: scaleXZ
layout(location = 5) in vec4 aInstRotScaleY;  // x: yaw, y: pitch, z: roll, w: scaleY
layout(location = 6) in vec4 aInstTintFlags;

uniform mat4 uLightSpaceMatrix;
uniform float uTime;

void main() {
    float sx = aInstPosScaleXZ.w;
    float sy = aInstRotScaleY.w;
    vec3 localPos = vec3(aPos.x * sx, aPos.y * sy, aPos.z * sx);

    float yaw = aInstRotScaleY.x;
    float pitch = aInstRotScaleY.y;
    float roll = aInstRotScaleY.z;

    float cy = cos(yaw),   syw = sin(yaw);
    float cp = cos(pitch), sp  = sin(pitch);
    float cr = cos(roll),  sr  = sin(roll);

    mat3 rotY = mat3(cy, 0.0, -syw,  0.0, 1.0, 0.0,  syw, 0.0, cy);
    mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,   0.0, sp, cp);
    mat3 rotZ = mat3(cr, sr, 0.0,   -sr, cr, 0.0,    0.0, 0.0, 1.0);

    vec3 pos = (rotY * rotX * rotZ) * localPos + aInstPosScaleXZ.xyz;

    if (aParam.x > 5.5 && aParam.x < 6.5) {
        // Above-water coastal grass swaying in travelling sea-breeze gusts
        float h = clamp(aParam.y, 0.0, 1.0);
        float bend = h * h;
        vec2 windDir  = vec2(0.84, 0.54);
        vec2 crossDir = vec2(-windDir.y, windDir.x);

        float gustWave1 = sin(dot(pos.xz, vec2(0.11, 0.08)) - uTime * 3.2);
        float gustWave2 = sin(dot(pos.xz, vec2(-0.07, 0.15)) - uTime * 2.1 + 1.7);
        float gust = 0.58 + 0.42 * gustWave1 + 0.24 * gustWave2;

        float bladePhase = uTime * 5.4 + aPos.x * 5.7 + aPos.z * 6.3
                         + aInstPosScaleXZ.x * 0.37 + aInstPosScaleXZ.z * 0.29;
        float flutter = sin(bladePhase) * 0.18 * h + cos(bladePhase * 1.43) * 0.08 * bend;

        vec2 swayXZ = windDir * (0.68 * gust * bend + flutter * 0.45)
                    + crossDir * (flutter * 0.85 + sin(bladePhase * 0.55) * 0.16 * bend);
        pos.x += swayXZ.x;
        pos.z += swayXZ.y;
        pos.y -= length(swayXZ) * 0.26 * h;
    } else if ((aParam.x > 4.5 && aParam.x < 5.5) || (aParam.x > 2.5 && aParam.x < 3.5)) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.10 + aInstPosScaleXZ.x * 0.11 + aInstPosScaleXZ.z * 0.09;
        float hCurve = h * sqrt(h);
        float swayX = sin(phase + h * 2.8) * 1.25 * hCurve;
        float swayZ = cos(phase * 0.82 + h * 3.8) * 0.78 * (h * h);
        float flutter = sin(uTime * 2.6 + pos.y * 0.9 + aPos.x * 1.4) * 0.12 * h;
        pos.x += swayX + flutter;
        pos.z += swayZ + flutter;
    } else if (aParam.x > 1.5 && aParam.x < 2.5 && aParam.y > 0.01) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.85 + pos.x * 0.30 + pos.z * 0.26;
        float bend = h * sqrt(h);
        pos.x += sin(phase + h * 2.0) * 0.26 * bend;
        pos.z += cos(phase * 0.84 + h * 2.4) * 0.22 * bend;
    }

    gl_Position = uLightSpaceMatrix * vec4(pos, 1.0);
}
)";

inline const char* ShadowFaunaVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec4 aInstPosScale;
layout(location = 4) in vec4 aInstRotPhase;  // x: yaw, y: phase, z: type (0=fish, 1=manta, 2=whale, 3=angler, 4=seagull, 5=bathyscaphe, 6=crab), w: bank
layout(location = 5) in vec4 aInstPitchTint; // x: pitch, yzw: tint

uniform mat4 uLightSpaceMatrix;
uniform float uTime;

void main() {
    vec3 localPos = aPos;

    if (aInstRotPhase.z < 0.5) {
        float phase = aInstRotPhase.y + uTime * 9.5;
        float pecW = smoothstep(0.165, 0.36, abs(localPos.x));
        float finBeat = phase * 0.85 + 1.1;
        localPos.z += sin(finBeat) * 0.055 * pecW;
        localPos.y += cos(finBeat) * 0.032 * pecW;
        float tailWeight = smoothstep(0.35, -0.75, localPos.z);
        localPos.x += sin(phase - localPos.z * 3.8) * 0.14 * tailWeight;
    } else if (aInstRotPhase.z < 1.5) {
        float phase = aInstRotPhase.y + uTime * 2.4;
        float wingDist = abs(localPos.x);
        float wf = clamp(wingDist / 2.05, 0.0, 1.25);
        float flap = sin(phase - wingDist * 1.05 - localPos.z * 0.35) * 0.44 * (wf * sqrt(wf));
        float tailW = smoothstep(-0.95, -3.0, localPos.z);
        float tailWave = sin(phase - 1.4 - localPos.z * 1.15) * 0.20 * (tailW * tailW);
        localPos.y += flap + tailWave;
    } else if (aInstRotPhase.z < 2.5) {
        float phase = aInstRotPhase.y + uTime * 1.35;
        float tailWeight = smoothstep(1.2, -6.4, localPos.z);
        float spineWave = sin(phase - localPos.z * 0.50) * 0.58 * (tailWeight * tailWeight);
        float flipperWeight = clamp((abs(localPos.x) - 1.30) / 2.8, 0.0, 1.0)
                            * smoothstep(-1.4, 0.2, localPos.z);
        float finSway = sin(phase - abs(localPos.x) * 0.55) * 0.16 * flipperWeight;
        localPos.y += spineWave + finSway;
    } else if (aInstRotPhase.z < 3.5) {
        float phase = aInstRotPhase.y + uTime * 3.2;
        float tailW = smoothstep(-0.1, -1.6, localPos.z);
        localPos.x += sin(phase - localPos.z * 2.2) * 0.16 * tailW;
        float lureW = smoothstep(0.45, 1.35, localPos.z) * smoothstep(0.15, 0.85, localPos.y);
        localPos.x += sin(uTime * 2.1 + aInstRotPhase.y) * 0.09 * lureW;
        localPos.y += cos(uTime * 1.7 + aInstRotPhase.y) * 0.07 * lureW;
    } else if (aInstRotPhase.z < 4.5) {
        // Seagull: brief energetic wingbeat burst alternating with long serene gliding
        float cycle = fract(uTime * 0.14 + aInstRotPhase.y * 0.13);
        float flapEnv = smoothstep(0.0, 0.08, cycle) * (1.0 - smoothstep(0.28, 0.40, cycle));
        float beatPhase = uTime * 7.2 + aInstRotPhase.y * 3.1;

        float wingDist = max(abs(localPos.x) - 0.14, 0.0);
        float w = clamp(wingDist / 1.48, 0.0, 1.0);
        float wPow = pow(max(w, 0.0001), 1.25) * step(0.001, wingDist);

        float flapY   = sin(beatPhase - w * 1.15) * 0.58 * wPow * flapEnv;
        float bodyBob = -sin(beatPhase) * 0.055 * flapEnv * (1.0 - w);
        float glideY  = sin(uTime * 0.95 + aInstRotPhase.y) * 0.045 * w * (1.0 - flapEnv);

        localPos.y += flapY + bodyBob + glideY;
        localPos.x *= (1.0 - 0.08 * abs(sin(beatPhase - w * 0.8)) * w * flapEnv);
    } else if (aInstRotPhase.z < 5.5) {
        // Bathyscaphe: rigid pressure hull with spinning stern propeller
        if (localPos.z < -1.52 && length(localPos.xy) < 0.35) {
            float ang = aInstRotPhase.y;
            float cs = cos(ang), sn = sin(ang);
            localPos.xy = vec2(cs * localPos.x - sn * localPos.y,
                               sn * localPos.x + cs * localPos.y);
        }
    } else {
        // Crab: alternating 8-leg scuttling gait modulated by walkAmp in fractional type
        float walkAmp = clamp((aInstRotPhase.z - 6.0) / 0.45, 0.0, 1.0);
        float isLeg = smoothstep(0.30, 0.24, localPos.z) * smoothstep(0.42, 0.58, abs(localPos.x));
        if (walkAmp > 0.001 && isLeg > 0.001) {
            float legPhase = aInstRotPhase.y + localPos.z * 21.0 + (localPos.x >= 0.0 ? 0.0 : 3.1415926);
            localPos.y += max(0.0, sin(legPhase)) * 0.14 * isLeg * walkAmp;
            localPos.x += cos(legPhase) * 0.095 * isLeg * walkAmp;
            localPos.z += cos(legPhase) * 0.035 * isLeg * walkAmp;
        }
        float isClaw = smoothstep(0.28, 0.44, localPos.z);
        if (isClaw > 0.001) {
            float idleBob = sin(uTime * 2.5 + aInstPosScale.x * 1.3 + aInstPosScale.z * 0.9) * 0.022;
            localPos.y += idleBob * isClaw;
        }
    }

    localPos *= aInstPosScale.w;

    float yaw = aInstRotPhase.x;
    float pitch = aInstPitchTint.x;
    float bank = aInstRotPhase.w;

    float cy = cos(yaw), sy = sin(yaw);
    float cp = cos(pitch), sp = sin(pitch);
    float cb = cos(bank), sb = sin(bank);

    mat3 rotY = mat3(cy, 0.0, -sy,  0.0, 1.0, 0.0,  sy, 0.0, cy);
    mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,  0.0, sp, cp);
    mat3 rotZ = mat3(cb, sb, 0.0,   -sb, cb, 0.0,   0.0, 0.0, 1.0);

    vec3 worldPos = (rotY * rotX * rotZ) * localPos + aInstPosScale.xyz;
    gl_Position = uLightSpaceMatrix * vec4(worldPos, 1.0);
}
)";

inline const char* ShadowDepthFrag = R"(#version 330 core
void main() {}
)";

// ============================================================================
// ENVIRONMENT SHADERS (Terrain, Static Props, Instanced Props)
// ============================================================================

inline const char* EnvironmentVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec2 aParam;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform float uTime;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vColor;
out vec2 vParam;
out vec4 vLightSpacePos;

void main() {
    vec3 pos = aPos;
    vec3 norm = aNormal;

    if ((aParam.x > 4.5 && aParam.x < 5.5) || (aParam.x > 2.5 && aParam.x < 3.5)) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.15 + pos.x * 0.12 + pos.z * 0.10;
        float hCurve = h * sqrt(h);
        float swayX = sin(phase + h * 3.0) * 1.35 * hCurve;
        float swayZ = cos(phase * 0.8 + h * 4.2) * 0.82 * (h * h);
        float flutter = sin(uTime * 2.8 + pos.y * 1.1 + pos.x * 0.5) * 0.14 * h;
        pos.x += swayX + flutter;
        pos.z += swayZ + flutter;
        norm = normalize(norm + vec3(swayX * 0.15, 0.0, swayZ * 0.15));
    } else if (aParam.x > 3.5 && aParam.x < 4.5) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.45 + pos.x * 0.25 + pos.z * 0.22;
        float swayX = sin(phase + h * 2.4) * 0.24 * (h * h);
        float swayZ = cos(phase * 0.85 + h * 2.8) * 0.20 * (h * h);
        pos.x += swayX;
        pos.z += swayZ;
        norm = normalize(norm + vec3(swayX * 0.25, 0.0, swayZ * 0.25));
    } else if (aParam.x > 1.5 && aParam.x < 2.5 && aParam.y > 0.01) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.85 + pos.x * 0.28 + pos.z * 0.24;
        float bend = h * sqrt(h);
        float swayX = sin(phase + h * 2.1) * 0.28 * bend;
        float swayZ = cos(phase * 0.82 + h * 2.5) * 0.24 * bend;
        pos.x += swayX;
        pos.z += swayZ;
        norm = normalize(norm + vec3(swayX * 0.22, 0.0, swayZ * 0.22));
    }

    vWorldPos = pos;
    vNormal = norm;
    vColor = aColor;
    vParam = aParam;
    vLightSpacePos = uLightSpaceMatrix * vec4(pos, 1.0);
    gl_Position = uViewProj * vec4(pos, 1.0);
}
)";

inline const char* InstPropVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec2 aParam;
layout(location = 4) in vec4 aInstPosScaleXZ; // xyz: worldPos, w: scaleXZ
layout(location = 5) in vec4 aInstRotScaleY;  // x: yaw, y: pitch, z: roll, w: scaleY
layout(location = 6) in vec4 aInstTintFlags;  // rgb: tint, w: 0=fixed, 1=carpetBiome, 2=kelpBiome

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform float uTime;
uniform vec3 uCarpetTint;
uniform vec3 uKelpTint;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vColor;
out vec2 vParam;
out vec4 vLightSpacePos;

void main() {
    float sx = max(aInstPosScaleXZ.w, 0.01);
    float sy = max(aInstRotScaleY.w,  0.01);

    vec3 localPos = vec3(aPos.x * sx, aPos.y * sy, aPos.z * sx);
    vec3 localN   = normalize(vec3(aNormal.x * sy, aNormal.y * sx, aNormal.z * sy));

    float yaw   = aInstRotScaleY.x;
    float pitch = aInstRotScaleY.y;
    float roll  = aInstRotScaleY.z;

    float cy = cos(yaw),   syw = sin(yaw);
    float cp = cos(pitch), sp  = sin(pitch);
    float cr = cos(roll),  sr  = sin(roll);

    mat3 rotY = mat3(cy, 0.0, -syw,  0.0, 1.0, 0.0,  syw, 0.0, cy);
    mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,   0.0, sp, cp);
    mat3 rotZ = mat3(cr, sr, 0.0,   -sr, cr, 0.0,    0.0, 0.0, 1.0);
    mat3 rot  = rotY * rotX * rotZ;

    vec3 pos  = rot * localPos + aInstPosScaleXZ.xyz;
    vec3 norm = normalize(rot * localN);

    if (aParam.x > 5.5 && aParam.x < 6.5) {
        // Above-water coastal grass swaying in travelling sea-breeze gusts
        float h = clamp(aParam.y, 0.0, 1.0);
        float bend = h * h;
        vec2 windDir  = vec2(0.84, 0.54);
        vec2 crossDir = vec2(-windDir.y, windDir.x);

        float gustWave1 = sin(dot(pos.xz, vec2(0.11, 0.08)) - uTime * 3.2);
        float gustWave2 = sin(dot(pos.xz, vec2(-0.07, 0.15)) - uTime * 2.1 + 1.7);
        float gust = 0.58 + 0.42 * gustWave1 + 0.24 * gustWave2;

        // Per-blade phase variation so individual fine blades dance & ripple
        float bladePhase = uTime * 5.4 + aPos.x * 5.7 + aPos.z * 6.3
                         + aInstPosScaleXZ.x * 0.37 + aInstPosScaleXZ.z * 0.29;
        float flutter = sin(bladePhase) * 0.18 * h + cos(bladePhase * 1.43) * 0.08 * bend;

        vec2 swayXZ = windDir * (0.68 * gust * bend + flutter * 0.45)
                    + crossDir * (flutter * 0.85 + sin(bladePhase * 0.55) * 0.16 * bend);
        pos.x += swayXZ.x;
        pos.z += swayXZ.y;
        pos.y -= length(swayXZ) * 0.26 * h;
        norm = normalize(norm + vec3(swayXZ.x * 0.42, 0.0, swayXZ.y * 0.42));
    } else if ((aParam.x > 4.5 && aParam.x < 5.5) || (aParam.x > 2.5 && aParam.x < 3.5)) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.10 + aInstPosScaleXZ.x * 0.11 + aInstPosScaleXZ.z * 0.09;
        float hCurve = h * sqrt(h);
        float swayX = sin(phase + h * 2.8) * 1.25 * hCurve;
        float swayZ = cos(phase * 0.82 + h * 3.8) * 0.78 * (h * h);
        float flutter = sin(uTime * 2.6 + pos.y * 0.9 + aPos.x * 1.4) * 0.12 * h;
        pos.x += swayX + flutter;
        pos.z += swayZ + flutter;
        norm = normalize(norm + vec3(swayX * 0.14, 0.0, swayZ * 0.14));
    } else if (aParam.x > 3.5 && aParam.x < 4.5) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.45 + aInstPosScaleXZ.x * 0.24 + aInstPosScaleXZ.z * 0.22;
        float swayX = sin(phase + h * 2.4) * 0.24 * (h * h);
        float swayZ = cos(phase * 0.85 + h * 2.8) * 0.20 * (h * h);
        pos.x += swayX;
        pos.z += swayZ;
        norm = normalize(norm + vec3(swayX * 0.22, 0.0, swayZ * 0.22));
    } else if (aParam.x > 1.5 && aParam.x < 2.5 && aParam.y > 0.01) {
        float h = clamp(aParam.y, 0.0, 1.0);
        float phase = uTime * 1.85 + pos.x * 0.30 + pos.z * 0.26;
        float bend = h * sqrt(h);
        float swayX = sin(phase + h * 2.0) * 0.26 * bend;
        float swayZ = cos(phase * 0.84 + h * 2.4) * 0.22 * bend;
        pos.x += swayX;
        pos.z += swayZ;
        norm = normalize(norm + vec3(swayX * 0.20, 0.0, swayZ * 0.20));
    }

    vec3 col = aColor * aInstTintFlags.rgb;
    if (aParam.x < 4.5) {
        if (aInstTintFlags.w > 1.5) {
            col = mix(col, col * uKelpTint, 0.58);
        } else if (aInstTintFlags.w > 0.5) {
            col = mix(col, col * uCarpetTint, 0.78);
        }
    }

    vWorldPos = pos;
    vNormal = norm;
    vColor = col;
    vParam = aParam;
    vLightSpacePos = uLightSpaceMatrix * vec4(pos, 1.0);
    gl_Position = uViewProj * vec4(pos, 1.0);
}
)";

// Shared body for GLSL 330 and GLSL 400 environment fragment shaders (split for MSVC C2026 16KB literal limit)
#define DEEPDIVE_ENV_FRAG_PART1 R"(
in vec3 vWorldPos;
in vec3 vNormal;
in vec3 vColor;
in vec2 vParam;
in vec4 vLightSpacePos;

uniform sampler2D uRockTex;
uniform sampler2D uShadowMap;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uWaterColorDeep;
uniform vec3 uWaterColorShallow;
uniform float uVibrance;
uniform float uFogScale;
uniform float uTime;
uniform float uWaterY;
uniform float uFarPlane;
uniform int uCamAboveWater;
uniform int uEnableShadows;
uniform int uLureCount;
uniform vec3 uLurePos[8];
uniform vec3 uHeadlightPos;
uniform vec3 uHeadlightDir;
uniform vec3 uHeadlightColor;

out vec4 FragColor;

float evalWaveSurfY(vec2 wxz, float t) {
    return uWaterY
         + sin(dot(wxz, vec2(0.112, 0.068)) + t * 2.10) * 0.36
         + sin(dot(wxz, vec2(0.082, 0.165)) + t * 2.65) * 0.24
         + cos(dot(wxz, vec2(0.255, -0.035)) + t * 3.25) * 0.14
         + sin(dot(wxz, vec2(-0.125, 0.370)) - t * 4.10) * 0.07;
}

vec3 applyVibrance(vec3 col, float vib) {
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    float sat = max(col.r, max(col.g, col.b)) - min(col.r, min(col.g, col.b));
    float boost = mix(vib, 1.0 + (vib - 1.0) * 0.45, sat);
    return clamp(mix(vec3(lum), col, boost), 0.0, 1.28);
}

vec3 evalBathyscapheHeadlight(vec3 worldPos, vec3 N, vec3 V, vec3 albedo,
                              vec3 specTint, float specPow, float specStrength, float metallic) {
    if (dot(uHeadlightColor, uHeadlightColor) < 0.0001) return vec3(0.0);
    vec3 fromH = worldPos - uHeadlightPos;
    float d2 = dot(fromH, fromH);
    if (d2 > 4225.0 || d2 < 0.04) return vec3(0.0);

    float d = sqrt(d2);
    vec3 rayDir = fromH / d;
    vec3 hDir = normalize(uHeadlightDir);
    float cosAng = dot(rayDir, hDir);
    if (cosAng < 0.64) return vec3(0.0);

    float spotCore = smoothstep(0.83, 0.968, cosAng);
    float spotHalo = smoothstep(0.64, 0.90, cosAng);
    float spot = spotCore * 0.86 + spotHalo * 0.14;

    float atten = spot * exp(-d * 0.028) / (1.0 + 0.0065 * d2);
    vec3 lDir = -rayDir;
    float ndl = clamp((dot(N, lDir) + 0.20) / 1.20, 0.0, 1.0);
    vec3 hVec = normalize(lDir + V + vec3(0.0001));
    float spBase = clamp(dot(N, hVec), 0.0, 1.0);
    float sp = pow(max(spBase, 0.0001), specPow) * step(0.0002, spBase) * specStrength;

    return (albedo * ndl * (1.0 - metallic * 0.48) + specTint * sp) * uHeadlightColor * (atten * 3.1);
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

// Synchronized 1:1 with the HDR SkyboxFrag & WaterSurfaceFrag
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

    // Clean, crisp aerial perspective + subtle marine mist hovering over the waves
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

vec4 sampleTriplanar(sampler2D tex, vec3 p, vec3 blend) {
    vec4 tx = texture(tex, p.yz);
    vec4 ty = texture(tex, p.xz);
    vec4 tz = texture(tex, p.xy);
    return tx * blend.x + ty * blend.y + tz * blend.z;
}

void sampleTriplanarDetailRot(sampler2D tex, vec3 p, vec3 blend, mat2 rot, vec2 phase,
                              out vec3 outPerturb, out float outHeight, out float outCavity) {
    vec2 uvX = rot * p.yz + phase;
    vec2 uvY = rot * p.xz + phase * 1.37;
    vec2 uvZ = rot * p.xy - phase * 0.83;

    vec4 tx = texture(tex, uvX);
    vec4 ty = texture(tex, uvY);
    vec4 tz = texture(tex, uvZ);

    mat2 invRot = transpose(rot);
    vec2 nx = invRot * (tx.rg * 2.0 - 1.0);
    vec2 ny = invRot * (ty.rg * 2.0 - 1.0);
    vec2 nz = invRot * (tz.rg * 2.0 - 1.0);

    outPerturb = vec3(0.0, nx.x, nx.y) * blend.x
               + vec3(ny.x, 0.0, ny.y) * blend.y
               + vec3(nz.x, nz.y, 0.0) * blend.z;
    outHeight  = tx.a * blend.x + ty.a * blend.y + tz.a * blend.z;
    outCavity  = tx.b * blend.x + ty.b * blend.y + tz.b * blend.z;
}

float organicCaustics(vec2 p, float t) {
    mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    vec2 uv1 = p * 0.10 + vec2(t * 0.06, -t * 0.04);
    vec2 uv2 = (rot * p) * 0.16 + vec2(-t * 0.05, t * 0.07);
    vec2 uv3 = (rot * (rot * p)) * 0.22 + vec2(t * 0.04, t * 0.05);

    float h1 = texture(uRockTex, uv1).a;
    float h2 = texture(uRockTex, uv2).a;
    float h3 = texture(uRockTex, uv3).a;

    float c = 1.0 - abs(h1 - h2) * 2.1;
    c = max(c, 1.0 - abs(h2 - h3) * 2.1);
    float cClamped = clamp(c, 0.0, 1.0);
    float c2 = cClamped * cClamped;
    return c2 * c2;
}

float calcUnderwaterShadow(vec4 lightSpacePos, vec3 geomN, vec3 L) {
    if (uEnableShadows == 0) return 1.0;

    vec3 projCoords = lightSpacePos.xyz / max(lightSpacePos.w, 0.0001);
    projCoords = projCoords * 0.5 + 0.5;

    if (projCoords.z > 0.999 || projCoords.x < 0.001 || projCoords.x > 0.999 || projCoords.y < 0.001 || projCoords.y > 0.999) {
        return 1.0;
    }

    vec2 edgeDist = smoothstep(vec2(0.0), vec2(0.08), projCoords.xy) * (1.0 - smoothstep(vec2(0.92), vec2(1.0), projCoords.xy));
    float cascadeFade = edgeDist.x * edgeDist.y;

    float cosTheta = clamp(dot(geomN, L), 0.0, 1.0);
    float bias = max(0.0042 * (1.0 - cosTheta), 0.0015);

    float rndAngle = fract(sin(dot(vWorldPos.xz, vec2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
    float s = sin(rndAngle);
    float c = cos(rndAngle);
    mat2 rot = mat2(c, -s, s, c);

    float avgBlockerDepth = 0.0;
    int blockers = 0;
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));

    for (int i = 0; i < 4; ++i) {
        float fi = float(i) * 4.0 + 1.0;
        float r = sqrt(fi / 16.0) * 3.2;
        float theta = fi * 2.3999632;
        vec2 offset = (rot * vec2(cos(theta), sin(theta))) * r * texelSize;
        float d = texture(uShadowMap, projCoords.xy + offset).r;
        if (projCoords.z - bias > d) {
            avgBlockerDepth += d;
            blockers++;
        }
    }

    float penumbraRadius = 2.2;
    if (blockers > 0) {
        avgBlockerDepth /= float(blockers);
        float blockerDist = max(projCoords.z - avgBlockerDepth, 0.0);
        penumbraRadius = clamp(1.6 + blockerDist * 52.0, 1.6, 6.8);
    }

    float shadowSum = 0.0;
    for (int i = 0; i < 16; ++i) {
        float fi = float(i) + 0.5;
        float r = sqrt(fi / 16.0) * penumbraRadius;
        float theta = fi * 2.3999632;
        vec2 offset = (rot * vec2(cos(theta), sin(theta))) * r * texelSize;
        float pcfDepth = texture(uShadowMap, projCoords.xy + offset).r;
        shadowSum += (projCoords.z - bias > pcfDepth) ? 0.0 : 1.0;
    }

    return mix(1.0, shadowSum / 16.0, cascadeFade);
}
)"

#define DEEPDIVE_ENV_FRAG_PART2 R"(
void main() {
    vec3 safeN = length(vNormal) > 0.0001 ? normalize(vNormal) : vec3(0.0, 1.0, 0.0);
    vec3 geomN = gl_FrontFacing ? safeN : -safeN;

    vec3 viewVec = uCamPos - vWorldPos;
    float dist = length(viewVec);
    vec3 V = dist > 0.0001 ? (viewVec / dist) : vec3(0.0, 0.0, 1.0);
    vec3 L = normalize(uSunDir);

    bool isCliffGrass = (vParam.x > 5.5 && vParam.x < 6.5);
    bool isGoldMetal  = (vParam.x > 6.5 && vParam.x < 7.5);
    bool isIronMetal  = (vParam.x > 7.5);
    bool isMetal      = isGoldMetal || isIronMetal;

    float waveSurfY = evalWaveSurfY(vWorldPos.xz, uTime);
    float aboveWaterMask = isCliffGrass ? 1.0 : smoothstep(waveSurfY - 0.16, waveSurfY + 0.28, vWorldPos.y);
    float underwaterMask = 1.0 - aboveWaterMask;

    float vertexFlatness = (vParam.x < 0.5) ? clamp(1.0 - vParam.y, 0.0, 1.0) : 1.0;

    vec3 blendN = abs(geomN);
    if (vParam.x < 0.5) {
        float steepBlend = smoothstep(0.68, 0.25, vertexFlatness);
        blendN.y = mix(blendN.y, min(blendN.y, vertexFlatness), steepBlend * 0.85);
    }

    vec3 blend = max(blendN, vec3(0.0001));
    blend = blend * blend;
    blend = blend * blend;
    blend /= (blend.x + blend.y + blend.z);

    vec3 N = geomN;
    float vibStrength = isCliffGrass ? 1.24
                      : (isMetal ? 1.08
                      : ((vParam.x > 1.5) ? uVibrance : mix(1.0, uVibrance, 0.50)));
    vec3 baseCol = applyVibrance(clamp(vColor, 0.0, 1.0), vibStrength);
    float ao = 1.0;
    float rockDetailH = 0.5;
    float rockCrevice = 0.6;

    if (vParam.x < 1.5) {
        const mat2 rotA = mat2( 1.000,  0.000,  0.000,  1.000);
        const mat2 rotB = mat2( 0.800, -0.600,  0.600,  0.800);
        const mat2 rotC = mat2(-0.540, -0.841,  0.841, -0.540);

        vec3 pMacro, pMicro, pFine;
        float hMacro, hMicro, hFine;
        float cMacro, cMicro, cFine;

        sampleTriplanarDetailRot(uRockTex, vWorldPos * 0.036, blend, rotA, vec2(0.0), pMacro, hMacro, cMacro);
        vec3 warpedPos = vWorldPos + pMacro * 1.45;

        sampleTriplanarDetailRot(uRockTex, warpedPos * 0.19, blend, rotB, vec2(0.37, 0.71), pMicro, hMicro, cMicro);

        float fineWeight = 1.0 - smoothstep(75.0, 195.0, dist);
        if (fineWeight > 0.01) {
            sampleTriplanarDetailRot(uRockTex, warpedPos * 0.88, blend, rotC, vec2(0.61, 0.19), pFine, hFine, cFine);
        } else {
            pFine = pMicro;
            hFine = hMicro;
            cFine = cMicro;
        }

        // Subtle tilted non-periodic rock veins (no horizontal banding on vertical cliffs)
        float tiltY = vWorldPos.y * 0.32 + vWorldPos.x * 0.11 - vWorldPos.z * 0.09;
        float veinA = sin(tiltY + hMacro * 6.5 + hMicro * 2.4);
        float veinB = sin(tiltY * 1.73 - vWorldPos.x * 0.17 + cMacro * 5.8);
        float strataMask = smoothstep(0.32, 0.76, hMacro) * (1.0 - abs(geomN.y));
        float strataRidge = (veinA * veinB) * 0.045 * strataMask;
        vec3 strataPerturb = vec3(0.0, (veinA * 0.5 + veinB * 0.5) * 0.055 * strataMask, 0.0);

        vec3 perturb = pMacro * 0.52 + pMicro * 0.50 + pFine * (0.34 * fineWeight) + strataPerturb;
        N = normalize(geomN + perturb * mix(0.92, 1.12, aboveWaterMask));

        float detailHeight = hMacro * 0.44 + hMicro * 0.38 + hFine * 0.18;
        float cavity       = cMacro * 0.50 + cMicro * 0.35 + cFine * 0.15;
        float crevice      = smoothstep(0.10, 0.78, cavity * 0.62 + detailHeight * 0.38);
        ao = crevice * 0.62 + 0.38;
        rockDetailH = detailHeight;
        rockCrevice = crevice;

        if (vParam.x < 0.5) {
            float rockEdgeNoise = (detailHeight - 0.5) * 0.24 + (cavity - 0.5) * 0.16;
            float smoothUp = min(min(geomN.y, N.y), mix(geomN.y, vertexFlatness, 0.55));
            float wallMask = smoothstep(0.66, 0.34, smoothUp + rockEdgeNoise);
            float abyssM   = smoothstep(-24.0, -52.0, vWorldPos.y);
            vec3 mineralRock = mix(vec3(0.16, 0.22, 0.27), vec3(0.24, 0.30, 0.33), detailHeight);
            mineralRock = mix(mineralRock, vec3(0.07, 0.10, 0.15), abyssM);
            baseCol = mix(baseCol, mineralRock, wallMask * 0.82);

            float edgeWear = smoothstep(0.68, 0.92, detailHeight) * wallMask * (1.0 - abyssM);
            baseCol += vec3(0.055, 0.068, 0.072) * edgeWear;

            // Rich volcanic basalt, sun-warmed ochre mineral ridges & lush mossy ledges above water
            if (aboveWaterMask > 0.01) {
                vec3 darkBasalt  = vec3(0.13, 0.15, 0.17);
                vec3 warmSandst  = vec3(0.42, 0.38, 0.31);
                vec3 coastalRock = mix(darkBasalt, warmSandst, smoothstep(0.20, 0.85, detailHeight));
                // Salt-bleached ridge highlights on exposed rock edges
                float ridgeWear  = smoothstep(0.72, 0.94, detailHeight) * (1.0 - abs(geomN.y) * 0.5);
                coastalRock += vec3(0.14, 0.13, 0.10) * ridgeWear;

                float dryTop = smoothstep(0.32, 0.72, geomN.y) * smoothstep(waveSurfY + 0.9, waveSurfY + 3.0, vWorldPos.y);
                vec3 lushMoss = mix(vec3(0.09, 0.26, 0.07), vec3(0.24, 0.44, 0.11), detailHeight);
                coastalRock = mix(coastalRock, lushMoss, dryTop * 0.78);
                baseCol = mix(baseCol, coastalRock, aboveWaterMask * 0.84);
            }
        }

        vec3 creviceTint = mix(mix(uWaterColorDeep * 0.46, vec3(0.18, 0.22, 0.28), aboveWaterMask), vec3(1.0), crevice);
        baseCol = clamp(baseCol * creviceTint * (0.70 + detailHeight * 0.54 + strataRidge), 0.0, 1.25);
    } else if (vParam.x < 4.5) {
        const mat2 rotOrg = mat2(0.800, -0.600, 0.600, 0.800);
        vec3 pOrg;
        float hOrg, cOrg;
        sampleTriplanarDetailRot(uRockTex, vWorldPos * 0.46, blend, rotOrg, vec2(0.2, 0.4), pOrg, hOrg, cOrg);
        float orgRelief = (vParam.x < 2.5) ? 0.34 : 0.24;
        N = normalize(geomN + pOrg * orgRelief);
        ao = 0.78 + hOrg * 0.22;
        baseCol *= (0.82 + hOrg * 0.36);
    } else if (isCliffGrass) {
        // Rich root-to-tip ambient occlusion for sunlit coastal grass blades
        ao = mix(0.34, 1.0, smoothstep(0.0, 0.62, clamp(vParam.y, 0.0, 1.0)));
    } else if (isMetal) {
        const mat2 rotM = mat2(0.800, -0.600, 0.600, 0.800);
        vec3 pMet;
        float hMet, cMet;
        sampleTriplanarDetailRot(uRockTex, vWorldPos * (isGoldMetal ? 3.4 : 1.75), blend, rotM, vec2(0.13, 0.57), pMet, hMet, cMet);
        N = normalize(geomN + pMet * (isGoldMetal ? 0.18 : 0.34));
        rockDetailH = hMet;
        rockCrevice = cMet;
        if (isGoldMetal) {
            ao = 0.84 + hMet * 0.16;
            baseCol = mix(baseCol, vec3(1.0, 0.80, 0.24), 0.30) * (0.88 + hMet * 0.24);
        } else {
            // Forged iron chest bands with subtle marine patina in recesses
            ao = 0.66 + cMet * 0.34;
            vec3 patina = vec3(0.11, 0.24, 0.22);
            baseCol = mix(patina, baseCol * (0.76 + hMet * 0.44), smoothstep(0.22, 0.68, hMet));
        }
    }
)"

#define DEEPDIVE_ENV_FRAG_PART3 R"(
    float shadow = calcUnderwaterShadow(vLightSpacePos, geomN, L);
    float directShadow = mix(0.14, 1.0, shadow);

    float abyssDark = smoothstep(-22.0, -56.0, vWorldPos.y);
    float sunSurvival = mix(1.0, 0.03, abyssDark);
    float ambSurvival = mix(1.0, 0.08, abyssDark);

    float wrapDiff = clamp((dot(N, L) + 0.44) / 1.44, 0.0, 1.0);
    float hemi = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 H = normalize(L + V + vec3(0.0001));
    float specBase = clamp(dot(N, H), 0.0, 1.0);
    float spec = pow(max(specBase, 0.0001), 28.0) * step(0.0002, specBase) * 0.24 * ao * shadow * sunSurvival;

    float rimBase = clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0);
    float rim = rimBase * rimBase * rimBase * 0.28 * mix(0.40, 1.0, shadow) * ambSurvival;

    float sss = 0.0;
    if ((vParam.x > 1.5 && vParam.x < 4.5) || isCliffGrass) {
        float backLight = clamp(dot(V, -L + N * 0.32), 0.0, 1.0);
        sss = ((backLight * backLight) * 0.85 + 0.16) * mix(0.35, 1.0, shadow) * sunSurvival;
    }

    vec2 caustProj = vWorldPos.xz - vWorldPos.y * (L.xz / max(L.y, 0.45));
    float caust = organicCaustics(caustProj, uTime);
    float depthAtten = clamp((vWorldPos.y + 34.0) / 58.0, 0.08, 1.0);
    float slopeUp = min(max(geomN.y, 0.0), vertexFlatness);
    float slopeCaustFade = smoothstep(0.42, 0.82, slopeUp);
    float sunFaceFade = smoothstep(0.08, 0.46, dot(geomN, L));
    float caustMask = slopeCaustFade * sunFaceFade * depthAtten * ao * shadow * underwaterMask * (1.0 - abyssDark);

    vec3 sunColor = uSunColor;
    vec3 ambientColor = mix(uWaterColorDeep * 0.82, uWaterColorShallow * 1.04,
                            clamp(hemi * 0.55 + depthAtten * 0.45, 0.0, 1.0) * mix(0.48, 1.0, shadow));
    ambientColor *= ambSurvival;

    vec3 litColor;
    if (isGoldMetal) {
        vec3 goldF0 = vec3(1.0, 0.82, 0.28);
        float ndl = clamp(dot(N, L), 0.0, 1.0);
        float fresnel = pow(rimBase, 4.0);
        float spBroad = pow(max(specBase, 0.0001), 22.0) * step(0.0002, specBase) * 1.15;
        float spSharp = pow(max(specBase, 0.0001), 96.0) * step(0.0002, specBase) * 2.35;
        // Coin-edge micro-glint triggered by caustics and viewing angle
        float coinSparkle = smoothstep(0.68, 0.94, rockDetailH) * (0.35 + 0.65 * caust)
                          * (0.45 + 0.55 * pow(max(specBase, 0.0001), 12.0));
        vec3 envRefl = mix(uWaterColorDeep * 0.95, uWaterColorShallow * 1.45 + sunColor * 0.45, hemi)
                     * ambSurvival;

        litColor = baseCol * ao * (ambientColor * 0.48 + sunColor * (ndl * 0.85 + 0.15) * directShadow * sunSurvival)
                 + goldF0 * envRefl * (0.42 + 0.58 * fresnel) * ao
                 + goldF0 * sunColor * (spBroad + spSharp) * directShadow * sunSurvival
                 + goldF0 * sunColor * (caust * caustMask * 1.65 + coinSparkle * 0.90 * depthAtten * sunSurvival);
    } else if (isIronMetal) {
        float spIron = pow(max(specBase, 0.0001), 42.0) * step(0.0002, specBase) * 0.72 * ao * directShadow * sunSurvival;
        float ironFres = pow(rimBase, 4.0) * 0.32 * ambSurvival;
        litColor = baseCol * ao * (ambientColor * 0.64 + sunColor * wrapDiff * 1.05 * directShadow * sunSurvival)
                 + mix(vec3(0.55, 0.62, 0.68), sunColor, 0.55) * spIron
                 + uWaterColorShallow * ironFres * depthAtten
                 + sunColor * caust * caustMask * 0.55;
    } else {
        litColor = baseCol * ao * (ambientColor * 0.70 + sunColor * wrapDiff * 1.14 * directShadow * sunSurvival)
                 + sunColor * spec
                 + uWaterColorShallow * rim * depthAtten;
        litColor += sunColor * caust * caustMask * 0.94;
    }

    if (vParam.x > 2.5 && vParam.x < 3.5) {
        vec3 kelpSssCol = mix(baseCol * 1.25, vec3(0.56, 0.94, 0.34), 0.45);
        litColor += kelpSssCol * sss * 0.95;
    } else if (vParam.x > 1.5 && vParam.x <= 2.5) {
        litColor += baseCol * 1.10 * sss * 0.72;
    }

    // True HDR daylight shading: crisp key-to-fill contrast, deep crevices, glossy wet shoreline & glowing grass
    if (aboveWaterMask > 0.005) {
        float aboveH = max(vWorldPos.y - waveSurfY, 0.0);
        float wetBand = (isCliffGrass || isMetal) ? 0.0
                                                  : ((1.0 - smoothstep(0.15, 2.55, aboveH)) * smoothstep(-0.15, 0.08, vWorldPos.y - waveSurfY));

        vec3 dayAlbedo = baseCol * mix(1.0, 0.38, wetBand * (vParam.x < 1.5 ? 1.0 : 0.25));
        float dayAO = mix(ao, pow(max(ao, 0.01), 1.32), (vParam.x < 1.5) ? 0.85 : 0.45);

        float dayNdl    = clamp(dot(N, L), 0.0, 1.0);
        float dayShadow = mix(0.08, 1.0, shadow);
        vec3 hdrSun     = vec3(2.85, 2.54, 2.06);

        // Cool zenith sky fill from above + subtle turquoise ocean bounce from below
        vec3 oceanBounce = vec3(0.07, 0.24, 0.34) * (1.0 - smoothstep(0.0, 18.0, aboveH) * 0.65);
        vec3 skyTopAmb   = vec3(0.24, 0.46, 0.84);
        vec3 skyAmb      = mix(oceanBounce, skyTopAmb, hemi);

        // Dual-lobe specular: crisp sunlit wet rock sparkle + dry mineral micro-glint
        float specTight = pow(max(specBase, 0.0001), mix(36.0, 128.0, wetBand)) * step(0.0002, specBase)
                        * (isCliffGrass ? 0.14 : mix(0.09, 1.35, wetBand)) * dayAO * shadow;
        float specBroad = pow(max(specBase, 0.0001), mix(14.0, 26.0, wetBand)) * step(0.0002, specBase)
                        * (isCliffGrass ? 0.05 : mix(0.04, 0.34, wetBand)) * dayAO * shadow;

        // Fresnel sky sheen on wet coastal stone
        float wetFresnel = pow(rimBase, 4.0) * mix(0.05, 0.44, wetBand) * (0.4 + 0.6 * rockCrevice);

        vec3 dayLit = dayAlbedo * dayAO * (skyAmb * 0.64 + hdrSun * (dayNdl * 0.92 + wrapDiff * 0.10) * dayShadow)
                    + hdrSun * (specTight + specBroad)
                    + mix(vec3(0.36, 0.62, 0.92), vec3(0.70, 0.88, 1.04), hemi) * wetFresnel;

        if (isCliffGrass) {
            float bladeH = clamp(vParam.y, 0.0, 1.0);
            float tipGlow = smoothstep(0.22, 1.0, bladeH);
            vec3 grassTrans = mix(dayAlbedo * 1.25, vec3(0.64, 0.94, 0.18), 0.45);
            dayLit += grassTrans * hdrSun * (sss * (0.36 + 0.56 * tipGlow));
            // Subtle sunlit edge sheen on swaying grass tips
            dayLit += hdrSun * (pow(rimBase, 3.0) * tipGlow * dayShadow * 0.18);
        } else if (vParam.x > 1.5 && vParam.x < 4.5) {
            dayLit += dayAlbedo * hdrSun * sss * 0.36;
        }
        litColor = mix(litColor, dayLit, aboveWaterMask);
    }

    if (vParam.x < 1.5) {
        float belowSurf = waveSurfY - vWorldPos.y;
        if (belowSurf > -0.45 && belowSurf < 2.6) {
            float band = (1.0 - smoothstep(0.0, 2.5, max(belowSurf, 0.0))) * smoothstep(-0.45, 0.08, belowSurf);
            vec4 b1 = sampleTriplanar(uRockTex, vWorldPos * 0.48 + vec3(0.0, -uTime * 0.18, 0.0), blend);
            vec4 b2 = sampleTriplanar(uRockTex, vWorldPos * 1.35 + vec3(0.0, -uTime * 0.34, 0.0), blend);

            float foamRibbon = (1.0 - smoothstep(0.0, 0.58, abs(belowSurf))) * (0.48 + 0.52 * b1.a);
            float bubbleVeil = smoothstep(0.42, 0.82, b1.a * 0.55 + b2.a * 0.45) * band;
            float microBubbles = smoothstep(0.76, 0.91, b2.a) * band * 1.15;
            float cliffFoam = clamp(foamRibbon * 0.90 + bubbleVeil * 0.72 + microBubbles, 0.0, 1.0);

            vec3 uwFoamCol  = mix(uWaterColorShallow * 1.30, vec3(0.95, 1.02, 1.05), 0.72) * mix(vec3(1.0), uSunColor, 0.55);
            vec3 dayFoamCol = mix(vec3(0.44, 0.62, 0.82), vec3(1.55, 1.60, 1.66), 0.35 + 0.65 * clamp(dot(geomN, L), 0.0, 1.0));
            vec3 surfFoamCol = mix(uwFoamCol, dayFoamCol, float(uCamAboveWater));
            litColor = mix(litColor, surfFoamCol, cliffFoam * 0.82);
        }
    }

    // Bathyscaphe twin-headlight spotlight (illuminates wrecks, chests, gold coins & abyssal trenches)
    if (underwaterMask > 0.01) {
        vec3 hlSpecTint = isGoldMetal ? vec3(1.0, 0.84, 0.34) : (isIronMetal ? vec3(0.75, 0.80, 0.85) : vec3(0.95, 0.98, 1.0));
        float hlSpecPow = isGoldMetal ? 64.0 : (isIronMetal ? 38.0 : 24.0);
        float hlSpecStr = isGoldMetal ? 2.40 : (isIronMetal ? 0.85 : 0.28);
        float hlMetal   = isGoldMetal ? 0.90 : (isIronMetal ? 0.60 : 0.0);
        litColor += evalBathyscapheHeadlight(vWorldPos, N, V, baseCol * ao,
                                             hlSpecTint, hlSpecPow, hlSpecStr, hlMetal) * underwaterMask;
    }

    vec3 lureCol = vec3(0.45, 1.25, 1.15);
    for (int i = 0; i < uLureCount; ++i) {
        vec3 toL = uLurePos[i] - vWorldPos;
        float d2 = dot(toL, toL);
        if (d2 < 1150.0) {
            float d = sqrt(max(d2, 0.01));
            vec3 lDir = toL / d;
            float pulse = 0.84 + 0.16 * sin(uTime * 3.1 + float(i) * 1.9);
            float atten = pulse / (1.0 + 0.018 * d2);
            float ndl = clamp((dot(N, lDir) + 0.25) / 1.25, 0.0, 1.0);
            litColor += baseCol * lureCol * (ndl * atten * 3.4) * underwaterMask;
        }
    }

    float bioFogScale = 1.0;
    if (vParam.x > 4.5 && vParam.x < 5.5) {
        float pulse = 0.72 + 0.28 * sin(uTime * 3.0 + vWorldPos.y * 1.3 + vWorldPos.x * 0.8 + vWorldPos.z * 0.7);
        litColor = vColor * (1.35 + 0.75 * pulse);
        bioFogScale = 0.58;
    } else if (vParam.x > 3.5 && vParam.x < 4.5) {
        float tip = clamp(vParam.y, 0.0, 1.0);
        float pulse = 0.68 + 0.32 * sin(uTime * 2.2 + vWorldPos.x * 0.35 + vWorldPos.z * 0.35 + tip * 3.0);
        litColor += vColor * (0.35 + tip * tip * 1.75) * pulse;
        bioFogScale = 1.0 - tip * 0.52;
    } else if (vParam.x > 2.5 && vParam.x < 3.5) {
        vec4 bioSample = sampleTriplanar(uRockTex, vWorldPos * 1.45, blend);
        float glowMask = smoothstep(0.78, 0.88, bioSample.a);
        float pulse = 0.55 + 0.45 * sin(uTime * 2.8 + vWorldPos.y * 1.5 + vWorldPos.x);
        litColor += vec3(0.58, 1.25, 0.76) * glowMask * pulse * 0.95 * underwaterMask;
    }

    vec3 outCol;
    if (uCamAboveWater == 1) {
        outCol = applyAboveWaterMist(litColor, vWorldPos, -V, dist, L);
        FragColor = vec4(clamp(outCol, 0.0, 32.0), 1.0);
    } else {
        float fogDensity = mix(0.0155 * uFogScale, 0.0220, abyssDark);
        vec3 transmittance = exp(-dist * bioFogScale * fogDensity * vec3(1.85, 1.06, 0.86));

        float camHeightFactor = clamp((uCamPos.y + 34.0) / 62.0, 0.06, 1.0);
        float fogHeightFactor = mix(camHeightFactor, depthAtten, 0.35);
        vec3 fogColor = computeUnderwaterFogColor(-V, L, fogHeightFactor, abyssDark);

        outCol = litColor * transmittance + fogColor * (1.0 - transmittance);
        FragColor = vec4(clamp(outCol, 0.0, 8.0), 1.0);
    }
}
)"

inline const char* EnvironmentFrag =
    "#version 330 core\n"
    DEEPDIVE_ENV_FRAG_PART1
        DEEPDIVE_ENV_FRAG_PART2
            DEEPDIVE_ENV_FRAG_PART3;

inline const char* EnvironmentFrag400 =
    "#version 400 core\n"
    DEEPDIVE_ENV_FRAG_PART1
        DEEPDIVE_ENV_FRAG_PART2
            DEEPDIVE_ENV_FRAG_PART3;

#undef DEEPDIVE_ENV_FRAG_PART1
#undef DEEPDIVE_ENV_FRAG_PART2
#undef DEEPDIVE_ENV_FRAG_PART3

// ============================================================================
// HARDWARE TESSELLATION SHADERS (OpenGL 4.0 Core — Terrain LOD0 + Rock LOD0)
// ============================================================================

inline const char* EnvTessVert = R"(#version 400 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec2 aParam;

out vec3 vPos_TCS;
out vec3 vNormal_TCS;
out vec3 vColor_TCS;
out vec2 vParam_TCS;

void main() {
    vPos_TCS    = aPos;
    vNormal_TCS = aNormal;
    vColor_TCS  = aColor;
    vParam_TCS  = aParam;
}
)";

inline const char* EnvTessControl = R"(#version 400 core
layout(vertices = 3) out;

in vec3 vPos_TCS[];
in vec3 vNormal_TCS[];
in vec3 vColor_TCS[];
in vec2 vParam_TCS[];

out vec3 vPos_TES[];
out vec3 vNormal_TES[];
out vec3 vColor_TES[];
out vec2 vParam_TES[];

uniform vec3 uCamPos;
uniform float uMaxTessLevel;

float calcEdgeTess(vec3 pA, vec3 pB) {
    vec3 mid = 0.5 * (pA + pB);
    float dist = length(uCamPos - mid);
    // Fade tessellation down to 1.0 before the LOD0->LOD1 boundary to avoid cracks
    float t = 1.0 - smoothstep(16.0, 135.0, dist);
    float maxL = min(uMaxTessLevel, 6.0);
    return mix(1.0, maxL, t * t);
}

void main() {
    vPos_TES[gl_InvocationID]    = vPos_TCS[gl_InvocationID];
    vNormal_TES[gl_InvocationID] = vNormal_TCS[gl_InvocationID];
    vColor_TES[gl_InvocationID]  = vColor_TCS[gl_InvocationID];
    vParam_TES[gl_InvocationID]  = vParam_TCS[gl_InvocationID];

    if (gl_InvocationID == 0) {
        float e0 = calcEdgeTess(vPos_TCS[1], vPos_TCS[2]);
        float e1 = calcEdgeTess(vPos_TCS[2], vPos_TCS[0]);
        float e2 = calcEdgeTess(vPos_TCS[0], vPos_TCS[1]);

        gl_TessLevelOuter[0] = e0;
        gl_TessLevelOuter[1] = e1;
        gl_TessLevelOuter[2] = e2;
        gl_TessLevelInner[0] = max(1.0, (e0 + e1 + e2) * 0.3333333);
    }
}
)";

inline const char* EnvTessEval = R"(#version 400 core
layout(triangles, fractional_even_spacing, ccw) in;

in vec3 vPos_TES[];
in vec3 vNormal_TES[];
in vec3 vColor_TES[];
in vec2 vParam_TES[];

uniform sampler2D uRockTex;
uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform vec3 uCamPos;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vColor;
out vec2 vParam;
out vec4 vLightSpacePos;

float sampleTriplanarHeightLod(vec3 p, vec3 blend, float lod) {
    float hx = textureLod(uRockTex, p.yz, lod).a;
    float hy = textureLod(uRockTex, p.xz, lod).a;
    float hz = textureLod(uRockTex, p.xy, lod).a;
    return hx * blend.x + hy * blend.y + hz * blend.z;
}

void main() {
    vec3 b = gl_TessCoord;

    vec3 pos = b.x * vPos_TES[0] + b.y * vPos_TES[1] + b.z * vPos_TES[2];
    vec3 nSum = b.x * vNormal_TES[0] + b.y * vNormal_TES[1] + b.z * vNormal_TES[2];
    vec3 norm = (length(nSum) > 0.0001) ? normalize(nSum) : vec3(0.0, 1.0, 0.0);
    vec3 col = b.x * vColor_TES[0] + b.y * vColor_TES[1] + b.z * vColor_TES[2];
    vec2 param = b.x * vParam_TES[0] + b.y * vParam_TES[1] + b.z * vParam_TES[2];

    float dist = length(uCamPos - pos);
    float dispFade = 1.0 - smoothstep(22.0, 120.0, dist);

    if (dispFade > 0.001 && param.x < 0.5) {
        vec3 blend = max(abs(norm), vec3(0.0001));
        blend = blend * blend;
        blend = blend * blend;
        blend /= (blend.x + blend.y + blend.z);

        float lod = clamp(dist * 0.025, 0.5, 3.0);
        float hMacro = sampleTriplanarHeightLod(pos * 0.036, blend, lod);
        float hMicro = sampleTriplanarHeightLod(pos * 0.19,  blend, lod + 0.5);
        float h = hMacro * 0.62 + hMicro * 0.38;

        float amp = mix(0.22, 0.42, clamp(param.y, 0.0, 1.0));
        pos += norm * ((h - 0.5) * amp * dispFade);
    }

    vWorldPos      = pos;
    vNormal        = norm;
    vColor         = col;
    vParam         = param;
    vLightSpacePos = uLightSpaceMatrix * vec4(pos, 1.0);
    gl_Position    = uViewProj * vec4(pos, 1.0);
}
)";

inline const char* InstPropTessVert = R"(#version 400 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec2 aParam;
layout(location = 4) in vec4 aInstPosScaleXZ; // xyz: worldPos, w: scaleXZ
layout(location = 5) in vec4 aInstRotScaleY;  // x: yaw, y: pitch, z: roll, w: scaleY
layout(location = 6) in vec4 aInstTintFlags;  // rgb: tint, w: flags

uniform vec3 uCarpetTint;
uniform vec3 uKelpTint;

out vec3 vPos_TCS;
out vec3 vNormal_TCS;
out vec3 vColor_TCS;
out vec2 vParam_TCS;
out vec4 vSwayInfo_TCS; // xy: instance root XZ, zw: local aPos.xz

void main() {
    float sx = max(aInstPosScaleXZ.w, 0.01);
    float sy = max(aInstRotScaleY.w,  0.01);

    vec3 localPos = vec3(aPos.x * sx, aPos.y * sy, aPos.z * sx);
    vec3 localN   = normalize(vec3(aNormal.x * sy, aNormal.y * sx, aNormal.z * sy));

    float yaw   = aInstRotScaleY.x;
    float pitch = aInstRotScaleY.y;
    float roll  = aInstRotScaleY.z;

    float cy = cos(yaw),   syw = sin(yaw);
    float cp = cos(pitch), sp  = sin(pitch);
    float cr = cos(roll),  sr  = sin(roll);

    mat3 rotY = mat3(cy, 0.0, -syw,  0.0, 1.0, 0.0,  syw, 0.0, cy);
    mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,   0.0, sp, cp);
    mat3 rotZ = mat3(cr, sr, 0.0,   -sr, cr, 0.0,    0.0, 0.0, 1.0);
    mat3 rot  = rotY * rotX * rotZ;

    vec3 col = aColor * aInstTintFlags.rgb;
    if (aParam.x < 4.5) {
        if (aInstTintFlags.w > 1.5) {
            col = mix(col, col * uKelpTint, 0.58);
        } else if (aInstTintFlags.w > 0.5) {
            col = mix(col, col * uCarpetTint, 0.78);
        }
    }

    vPos_TCS      = rot * localPos + aInstPosScaleXZ.xyz;
    vNormal_TCS   = normalize(rot * localN);
    vColor_TCS    = col;
    vParam_TCS    = aParam;
    vSwayInfo_TCS = vec4(aInstPosScaleXZ.x, aInstPosScaleXZ.z, aPos.x, aPos.z);
}
)";

inline const char* InstPropTessControl = R"(#version 400 core
layout(vertices = 3) out;

in vec3 vPos_TCS[];
in vec3 vNormal_TCS[];
in vec3 vColor_TCS[];
in vec2 vParam_TCS[];
in vec4 vSwayInfo_TCS[];

out vec3 vPos_TES[];
out vec3 vNormal_TES[];
out vec3 vColor_TES[];
out vec2 vParam_TES[];
out vec4 vSwayInfo_TES[];

uniform vec3 uCamPos;
uniform float uMaxTessLevel;

float calcEdgeTess(vec3 pA, vec3 pB, bool isFlora) {
    vec3 mid = 0.5 * (pA + pB);
    float dist = length(uCamPos - mid);
    float nearD = isFlora ? 8.0  : 14.0;
    float farD  = isFlora ? 62.0 : 115.0;
    float capL  = isFlora ? 4.0  : 5.0;
    float t = 1.0 - smoothstep(nearD, farD, dist);
    float maxL = min(uMaxTessLevel, capL);
    return mix(1.0, maxL, t * t);
}

void main() {
    vPos_TES[gl_InvocationID]      = vPos_TCS[gl_InvocationID];
    vNormal_TES[gl_InvocationID]   = vNormal_TCS[gl_InvocationID];
    vColor_TES[gl_InvocationID]    = vColor_TCS[gl_InvocationID];
    vParam_TES[gl_InvocationID]    = vParam_TCS[gl_InvocationID];
    vSwayInfo_TES[gl_InvocationID] = vSwayInfo_TCS[gl_InvocationID];

    if (gl_InvocationID == 0) {
        bool isFlora = max(vParam_TCS[0].x, max(vParam_TCS[1].x, vParam_TCS[2].x)) > 1.5;
        float e0 = calcEdgeTess(vPos_TCS[1], vPos_TCS[2], isFlora);
        float e1 = calcEdgeTess(vPos_TCS[2], vPos_TCS[0], isFlora);
        float e2 = calcEdgeTess(vPos_TCS[0], vPos_TCS[1], isFlora);

        gl_TessLevelOuter[0] = e0;
        gl_TessLevelOuter[1] = e1;
        gl_TessLevelOuter[2] = e2;
        gl_TessLevelInner[0] = max(1.0, (e0 + e1 + e2) * 0.3333333);
    }
}
)";

inline const char* InstPropTessEval = R"(#version 400 core
layout(triangles, fractional_even_spacing, ccw) in;

in vec3 vPos_TES[];
in vec3 vNormal_TES[];
in vec3 vColor_TES[];
in vec2 vParam_TES[];
in vec4 vSwayInfo_TES[];

uniform sampler2D uRockTex;
uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform vec3 uCamPos;
uniform float uTime;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vColor;
out vec2 vParam;
out vec4 vLightSpacePos;

vec3 safeNorm(vec3 v) {
    float l = length(v);
    return (l > 0.0001) ? (v / l) : vec3(0.0, 1.0, 0.0);
}

float sampleTriplanarHeightLod(vec3 p, vec3 blend, float lod) {
    float hx = textureLod(uRockTex, p.yz, lod).a;
    float hy = textureLod(uRockTex, p.xz, lod).a;
    float hz = textureLod(uRockTex, p.xy, lod).a;
    return hx * blend.x + hy * blend.y + hz * blend.z;
}

void main() {
    vec3 b = gl_TessCoord;

    vec3 p0 = vPos_TES[0], p1 = vPos_TES[1], p2 = vPos_TES[2];
    vec3 n0 = safeNorm(vNormal_TES[0]);
    vec3 n1 = safeNorm(vNormal_TES[1]);
    vec3 n2 = safeNorm(vNormal_TES[2]);

    vec3 pLin     = b.x * p0 + b.y * p1 + b.z * p2;
    vec3 norm     = safeNorm(b.x * n0 + b.y * n1 + b.z * n2);
    vec3 col      = b.x * vColor_TES[0] + b.y * vColor_TES[1] + b.z * vColor_TES[2];
    vec2 param    = b.x * vParam_TES[0] + b.y * vParam_TES[1] + b.z * vParam_TES[2];
    vec4 swayInfo = b.x * vSwayInfo_TES[0] + b.y * vSwayInfo_TES[1] + b.z * vSwayInfo_TES[2];

    float dist = length(uCamPos - pLin);

    // Crack-free per-edge Phong terms: each edge depends solely on its two endpoints & normals
    vec3 e01 = -dot(p1 - p0, n0) * n0 - dot(p0 - p1, n1) * n1;
    vec3 e12 = -dot(p2 - p1, n1) * n1 - dot(p1 - p2, n2) * n2;
    vec3 e20 = -dot(p0 - p2, n2) * n2 - dot(p2 - p0, n0) * n0;
    float c01 = smoothstep(0.28, 0.72, dot(n0, n1));
    float c12 = smoothstep(0.28, 0.72, dot(n1, n2));
    float c20 = smoothstep(0.28, 0.72, dot(n2, n0));

    vec3 pos = pLin;

    if (param.x < 1.5) {
        // Rocks & crags: crack-free per-edge Phong silhouette smoothing + triplanar displacement
        float fade = 1.0 - smoothstep(18.0, 105.0, dist);
        if (fade > 0.001) {
            vec3 phongDelta = b.x * b.y * mix(0.25, 1.0, c01) * e01
                            + b.y * b.z * mix(0.25, 1.0, c12) * e12
                            + b.z * b.x * mix(0.25, 1.0, c20) * e20;
            pos = pLin + phongDelta * (0.55 * fade);

            vec3 blend = max(abs(norm), vec3(0.0001));
            blend = blend * blend;
            blend = blend * blend;
            blend /= (blend.x + blend.y + blend.z);

            float lod = clamp(dist * 0.025, 0.5, 3.0);
            float hMacro = sampleTriplanarHeightLod(pos * 0.055, blend, lod);
            float hMicro = sampleTriplanarHeightLod(pos * 0.24,  blend, lod + 0.5);
            float h = hMacro * 0.60 + hMicro * 0.40;
            pos += norm * ((h - 0.5) * 0.26 * fade);
        }
    } else {
        // Flora: crack-free per-edge Phong smoothing + smooth post-tessellation sway
        float fade = 1.0 - smoothstep(10.0, 56.0, dist);
        if (fade > 0.001) {
            vec3 phongDelta = b.x * b.y * c01 * e01
                            + b.y * b.z * c12 * e12
                            + b.z * b.x * c20 * e20;
            pos = pLin + phongDelta * (0.42 * fade);
        }

        if (param.x > 5.5 && param.x < 6.5) {
            float h = clamp(param.y, 0.0, 1.0);
            float bend = h * h;
            vec2 windDir  = vec2(0.84, 0.54);
            vec2 crossDir = vec2(-windDir.y, windDir.x);

            float gustWave1 = sin(dot(pos.xz, vec2(0.11, 0.08)) - uTime * 3.2);
            float gustWave2 = sin(dot(pos.xz, vec2(-0.07, 0.15)) - uTime * 2.1 + 1.7);
            float gust = 0.58 + 0.42 * gustWave1 + 0.24 * gustWave2;

            float bladePhase = uTime * 5.4 + swayInfo.z * 5.7 + swayInfo.w * 6.3
                             + swayInfo.x * 0.37 + swayInfo.y * 0.29;
            float flutter = sin(bladePhase) * 0.18 * h + cos(bladePhase * 1.43) * 0.08 * bend;

            vec2 swayXZ = windDir * (0.68 * gust * bend + flutter * 0.45)
                        + crossDir * (flutter * 0.85 + sin(bladePhase * 0.55) * 0.16 * bend);
            pos.x += swayXZ.x;
            pos.z += swayXZ.y;
            pos.y -= length(swayXZ) * 0.26 * h;
            norm = safeNorm(norm + vec3(swayXZ.x * 0.42, 0.0, swayXZ.y * 0.42));
        } else if ((param.x > 4.5 && param.x < 5.5) || (param.x > 2.5 && param.x < 3.5)) {
            float h = clamp(param.y, 0.0, 1.0);
            float phase = uTime * 1.10 + swayInfo.x * 0.11 + swayInfo.y * 0.09;
            float hCurve = h * sqrt(h);
            float swayX = sin(phase + h * 2.8) * 1.25 * hCurve;
            float swayZ = cos(phase * 0.82 + h * 3.8) * 0.78 * (h * h);
            float flutter = sin(uTime * 2.6 + pos.y * 0.9 + swayInfo.z * 1.4) * 0.12 * h;
            pos.x += swayX + flutter;
            pos.z += swayZ + flutter;
            norm = safeNorm(norm + vec3(swayX * 0.14, 0.0, swayZ * 0.14));
        } else if (param.x > 3.5 && param.x < 4.5) {
            float h = clamp(param.y, 0.0, 1.0);
            float phase = uTime * 1.45 + swayInfo.x * 0.24 + swayInfo.y * 0.22;
            float swayX = sin(phase + h * 2.4) * 0.24 * (h * h);
            float swayZ = cos(phase * 0.85 + h * 2.8) * 0.20 * (h * h);
            pos.x += swayX;
            pos.z += swayZ;
            norm = safeNorm(norm + vec3(swayX * 0.22, 0.0, swayZ * 0.22));
        } else if (param.x > 1.5 && param.x < 2.5 && param.y > 0.01) {
            float h = clamp(param.y, 0.0, 1.0);
            float phase = uTime * 1.85 + pos.x * 0.30 + pos.z * 0.26;
            float bend = h * sqrt(h);
            float swayX = sin(phase + h * 2.0) * 0.26 * bend;
            float swayZ = cos(phase * 0.84 + h * 2.4) * 0.22 * bend;
            pos.x += swayX;
            pos.z += swayZ;
            norm = safeNorm(norm + vec3(swayX * 0.20, 0.0, swayZ * 0.20));
        }
    }

    vWorldPos      = pos;
    vNormal        = norm;
    vColor         = col;
    vParam         = param;
    vLightSpacePos = uLightSpaceMatrix * vec4(pos, 1.0);
    gl_Position    = uViewProj * vec4(pos, 1.0);
}
)";

// ============================================================================
// MARINE & AERIAL FAUNA SHADERS (Fish, Mantas, Whale, Anglers, Gulls, Sub, Crabs)
// ============================================================================

inline const char* FaunaVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec4 aInstPosScale;
layout(location = 4) in vec4 aInstRotPhase;  // x: yaw, y: phase, z: type (0=fish, 1=manta, 2=whale, 3=angler, 4=seagull, 5=bathyscaphe, 6=crab), w: bank
layout(location = 5) in vec4 aInstPitchTint; // x: pitch, yzw: colorTint

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform float uTime;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vColor;
out vec4 vLightSpacePos;
out float vEmissive;
out float vFaunaType;

void main() {
    vec3 localPos = aPos;
    vec3 localN = aNormal;

    if (aInstRotPhase.z < 0.5) {
        float phase = aInstRotPhase.y + uTime * 9.5;
        float pecW = smoothstep(0.165, 0.36, abs(localPos.x));
        float finBeat = phase * 0.85 + 1.1;
        localPos.z += sin(finBeat) * 0.055 * pecW;
        localPos.y += cos(finBeat) * 0.032 * pecW;
        float tailWeight = smoothstep(0.35, -0.75, localPos.z);
        float wave = sin(phase - localPos.z * 3.8) * 0.14 * tailWeight;
        float dWaveDz = -3.8 * cos(phase - localPos.z * 3.8) * 0.14 * tailWeight;
        localPos.x += wave;
        localN = normalize(vec3(localN.x - dWaveDz * localN.z, localN.y, localN.z));
    } else if (aInstRotPhase.z < 1.5) {
        float phase = aInstRotPhase.y + uTime * 2.4;
        float wingDist = abs(localPos.x);
        float wf = clamp(wingDist / 2.05, 0.0, 1.25);
        float wingFactor = wf * sqrt(wf);
        float waveArg = phase - wingDist * 1.05 - localPos.z * 0.35;
        float sW = sin(waveArg);
        float cW = cos(waveArg);
        float flap = sW * 0.44 * wingFactor;

        float dWfDx = (wingDist > 0.001 && wf < 1.25) ? (sign(localPos.x) / 2.05) : 0.0;
        float dFactorDx = 1.5 * sqrt(max(wf, 0.0001)) * dWfDx;
        float dFlapDx = 0.44 * (-1.05 * sign(localPos.x) * cW * wingFactor + sW * dFactorDx);
        float dFlapDz = 0.44 * (-0.35 * cW * wingFactor);

        float tailW = smoothstep(-0.95, -3.0, localPos.z);
        float tailArg = phase - 1.4 - localPos.z * 1.15;
        float tailWave = sin(tailArg) * 0.20 * (tailW * tailW);
        float dTailDz = -1.15 * cos(tailArg) * 0.20 * (tailW * tailW);

        localPos.y += flap + tailWave;
        localN = normalize(vec3(localN.x - dFlapDx * localN.y,
                                localN.y,
                                localN.z - (dFlapDz + dTailDz) * localN.y));
    } else if (aInstRotPhase.z < 2.5) {
        float phase = aInstRotPhase.y + uTime * 1.35;
        float tailWeight = smoothstep(1.2, -6.4, localPos.z);
        float w2 = tailWeight * tailWeight;
        float waveArg = phase - localPos.z * 0.50;
        float spineWave = sin(waveArg) * 0.58 * w2;
        float dWaveDz = -0.50 * cos(waveArg) * 0.58 * w2;

        float flipperWeight = clamp((abs(localPos.x) - 1.30) / 2.8, 0.0, 1.0)
                            * smoothstep(-1.4, 0.2, localPos.z);
        float finSway = sin(phase - abs(localPos.x) * 0.55) * 0.16 * flipperWeight;

        localPos.y += spineWave + finSway;
        localN = normalize(vec3(localN.x, localN.y, localN.z - dWaveDz * localN.y));
    } else if (aInstRotPhase.z < 3.5) {
        float phase = aInstRotPhase.y + uTime * 3.2;
        float tailW = smoothstep(-0.1, -1.6, localPos.z);
        localPos.x += sin(phase - localPos.z * 2.2) * 0.16 * tailW;

        float finW = smoothstep(0.65, 1.25, abs(localPos.x));
        localPos.y += sin(uTime * 4.2 + aInstRotPhase.y) * 0.08 * finW;

        float lureW = smoothstep(0.45, 1.35, localPos.z) * smoothstep(0.15, 0.85, localPos.y);
        localPos.x += sin(uTime * 2.1 + aInstRotPhase.y) * 0.09 * lureW;
        localPos.y += cos(uTime * 1.7 + aInstRotPhase.y) * 0.07 * lureW;
    } else if (aInstRotPhase.z < 4.5) {
        // Seagull: alternating wingbeat bursts & soaring glides with articulated outer wing lag
        float cycle = fract(uTime * 0.14 + aInstRotPhase.y * 0.13);
        float flapEnv = smoothstep(0.0, 0.08, cycle) * (1.0 - smoothstep(0.28, 0.40, cycle));
        float beatPhase = uTime * 7.2 + aInstRotPhase.y * 3.1;

        float absX = abs(localPos.x);
        float wingSign = sign(localPos.x);
        float wingDist = max(absX - 0.14, 0.0);
        float w = clamp(wingDist / 1.48, 0.0, 1.0);
        float wingActive = step(0.001, wingDist);
        float wPow = pow(max(w, 0.0001), 1.25) * wingActive;

        float beatArg = beatPhase - w * 1.15;
        float sB = sin(beatArg);
        float cB = cos(beatArg);
        float flapY   = sB * 0.58 * wPow * flapEnv;
        float bodyBob = -sin(beatPhase) * 0.055 * flapEnv * (1.0 - w);
        float glideY  = sin(uTime * 0.95 + aInstRotPhase.y) * 0.045 * w * (1.0 - flapEnv);

        float dWdx = (absX > 0.14 && w < 1.0) ? (wingSign / 1.48) : 0.0;
        float dWPowDx = 1.25 * pow(max(w, 0.0001), 0.25) * dWdx * wingActive;
        float dFlapDx = 0.58 * flapEnv * (sB * dWPowDx - 1.15 * cB * wPow * dWdx);

        localPos.y += flapY + bodyBob + glideY;
        localPos.x *= (1.0 - 0.08 * abs(sin(beatPhase - w * 0.8)) * w * flapEnv);
        localN = normalize(vec3(localN.x - dFlapDx * localN.y, localN.y, localN.z));
    } else if (aInstRotPhase.z < 5.5) {
        // Bathyscaphe: rigid hull + spinning 4-blade stern propeller around local Z axis
        if (localPos.z < -1.52 && length(localPos.xy) < 0.35) {
            float ang = aInstRotPhase.y;
            float cs = cos(ang), sn = sin(ang);
            localPos.xy = vec2(cs * localPos.x - sn * localPos.y,
                               sn * localPos.x + cs * localPos.y);
            localN.xy   = vec2(cs * localN.x - sn * localN.y,
                               sn * localN.x + cs * localN.y);
        }
    } else {
        // Crab: alternating 8-leg scuttling gait (walkAmp in fractional type prevents running in place)
        float walkAmp = clamp((aInstRotPhase.z - 6.0) / 0.45, 0.0, 1.0);
        float isLeg = smoothstep(0.30, 0.24, localPos.z) * smoothstep(0.42, 0.58, abs(localPos.x));
        if (walkAmp > 0.001 && isLeg > 0.001) {
            float legPhase = aInstRotPhase.y + localPos.z * 21.0 + (localPos.x >= 0.0 ? 0.0 : 3.1415926);
            localPos.y += max(0.0, sin(legPhase)) * 0.14 * isLeg * walkAmp;
            localPos.x += cos(legPhase) * 0.095 * isLeg * walkAmp;
            localPos.z += cos(legPhase) * 0.035 * isLeg * walkAmp;
        }
        float isClaw = smoothstep(0.28, 0.44, localPos.z);
        if (isClaw > 0.001) {
            float idleBob = sin(uTime * 2.5 + aInstPosScale.x * 1.3 + aInstPosScale.z * 0.9) * 0.022;
            localPos.y += idleBob * isClaw;
        }
    }

    localPos *= aInstPosScale.w;

    float yaw = aInstRotPhase.x;
    float pitch = aInstPitchTint.x;
    float bank = aInstRotPhase.w;

    float cy = cos(yaw), sy = sin(yaw);
    float cp = cos(pitch), sp = sin(pitch);
    float cb = cos(bank), sb = sin(bank);

    mat3 rotY = mat3(cy, 0.0, -sy,  0.0, 1.0, 0.0,  sy, 0.0, cy);
    mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,  0.0, sp, cp);
    mat3 rotZ = mat3(cb, sb, 0.0,   -sb, cb, 0.0,   0.0, 0.0, 1.0);
    mat3 rot = rotY * rotX * rotZ;

    vec3 worldPos = rot * localPos + aInstPosScale.xyz;
    vWorldPos = worldPos;
    vNormal = normalize(rot * localN);

    float maxC = max(aColor.r, max(aColor.g, aColor.b));
    vEmissive = smoothstep(1.20, 1.65, maxC);
    vColor = aColor * aInstPitchTint.yzw;
    vLightSpacePos = uLightSpaceMatrix * vec4(worldPos, 1.0);
    vFaunaType = aInstRotPhase.z;

    gl_Position = uViewProj * vec4(worldPos, 1.0);
}
)";

// Shared body for GLSL 330 and GLSL 400 fauna fragment shaders (split for MSVC C2026 16KB literal limit)
#define DEEPDIVE_FAUNA_FRAG_PART1 R"(
in vec3 vWorldPos;
in vec3 vNormal;
in vec3 vColor;
in vec4 vLightSpacePos;
in float vEmissive;
in float vFaunaType;

uniform sampler2D uRockTex;
uniform sampler2D uShadowMap;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uWaterColorDeep;
uniform vec3 uWaterColorShallow;
uniform float uVibrance;
uniform float uFogScale;
uniform float uTime;
uniform float uWaterY;
uniform float uFarPlane;
uniform int uCamAboveWater;
uniform int uEnableShadows;
uniform int uLureCount;
uniform vec3 uLurePos[8];
uniform vec3 uHeadlightPos;
uniform vec3 uHeadlightDir;
uniform vec3 uHeadlightColor;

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

vec3 evalFaunaHeadlight(vec3 worldPos, vec3 N, vec3 V, vec3 albedo, float specPow, float specStr) {
    if (dot(uHeadlightColor, uHeadlightColor) < 0.0001) return vec3(0.0);
    vec3 fromH = worldPos - uHeadlightPos;
    float d2 = dot(fromH, fromH);
    if (d2 > 4225.0 || d2 < 0.04) return vec3(0.0);

    float d = sqrt(d2);
    vec3 rayDir = fromH / d;
    float cosAng = dot(rayDir, normalize(uHeadlightDir));
    if (cosAng < 0.64) return vec3(0.0);

    float spot = smoothstep(0.83, 0.968, cosAng) * 0.86 + smoothstep(0.64, 0.90, cosAng) * 0.14;
    float atten = spot * exp(-d * 0.028) / (1.0 + 0.0065 * d2);
    vec3 lDir = -rayDir;
    float ndl = clamp((dot(N, lDir) + 0.25) / 1.25, 0.0, 1.0);
    vec3 hVec = normalize(lDir + V + vec3(0.0001));
    float spBase = clamp(dot(N, hVec), 0.0, 1.0);
    float sp = pow(max(spBase, 0.0001), specPow) * step(0.0002, spBase) * specStr;
    return (albedo * ndl + vec3(sp)) * uHeadlightColor * (atten * 3.0);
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

// Synchronized 1:1 with HDR SkyboxFrag & WaterSurfaceFrag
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

float sampleFaunaShadow(vec4 lightSpacePos, vec3 N, vec3 L) {
    if (uEnableShadows == 0) return 1.0;
    vec3 projCoords = lightSpacePos.xyz / max(lightSpacePos.w, 0.0001);
    projCoords = projCoords * 0.5 + 0.5;
    if (projCoords.z > 0.999 || projCoords.x < 0.001 || projCoords.x > 0.999 || projCoords.y < 0.001 || projCoords.y > 0.999) {
        return 1.0;
    }

    float bias = max(0.0038 * (1.0 - clamp(dot(N, L), 0.0, 1.0)), 0.0014);
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float d = texture(uShadowMap, projCoords.xy + vec2(x, y) * texelSize * 2.0).r;
            shadow += (projCoords.z - bias > d) ? 0.22 : 1.0;
        }
    }
    return shadow / 9.0;
}
)"

#define DEEPDIVE_FAUNA_FRAG_PART2 R"(
void main() {
    vec3 N = length(vNormal) > 0.0001 ? normalize(vNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) N = -N;
    vec3 viewVec = uCamPos - vWorldPos;
    float dist = length(viewVec);
    vec3 V = dist > 0.0001 ? (viewVec / dist) : vec3(0.0, 0.0, 1.0);
    vec3 L = normalize(uSunDir);

    bool isSeagull     = (vFaunaType > 3.5 && vFaunaType < 4.5);
    bool isBathyscaphe = (vFaunaType > 4.5 && vFaunaType < 5.5);
    bool isCrab        = (vFaunaType > 5.5);

    vec3 H = normalize(L + V + vec3(0.0001));
    float specBase = clamp(dot(N, H), 0.0, 1.0);
    float rimBase  = clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0);

    // True HDR sunlit feather shading for soaring seagulls (bright white dorsal, ocean-lit underside)
    if (isSeagull) {
        vec3 baseCol = clamp(vColor, 0.0, 1.05);
        float hemi = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
        float wrapSun = clamp((dot(N, L) + 0.28) / 1.28, 0.0, 1.0);
        vec3 hdrSun = vec3(2.65, 2.40, 1.98);
        vec3 oceanBounce = vec3(0.11, 0.34, 0.48);
        vec3 skyTop      = vec3(0.32, 0.58, 0.94);
        vec3 ambFill     = mix(oceanBounce, skyTop, hemi);

        // Luminous feather-edge backlight translucency against the midday sun
        float backLight = clamp(dot(V, -L + N * 0.25), 0.0, 1.0);
        float featherTrans = backLight * backLight * 0.32;
        float softSpec = pow(max(specBase, 0.0001), 18.0) * step(0.0002, specBase) * 0.14;
        float rimGlow  = rimBase * rimBase * 0.24;

        vec3 lit = baseCol * (ambFill * 0.68 + hdrSun * wrapSun * 0.88)
                 + baseCol * hdrSun * featherTrans
                 + hdrSun * softSpec
                 + vec3(0.86, 0.94, 1.06) * rimGlow;

        vec3 outCol = applyAboveWaterMist(lit, vWorldPos, -V, dist, L);
        FragColor = vec4(clamp(outCol, 0.0, 32.0), 1.0);
        return;
    }

    float waveSurfY = evalWaveSurfY(vWorldPos.xz, uTime);
    float aboveWaterMask = smoothstep(waveSurfY - 0.16, waveSurfY + 0.28, vWorldPos.y);
    float underwaterMask = 1.0 - aboveWaterMask;

    float shadow = sampleFaunaShadow(vLightSpacePos, N, L);
    float abyssDark = smoothstep(-22.0, -56.0, vWorldPos.y);
    float sunSurvival = mix(1.0, 0.04, abyssDark);
    float ambSurvival = mix(1.0, 0.08, abyssDark);

    float diff = clamp((dot(N, L) + 0.42) / 1.42, 0.0, 1.0) * shadow * sunSurvival;
    float spec = pow(max(specBase, 0.0001), 30.0) * step(0.0002, specBase) * 0.42 * shadow * sunSurvival;
    float rim = rimBase * rimBase * sqrt(rimBase) * 0.34 * ambSurvival;

    vec2 caustUV = vWorldPos.xz * 0.12 + vec2(uTime * 0.05, -uTime * 0.04);
    float h1 = texture(uRockTex, caustUV).a;
    float h2 = texture(uRockTex, caustUV * 1.4 - vec2(uTime * 0.04)).a;
    float caust = pow(clamp(1.0 - abs(h1 - h2) * 2.1, 0.0, 1.0), 4.0)
                * clamp(N.y, 0.0, 1.0) * shadow * underwaterMask * (1.0 - abyssDark);

    float depthAtten = clamp((vWorldPos.y + 34.0) / 58.0, 0.08, 1.0);
    vec3 ambient = mix(uWaterColorDeep, uWaterColorShallow * 1.05, depthAtten) * ambSurvival;
    vec3 sunColor = uSunColor;

    vec3 baseCol = applyVibrance(clamp(vColor, 0.0, 1.0), isBathyscaphe ? 1.12 : uVibrance);
    float hlActive = step(0.01, dot(uHeadlightColor, vec3(1.0)));
    float effectiveEmissive = isBathyscaphe ? (vEmissive * hlActive) : vEmissive;

    vec3 lit;
    if (isBathyscaphe) {
        bool isLensOff = (vEmissive > 0.15 && hlActive < 0.5);
        bool isGlass   = isLensOff || (vEmissive < 0.15 && (vColor.b - vColor.r) > 0.14 && vColor.r < 0.25);
        bool isPaint   = (!isGlass && vEmissive < 0.15 && vColor.r > 0.42);
        if (isLensOff) {
            baseCol = vec3(0.14, 0.18, 0.22);
        }

        float hemi = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
        float clearFres = pow(rimBase, 3.6);
        vec3 envRefl = mix(uWaterColorDeep * 0.85, uWaterColorShallow * 1.35 + sunColor * 0.35, hemi) * ambSurvival;

        if (isGlass) {
            // Acrylic spherical viewport dome: dark interior + crisp Fresnel & dual specular
            float gSpec = pow(max(specBase, 0.0001), 120.0) * step(0.0002, specBase) * 1.85 * shadow * sunSurvival;
            float gBroad = pow(max(specBase, 0.0001), 24.0) * step(0.0002, specBase) * 0.35 * shadow * sunSurvival;
            lit = baseCol * (ambient * 0.45 + sunColor * diff * 0.50)
                + mix(envRefl, vec3(0.68, 0.90, 1.0), 0.35) * (0.28 + 0.85 * clearFres)
                + sunColor * (gSpec + gBroad + caust * 0.40);
        } else if (isPaint) {
            // Glossy marine yellow/accent enamel with clearcoat highlight
            float pTight = pow(max(specBase, 0.0001), 76.0) * step(0.0002, specBase) * 1.05 * shadow * sunSurvival;
            float pBroad = pow(max(specBase, 0.0001), 18.0) * step(0.0002, specBase) * 0.36 * shadow * sunSurvival;
            // Subtle warm hull readability even in deep abyssal trenches
            vec3 abyssFloorAmb = mix(vec3(0.0), vec3(0.05, 0.06, 0.08), abyssDark);
            lit = baseCol * (ambient * 0.78 + abyssFloorAmb + sunColor * diff * 1.04)
                + sunColor * (pTight + pBroad + caust * 0.62)
                + envRefl * (clearFres * 0.55);
        } else {
            // Dark brushed steel skids, ballast frame, hatch & propeller
            float mSpec = pow(max(specBase, 0.0001), 46.0) * step(0.0002, specBase) * 0.82 * shadow * sunSurvival;
            lit = baseCol * (ambient * 0.70 + sunColor * diff * 0.95)
                + mix(vec3(0.62, 0.72, 0.80), sunColor, 0.5) * mSpec
                + envRefl * (clearFres * 0.45);
        }
    } else if (isCrab) {
        // Coastal crab chitin: glossy wet shell near waves, satin carapace higher on warm rocks
        float chitinTight = pow(max(specBase, 0.0001), 54.0) * step(0.0002, specBase) * 0.58 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.78 + sunColor * diff * 1.02)
            + sunColor * (chitinTight + rim * 0.75 + caust * 0.52);
    } else {
        lit = baseCol * (ambient * 0.78 + sunColor * diff * 0.98) + sunColor * (spec + rim + caust * 0.55);
    }
)"

#define DEEPDIVE_FAUNA_FRAG_PART3 R"(
    // Glistening HDR daylight shading for surfacing whale, breaching fish/manta, floating bathyscaphe & shore crabs
    if (aboveWaterMask > 0.005) {
        float hemi = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
        vec3 hdrSun  = vec3(2.80, 2.50, 2.02);
        vec3 skyFill = mix(vec3(0.08, 0.28, 0.44), vec3(0.30, 0.56, 0.92), hemi);
        float dayDiff = clamp((dot(N, L) + 0.18) / 1.18, 0.0, 1.0) * mix(0.14, 1.0, shadow);

        float wetAmt = isCrab ? (1.0 - smoothstep(0.20, 2.10, max(vWorldPos.y - waveSurfY, 0.0))) : 1.0;
        float glintPow = isCrab ? mix(42.0, 96.0, wetAmt) : 110.0;
        float glintStr = isCrab ? mix(0.45, 1.45, wetAmt) : (isBathyscaphe ? 1.85 : 2.65);
        float wetGlint = pow(max(specBase, 0.0001), glintPow) * step(0.0002, specBase) * glintStr * shadow;
        float wetBroad = pow(max(specBase, 0.0001), 22.0) * step(0.0002, specBase) * mix(0.16, 0.38, wetAmt) * shadow;
        float wetFresnel = pow(rimBase, 3.6) * mix(0.18, 0.58, wetAmt);

        vec3 dayLit = baseCol * (skyFill * 0.64 + hdrSun * dayDiff * 0.92)
                    + hdrSun * (wetGlint + wetBroad)
                    + mix(vec3(0.42, 0.72, 0.96), vec3(0.84, 0.94, 1.06), hemi) * wetFresnel;
        lit = mix(lit, dayLit, aboveWaterMask);
    }

    // Bathyscaphe spotlight illuminating nearby fish, mantas, whales, anglers & shoreline crabs
    if (!isBathyscaphe && underwaterMask > 0.01) {
        lit += evalFaunaHeadlight(vWorldPos, N, V, baseCol, 36.0, 0.55) * underwaterMask;
    }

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
            float spL = pow(max(clamp(dot(N, hL), 0.0, 1.0), 0.0001), 24.0) * 0.55;
            lit += (baseCol * ndl + vec3(spL)) * lureCol * (atten * 3.2) * underwaterMask;
        }
    }

    float belowSurf = waveSurfY - vWorldPos.y;
    if (!isCrab && belowSurf > -0.40 && belowSurf < 2.2) {
        vec3 fBlend = max(abs(N), vec3(0.0001));
        fBlend = fBlend * fBlend;
        fBlend /= (fBlend.x + fBlend.y + fBlend.z);

        float band = (1.0 - smoothstep(0.0, 2.1, max(belowSurf, 0.0))) * smoothstep(-0.40, 0.08, belowSurf);
        vec4 b1 = sampleTriplanar(uRockTex, vWorldPos * 0.48 + vec3(0.0, -uTime * 0.18, 0.0), fBlend);
        vec4 b2 = sampleTriplanar(uRockTex, vWorldPos * 1.35 + vec3(0.0, -uTime * 0.34, 0.0), fBlend);

        float foamRibbon   = (1.0 - smoothstep(0.0, 0.55, abs(belowSurf))) * (0.48 + 0.52 * b1.a);
        float bubbleVeil   = smoothstep(0.42, 0.82, b1.a * 0.55 + b2.a * 0.45) * band;
        float microBubbles = smoothstep(0.76, 0.91, b2.a) * band * 1.15;
        float surfFoam     = clamp(foamRibbon * 0.90 + bubbleVeil * 0.72 + microBubbles, 0.0, 1.0);

        vec3 uwFoamCol  = mix(uWaterColorShallow * 1.30, vec3(0.95, 1.02, 1.05), 0.72)
                        * mix(vec3(1.0), uSunColor, 0.55);
        vec3 dayFoamCol = mix(vec3(0.44, 0.62, 0.82), vec3(1.55, 1.60, 1.66), 0.35 + 0.65 * clamp(dot(N, L), 0.0, 1.0));
        vec3 surfFoamCol = mix(uwFoamCol, dayFoamCol, float(uCamAboveWater));
        lit = mix(lit, surfFoamCol, surfFoam * 0.80);
    }

    if (effectiveEmissive > 0.001) {
        if (isBathyscaphe) {
            lit += vec3(2.45, 2.20, 1.65) * effectiveEmissive;
        } else {
            float pulse = 0.82 + 0.18 * sin(uTime * 3.4 + vWorldPos.x * 0.2);
            lit += vColor * effectiveEmissive * pulse * 1.65;
        }
    }

    vec3 outCol;
    if (uCamAboveWater == 1) {
        outCol = applyAboveWaterMist(lit, vWorldPos, -V, dist, L);
        FragColor = vec4(clamp(outCol, 0.0, 32.0), 1.0);
    } else {
        float fogDensity = mix(0.0155 * uFogScale, 0.0220, abyssDark);
        float emScale = mix(1.0, 0.38, effectiveEmissive);
        vec3 transmittance = exp(-dist * emScale * fogDensity * vec3(1.85, 1.06, 0.86));

        float camHeightFactor = clamp((uCamPos.y + 34.0) / 62.0, 0.06, 1.0);
        float fogHeightFactor = mix(camHeightFactor, depthAtten, 0.35);
        vec3 fogColor = computeUnderwaterFogColor(-V, L, fogHeightFactor, abyssDark);

        outCol = lit * transmittance + fogColor * (1.0 - transmittance);
        FragColor = vec4(clamp(outCol, 0.0, 8.0), 1.0);
    }
}
)"

inline const char* FaunaFrag =
    "#version 330 core\n"
    DEEPDIVE_FAUNA_FRAG_PART1
        DEEPDIVE_FAUNA_FRAG_PART2
            DEEPDIVE_FAUNA_FRAG_PART3;

inline const char* FaunaFrag400 =
    "#version 400 core\n"
    DEEPDIVE_FAUNA_FRAG_PART1
        DEEPDIVE_FAUNA_FRAG_PART2
            DEEPDIVE_FAUNA_FRAG_PART3;

#undef DEEPDIVE_FAUNA_FRAG_PART1
#undef DEEPDIVE_FAUNA_FRAG_PART2
#undef DEEPDIVE_FAUNA_FRAG_PART3

// ============================================================================
// FAUNA HARDWARE TESSELLATION (OpenGL 4.0 Core — Local Phong + Smooth Motion)
// ============================================================================

inline const char* FaunaTessVert = R"(#version 400 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec4 aInstPosScale;
layout(location = 4) in vec4 aInstRotPhase;  // x: yaw, y: phase, z: type, w: bank
layout(location = 5) in vec4 aInstPitchTint; // x: pitch, yzw: colorTint

out vec3 vLocalPos_TCS;
out vec3 vLocalNorm_TCS;
out vec3 vRawColor_TCS;
out vec4 vInstPosScale_TCS;
out vec4 vInstRotPhase_TCS;
out vec4 vInstPitchTint_TCS;

void main() {
    vLocalPos_TCS      = aPos;
    vLocalNorm_TCS     = aNormal;
    vRawColor_TCS      = aColor;
    vInstPosScale_TCS  = aInstPosScale;
    vInstRotPhase_TCS  = aInstRotPhase;
    vInstPitchTint_TCS = aInstPitchTint;
}
)";

inline const char* FaunaTessControl = R"(#version 400 core
layout(vertices = 3) out;

in vec3 vLocalPos_TCS[];
in vec3 vLocalNorm_TCS[];
in vec3 vRawColor_TCS[];
in vec4 vInstPosScale_TCS[];
in vec4 vInstRotPhase_TCS[];
in vec4 vInstPitchTint_TCS[];

out vec3 vLocalPos_TES[];
out vec3 vLocalNorm_TES[];
out vec3 vRawColor_TES[];

patch out vec4 pInstPosScale;
patch out vec4 pInstRotPhase;
patch out vec4 pInstPitchTint;
patch out mat3 pRot;

uniform vec3 uCamPos;
uniform float uMaxTessLevel;

float calcEdgeTess(vec3 wA, vec3 wB, float nearD, float farD, float capL) {
    vec3 mid = 0.5 * (wA + wB);
    float dist = length(uCamPos - mid);
    float t = 1.0 - smoothstep(nearD, farD, dist);
    float maxL = min(uMaxTessLevel, capL);
    return mix(1.0, maxL, t * t);
}

void main() {
    vLocalPos_TES[gl_InvocationID]  = vLocalPos_TCS[gl_InvocationID];
    vLocalNorm_TES[gl_InvocationID] = vLocalNorm_TCS[gl_InvocationID];
    vRawColor_TES[gl_InvocationID]  = vRawColor_TCS[gl_InvocationID];

    if (gl_InvocationID == 0) {
        vec4 instPosScale  = vInstPosScale_TCS[0];
        vec4 instRotPhase  = vInstRotPhase_TCS[0];
        vec4 instPitchTint = vInstPitchTint_TCS[0];

        float yaw   = instRotPhase.x;
        float pitch = instPitchTint.x;
        float bank  = instRotPhase.w;

        float cy = cos(yaw),   sy = sin(yaw);
        float cp = cos(pitch), sp = sin(pitch);
        float cb = cos(bank),  sb = sin(bank);

        mat3 rotY = mat3(cy, 0.0, -sy,  0.0, 1.0, 0.0,  sy, 0.0, cy);
        mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,  0.0, sp, cp);
        mat3 rotZ = mat3(cb, sb, 0.0,   -sb, cb, 0.0,   0.0, 0.0, 1.0);
        mat3 rot  = rotY * rotX * rotZ;

        pInstPosScale  = instPosScale;
        pInstRotPhase  = instRotPhase;
        pInstPitchTint = instPitchTint;
        pRot           = rot;

        if (instRotPhase.z > 4.5) {
            // Keep bathyscaphe hard surfaces & articulated crab legs crisp without Phong inflation
            gl_TessLevelOuter[0] = 1.0;
            gl_TessLevelOuter[1] = 1.0;
            gl_TessLevelOuter[2] = 1.0;
            gl_TessLevelInner[0] = 1.0;
            return;
        }

        float nearD, farD, capL;
        if (instRotPhase.z < 0.5) {
            nearD = 4.0;  farD = 22.0;  capL = 3.0; // Reef fish (close-up only)
        } else if (instRotPhase.z < 1.5) {
            nearD = 10.0; farD = 75.0;  capL = 4.0; // Manta ray
        } else if (instRotPhase.z < 2.5) {
            nearD = 22.0; farD = 150.0; capL = 4.0; // Humpback whale
        } else if (instRotPhase.z < 3.5) {
            nearD = 10.0; farD = 65.0;  capL = 4.0; // Anglerfish
        } else {
            nearD = 12.0; farD = 85.0;  capL = 3.0; // Seagull
        }

        vec3 w0 = rot * (vLocalPos_TCS[0] * instPosScale.w) + instPosScale.xyz;
        vec3 w1 = rot * (vLocalPos_TCS[1] * instPosScale.w) + instPosScale.xyz;
        vec3 w2 = rot * (vLocalPos_TCS[2] * instPosScale.w) + instPosScale.xyz;

        float e0 = calcEdgeTess(w1, w2, nearD, farD, capL);
        float e1 = calcEdgeTess(w2, w0, nearD, farD, capL);
        float e2 = calcEdgeTess(w0, w1, nearD, farD, capL);

        gl_TessLevelOuter[0] = e0;
        gl_TessLevelOuter[1] = e1;
        gl_TessLevelOuter[2] = e2;
        gl_TessLevelInner[0] = max(1.0, (e0 + e1 + e2) * 0.3333333);
    }
}
)";

inline const char* FaunaTessEval = R"(#version 400 core
layout(triangles, fractional_even_spacing, ccw) in;

in vec3 vLocalPos_TES[];
in vec3 vLocalNorm_TES[];
in vec3 vRawColor_TES[];

patch in vec4 pInstPosScale;
patch in vec4 pInstRotPhase;
patch in vec4 pInstPitchTint;
patch in mat3 pRot;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMatrix;
uniform vec3 uCamPos;
uniform float uTime;

out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vColor;
out vec4 vLightSpacePos;
out float vEmissive;
out float vFaunaType;

vec3 safeNorm(vec3 v) {
    float l = length(v);
    return (l > 0.0001) ? (v / l) : vec3(0.0, 1.0, 0.0);
}

void main() {
    vec3 b = gl_TessCoord;

    vec3 p0 = vLocalPos_TES[0], p1 = vLocalPos_TES[1], p2 = vLocalPos_TES[2];
    vec3 n0 = safeNorm(vLocalNorm_TES[0]);
    vec3 n1 = safeNorm(vLocalNorm_TES[1]);
    vec3 n2 = safeNorm(vLocalNorm_TES[2]);

    vec3 pLin   = b.x * p0 + b.y * p1 + b.z * p2;
    vec3 localN = safeNorm(b.x * n0 + b.y * n1 + b.z * n2);
    vec3 rawCol = b.x * vRawColor_TES[0] + b.y * vRawColor_TES[1] + b.z * vRawColor_TES[2];

    vec3 localPos = pLin;
    if (pInstRotPhase.z < 4.5) {
        // Crack-free per-edge Phong smoothing in local model space before swimming/flying animation
        vec3 approxWorld = pRot * (pLin * pInstPosScale.w) + pInstPosScale.xyz;
        float dist = length(uCamPos - approxWorld);
        float farFade = (pInstRotPhase.z < 0.5) ? 20.0
                      : (pInstRotPhase.z < 1.5) ? 70.0
                      : (pInstRotPhase.z < 2.5) ? 140.0
                      : (pInstRotPhase.z < 3.5) ? 60.0 : 80.0;
        float fade = 1.0 - smoothstep(farFade * 0.25, farFade, dist);

        if (fade > 0.001) {
            vec3 e01 = -dot(p1 - p0, n0) * n0 - dot(p0 - p1, n1) * n1;
            vec3 e12 = -dot(p2 - p1, n1) * n1 - dot(p1 - p2, n2) * n2;
            vec3 e20 = -dot(p0 - p2, n2) * n2 - dot(p2 - p0, n0) * n0;
            float g01 = smoothstep(0.32, 0.78, dot(n0, n1));
            float g12 = smoothstep(0.32, 0.78, dot(n1, n2));
            float g20 = smoothstep(0.32, 0.78, dot(n2, n0));
            vec3 phongDelta = b.x * b.y * g01 * e01
                            + b.y * b.z * g12 * e12
                            + b.z * b.x * g20 * e20;
            localPos = pLin + phongDelta * (0.48 * fade);
        }
    }

    // Swimming / wing-flapping / lure / soaring / propeller / crab-gait animation
    if (pInstRotPhase.z < 0.5) {
        float phase = pInstRotPhase.y + uTime * 9.5;
        float pecW = smoothstep(0.165, 0.36, abs(localPos.x));
        float finBeat = phase * 0.85 + 1.1;
        localPos.z += sin(finBeat) * 0.055 * pecW;
        localPos.y += cos(finBeat) * 0.032 * pecW;
        float tailWeight = smoothstep(0.35, -0.75, localPos.z);
        float wave = sin(phase - localPos.z * 3.8) * 0.14 * tailWeight;
        float dWaveDz = -3.8 * cos(phase - localPos.z * 3.8) * 0.14 * tailWeight;
        localPos.x += wave;
        localN = safeNorm(vec3(localN.x - dWaveDz * localN.z, localN.y, localN.z));
    } else if (pInstRotPhase.z < 1.5) {
        float phase = pInstRotPhase.y + uTime * 2.4;
        float wingDist = abs(localPos.x);
        float wf = clamp(wingDist / 2.05, 0.0, 1.25);
        float wingFactor = wf * sqrt(wf);
        float waveArg = phase - wingDist * 1.05 - localPos.z * 0.35;
        float sW = sin(waveArg);
        float cW = cos(waveArg);
        float flap = sW * 0.44 * wingFactor;

        float dWfDx = (wingDist > 0.001 && wf < 1.25) ? (sign(localPos.x) / 2.05) : 0.0;
        float dFactorDx = 1.5 * sqrt(max(wf, 0.0001)) * dWfDx;
        float dFlapDx = 0.44 * (-1.05 * sign(localPos.x) * cW * wingFactor + sW * dFactorDx);
        float dFlapDz = 0.44 * (-0.35 * cW * wingFactor);

        float tailW = smoothstep(-0.95, -3.0, localPos.z);
        float tailArg = phase - 1.4 - localPos.z * 1.15;
        float tailWave = sin(tailArg) * 0.20 * (tailW * tailW);
        float dTailDz = -1.15 * cos(tailArg) * 0.20 * (tailW * tailW);

        localPos.y += flap + tailWave;
        localN = safeNorm(vec3(localN.x - dFlapDx * localN.y,
                               localN.y,
                               localN.z - (dFlapDz + dTailDz) * localN.y));
    } else if (pInstRotPhase.z < 2.5) {
        float phase = pInstRotPhase.y + uTime * 1.35;
        float tailWeight = smoothstep(1.2, -6.4, localPos.z);
        float w2 = tailWeight * tailWeight;
        float waveArg = phase - localPos.z * 0.50;
        float spineWave = sin(waveArg) * 0.58 * w2;
        float dWaveDz = -0.50 * cos(waveArg) * 0.58 * w2;

        float flipperWeight = clamp((abs(localPos.x) - 1.30) / 2.8, 0.0, 1.0)
                            * smoothstep(-1.4, 0.2, localPos.z);
        float finSway = sin(phase - abs(localPos.x) * 0.55) * 0.16 * flipperWeight;

        localPos.y += spineWave + finSway;
        localN = safeNorm(vec3(localN.x, localN.y, localN.z - dWaveDz * localN.y));
    } else if (pInstRotPhase.z < 3.5) {
        float phase = pInstRotPhase.y + uTime * 3.2;
        float tailW = smoothstep(-0.1, -1.6, localPos.z);
        localPos.x += sin(phase - localPos.z * 2.2) * 0.16 * tailW;

        float finW = smoothstep(0.65, 1.25, abs(localPos.x));
        localPos.y += sin(uTime * 4.2 + pInstRotPhase.y) * 0.08 * finW;

        float lureW = smoothstep(0.45, 1.35, localPos.z) * smoothstep(0.15, 0.85, localPos.y);
        localPos.x += sin(uTime * 2.1 + pInstRotPhase.y) * 0.09 * lureW;
        localPos.y += cos(uTime * 1.7 + pInstRotPhase.y) * 0.07 * lureW;
    } else if (pInstRotPhase.z < 4.5) {
        float cycle = fract(uTime * 0.14 + pInstRotPhase.y * 0.13);
        float flapEnv = smoothstep(0.0, 0.08, cycle) * (1.0 - smoothstep(0.28, 0.40, cycle));
        float beatPhase = uTime * 7.2 + pInstRotPhase.y * 3.1;

        float absX = abs(localPos.x);
        float wingSign = sign(localPos.x);
        float wingDist = max(absX - 0.14, 0.0);
        float w = clamp(wingDist / 1.48, 0.0, 1.0);
        float wingActive = step(0.001, wingDist);
        float wPow = pow(max(w, 0.0001), 1.25) * wingActive;

        float beatArg = beatPhase - w * 1.15;
        float sB = sin(beatArg);
        float cB = cos(beatArg);
        float flapY   = sB * 0.58 * wPow * flapEnv;
        float bodyBob = -sin(beatPhase) * 0.055 * flapEnv * (1.0 - w);
        float glideY  = sin(uTime * 0.95 + pInstRotPhase.y) * 0.045 * w * (1.0 - flapEnv);

        float dWdx = (absX > 0.14 && w < 1.0) ? (wingSign / 1.48) : 0.0;
        float dWPowDx = 1.25 * pow(max(w, 0.0001), 0.25) * dWdx * wingActive;
        float dFlapDx = 0.58 * flapEnv * (sB * dWPowDx - 1.15 * cB * wPow * dWdx);

        localPos.y += flapY + bodyBob + glideY;
        localPos.x *= (1.0 - 0.08 * abs(sin(beatPhase - w * 0.8)) * w * flapEnv);
        localN = safeNorm(vec3(localN.x - dFlapDx * localN.y, localN.y, localN.z));
    } else if (pInstRotPhase.z < 5.5) {
        if (localPos.z < -1.52 && length(localPos.xy) < 0.35) {
            float ang = pInstRotPhase.y;
            float cs = cos(ang), sn = sin(ang);
            localPos.xy = vec2(cs * localPos.x - sn * localPos.y,
                               sn * localPos.x + cs * localPos.y);
            localN.xy   = vec2(cs * localN.x - sn * localN.y,
                               sn * localN.x + cs * localN.y);
        }
    } else {
        float walkAmp = clamp((pInstRotPhase.z - 6.0) / 0.45, 0.0, 1.0);
        float isLeg = smoothstep(0.30, 0.24, localPos.z) * smoothstep(0.42, 0.58, abs(localPos.x));
        if (walkAmp > 0.001 && isLeg > 0.001) {
            float legPhase = pInstRotPhase.y + localPos.z * 21.0 + (localPos.x >= 0.0 ? 0.0 : 3.1415926);
            localPos.y += max(0.0, sin(legPhase)) * 0.14 * isLeg * walkAmp;
            localPos.x += cos(legPhase) * 0.095 * isLeg * walkAmp;
            localPos.z += cos(legPhase) * 0.035 * isLeg * walkAmp;
        }
        float isClaw = smoothstep(0.28, 0.44, localPos.z);
        if (isClaw > 0.001) {
            float idleBob = sin(uTime * 2.5 + pInstPosScale.x * 1.3 + pInstPosScale.z * 0.9) * 0.022;
            localPos.y += idleBob * isClaw;
        }
    }

    vec3 worldPos  = pRot * (localPos * pInstPosScale.w) + pInstPosScale.xyz;
    vWorldPos      = worldPos;
    vNormal        = safeNorm(pRot * localN);
    float maxC     = max(rawCol.r, max(rawCol.g, rawCol.b));
    vEmissive      = smoothstep(1.20, 1.65, maxC);
    vColor         = rawCol * pInstPitchTint.yzw;
    vLightSpacePos = uLightSpaceMatrix * vec4(worldPos, 1.0);
    vFaunaType     = pInstRotPhase.z;
    gl_Position    = uViewProj * vec4(worldPos, 1.0);
}
)";

} // namespace Shaders
