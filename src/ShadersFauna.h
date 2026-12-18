#pragma once

namespace Shaders {

// ============================================================================
// FAUNA SHADOW MAP PASS SHADER (OpenGL 3.3 Core)
// ============================================================================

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

// ============================================================================
// MULTIPLAYER FAUNA / BATHYSCAPHE AURA SHELL VERTEX SHADER
// Paired with Shaders::AuraShellFrag (single-partner draw via uniforms)
// ============================================================================

inline const char* FaunaAuraVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;

uniform mat4  uViewProj;
uniform vec3  uCamPos;
uniform float uTime;
uniform float uAuraExpand;
uniform vec4  uInstPosScale;  // xyz: pos, w: scale
uniform vec4  uInstRotPhase;  // x: yaw, y: phase, z: type, w: bank
uniform vec4  uInstPitchTint; // x: pitch

out vec3 vWorldPos;
out vec3 vNormal;

void main() {
    vec3 localPos = aPos;
    vec3 localN   = aNormal;

    if (uInstRotPhase.z < 0.5) {
        // Reef fish avatar
        float phase = uInstRotPhase.y + uTime * 9.5;
        float pecW = smoothstep(0.165, 0.36, abs(localPos.x));
        float finBeat = phase * 0.85 + 1.1;
        localPos.z += sin(finBeat) * 0.055 * pecW;
        localPos.y += cos(finBeat) * 0.032 * pecW;
        float tailWeight = smoothstep(0.35, -0.75, localPos.z);
        float wave = sin(phase - localPos.z * 3.8) * 0.14 * tailWeight;
        float dWaveDz = -3.8 * cos(phase - localPos.z * 3.8) * 0.14 * tailWeight;
        localPos.x += wave;
        localN = normalize(vec3(localN.x - dWaveDz * localN.z, localN.y, localN.z));
    } else if (uInstRotPhase.z < 1.5) {
        // Manta ray avatar
        float phase = uInstRotPhase.y + uTime * 2.4;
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
    } else if (uInstRotPhase.z > 4.5 && uInstRotPhase.z < 5.5) {
        // Bathyscaphe avatar with spinning stern propeller
        if (localPos.z < -1.52 && length(localPos.xy) < 0.35) {
            float ang = uInstRotPhase.y;
            float cs = cos(ang), sn = sin(ang);
            localPos.xy = vec2(cs * localPos.x - sn * localPos.y,
                               sn * localPos.x + cs * localPos.y);
            localN.xy   = vec2(cs * localN.x - sn * localN.y,
                               sn * localN.x + cs * localN.y);
        }
    }

    localPos *= uInstPosScale.w;

    float yaw   = uInstRotPhase.x;
    float pitch = uInstPitchTint.x;
    float bank  = uInstRotPhase.w;

    float cy = cos(yaw),   sy = sin(yaw);
    float cp = cos(pitch), sp = sin(pitch);
    float cb = cos(bank),  sb = sin(bank);

    mat3 rotY = mat3(cy, 0.0, -sy,  0.0, 1.0, 0.0,  sy, 0.0, cy);
    mat3 rotX = mat3(1.0, 0.0, 0.0,  0.0, cp, -sp,  0.0, sp, cp);
    mat3 rotZ = mat3(cb, sb, 0.0,   -sb, cb, 0.0,   0.0, 0.0, 1.0);
    mat3 rot  = rotY * rotX * rotZ;

    vec3 worldPos = rot * localPos + uInstPosScale.xyz;
    vec3 N = normalize(rot * localN);

    float dist = length(uCamPos - worldPos);
    float expand = uAuraExpand * uInstPosScale.w + clamp(dist * 0.0024, 0.0, 0.28);
    worldPos += N * expand;

    vWorldPos = worldPos;
    vNormal   = N;
    gl_Position = uViewProj * vec4(worldPos, 1.0);
}
)";

} // namespace Shaders
