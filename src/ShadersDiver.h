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

    gl_Position = uViewProj * worldPos;
}
)";

inline const char* DiverFrag = R"(#version 330 core
in vec3  vWorldPos;
in vec3  vNormal;
in vec3  vColor;
in float vMatId;
in vec4  vLightSpacePos;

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

void main() {
    vec3 N = (length(vNormal) > 0.0001) ? normalize(vNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) N = -N;

    vec3 viewVec = uCamPos - vWorldPos;
    float dist = length(viewVec);
    vec3 V = (dist > 0.0001) ? (viewVec / dist) : vec3(0.0, 0.0, 1.0);
    vec3 L = normalize(uSunDir);

    bool isAccent = (vMatId > 0.5 && vMatId < 1.5);
    bool isGlass  = (vMatId > 1.5 && vMatId < 2.5);
    bool isMetal  = (vMatId > 2.5 && vMatId < 3.5);
    bool isRubber = (vMatId > 3.5 && vMatId < 4.5);
    bool isSkin   = (vMatId > 4.5);

    vec3 blend = max(abs(N), vec3(0.0001));
    blend = blend * blend;
    blend /= (blend.x + blend.y + blend.z);

    // Subtle neoprene / rubber micro-grain so the wetsuit looks tactile up close
    float microGrain = 0.5;
    if (!isGlass && !isMetal) {
        vec4 gSample = sampleTriplanar(uRockTex, vWorldPos * 4.5, blend);
        microGrain = gSample.a;
        vec3 microPerturb = (gSample.rgb * 2.0 - 1.0) * (isSkin ? 0.03 : 0.07);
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
    vec3 ambient = mix(uWaterColorDeep, uWaterColorShallow * 1.08, depthAtten * 0.65 + hemi * 0.35) * ambSurvival;
    vec3 abyssFloorAmb = mix(vec3(0.0), vec3(0.045, 0.060, 0.078), abyssDark);
    vec3 sunColor = uSunColor;
    vec3 envRefl = mix(uWaterColorDeep * 0.85, uWaterColorShallow * 1.35 + sunColor * 0.35, hemi) * ambSurvival;

    float vib = isAccent ? max(uVibrance, 1.24) : mix(1.0, uVibrance, 0.45);
    vec3 baseCol = applyVibrance(clamp(vColor, 0.0, 1.0), vib);
    if (!isGlass && !isMetal) {
        baseCol *= (0.93 + microGrain * 0.14);
    }

    float diff = clamp((dot(N, L) + 0.40) / 1.40, 0.0, 1.0) * shadow * sunSurvival;
    float fresnel = pow(rimBase, 3.6);

    vec3 lit;
    if (isGlass) {
        float gSpec  = pow(max(specBase, 0.0001), 128.0) * step(0.0002, specBase) * 1.95 * shadow * sunSurvival;
        float gBroad = pow(max(specBase, 0.0001), 24.0)  * step(0.0002, specBase) * 0.36 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.45 + sunColor * diff * 0.45)
            + mix(envRefl, vec3(0.72, 0.92, 1.0), 0.38) * (0.30 + 0.88 * pow(rimBase, 3.0))
            + sunColor * (gSpec + gBroad + caust * 0.45);
    } else if (isMetal) {
        float mTight = pow(max(specBase, 0.0001), 64.0) * step(0.0002, specBase) * 1.35 * shadow * sunSurvival;
        float mBroad = pow(max(specBase, 0.0001), 18.0) * step(0.0002, specBase) * 0.42 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.56 + abyssFloorAmb + sunColor * diff * 0.92)
            + mix(baseCol, sunColor, 0.55) * (mTight + mBroad)
            + envRefl * (0.30 + 0.60 * fresnel)
            + sunColor * caust * 0.65;
    } else if (isAccent) {
        float aSpec = pow(max(specBase, 0.0001), 28.0) * step(0.0002, specBase) * 0.44 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.82 + abyssFloorAmb * 1.2 + sunColor * diff * 1.08)
            + sunColor * (aSpec + caust * 0.68)
            + uWaterColorShallow * (fresnel * 0.40 * ambSurvival);
    } else if (isRubber) {
        float rSpec = pow(max(specBase, 0.0001), 22.0) * step(0.0002, specBase) * 0.34 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.76 + abyssFloorAmb + sunColor * diff * 0.96)
            + sunColor * (rSpec + caust * 0.50)
            + uWaterColorShallow * (fresnel * 0.28 * ambSurvival);
    } else if (isSkin) {
        float skinDiff = clamp((dot(N, L) + 0.52) / 1.52, 0.0, 1.0) * shadow * sunSurvival;
        float sSpec = pow(max(specBase, 0.0001), 24.0) * step(0.0002, specBase) * 0.28 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.80 + abyssFloorAmb + sunColor * skinDiff * 1.02)
            + sunColor * (sSpec + caust * 0.52)
            + uWaterColorShallow * (fresnel * 0.32 * ambSurvival);
    } else {
        // Matte wet neoprene base
        float nSpec = pow(max(specBase, 0.0001), 16.0) * step(0.0002, specBase) * 0.28 * shadow * sunSurvival;
        lit = baseCol * (ambient * 0.80 + abyssFloorAmb + sunColor * diff * 1.02)
            + sunColor * (nSpec + caust * 0.56)
            + uWaterColorShallow * (fresnel * 0.36 * ambSurvival);
    }

    // Wet glistening HDR daylight shading when surfacing on the ocean waves
    if (aboveWaterMask > 0.005) {
        vec3 hdrSun  = vec3(2.80, 2.50, 2.02);
        vec3 skyFill = mix(vec3(0.08, 0.28, 0.44), vec3(0.30, 0.56, 0.92), hemi);
        float dayDiff = clamp((dot(N, L) + 0.22) / 1.22, 0.0, 1.0) * mix(0.16, 1.0, shadow);

        float wetPow = isGlass ? 128.0 : (isMetal ? 72.0 : 54.0);
        float wetStr = isGlass ? 2.40  : (isMetal ? 1.80 : 0.95);
        float wetGlint = pow(max(specBase, 0.0001), wetPow) * step(0.0002, specBase) * wetStr * shadow;
        float wetFres  = pow(rimBase, 3.4) * (isGlass ? 0.82 : 0.42);

        vec3 dayLit = baseCol * (skyFill * 0.66 + hdrSun * dayDiff * 0.92)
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
            float spL = pow(max(clamp(dot(N, hL), 0.0, 1.0), 0.0001), 24.0) * (isMetal ? 0.85 : 0.45);
            lit += (baseCol * ndl + vec3(spL)) * lureCol * (atten * 3.2) * underwaterMask;
        }
    }

    // Waterline foam ribbon when swimming at the surface
    float belowSurf = waveSurfY - vWorldPos.y;
    if (belowSurf > -0.35 && belowSurf < 1.8) {
        float band = (1.0 - smoothstep(0.0, 1.7, max(belowSurf, 0.0))) * smoothstep(-0.35, 0.06, belowSurf);
        vec4 b1 = sampleTriplanar(uRockTex, vWorldPos * 0.55 + vec3(0.0, -uTime * 0.18, 0.0), blend);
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
)";

} // namespace Shaders
