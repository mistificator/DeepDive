#include "HumanMeshGenerator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {
constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

inline float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float smoothstepf(float edge0, float edge1, float x) {
    const float diff = edge1 - edge0;
    if (std::abs(diff) < 1e-6f) {
        return (x >= edge1) ? 1.0f : 0.0f;
    }
    const float t = clampf((x - edge0) / diff, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline QVector3D mixVec(const QVector3D& a, const QVector3D& b, float t) {
    return a + (b - a) * clampf(t, 0.0f, 1.0f);
}

// C1-continuous raised-cosine bell (zero slope at both crest and perimeter — no shelf/ridge)
inline float smoothBell(float distSq) {
    if (distSq >= 1.0f) return 0.0f;
    const float d = std::sqrt(std::max(0.0f, distSq));
    return 0.5f * (1.0f + std::cos(kPi * d));
}

struct Knot {
    float x;
    float y;
};

template <size_t N>
float evalCurve(const std::array<Knot, N>& knots, float x) {
    if (x <= knots.front().x) return knots.front().y;
    if (x >= knots.back().x)  return knots.back().y;
    for (size_t i = 0; i + 1 < N; ++i) {
        if (x <= knots[i + 1].x) {
            const float u = (x - knots[i].x) / std::max(1e-5f, knots[i + 1].x - knots[i].x);
            const float s = u * u * (3.0f - 2.0f * u);
            return lerpf(knots[i].y, knots[i + 1].y, s);
        }
    }
    return knots.back().y;
}

inline QVector3D baseSkinColor(DiverGender gender) {
    return (gender == DiverGender::Female)
    ? QVector3D(0.84f, 0.67f, 0.57f)
    : QVector3D(0.79f, 0.62f, 0.51f);
}

// Smooth symmetric 3-bone blend at pelvis/gusset transitioning cleanly to single-leg skinning below ySplit
// ownSide: +1 = Left leg tube, -1 = Right leg tube, 0 = torso / crotch gusset
inline void assignPelvisLegsWeights(DiverVertex& v, float x, float y, float ySplit, int ownSide) {
    const float yRamp      = smoothstepf(-0.02f, -0.24f, y);
    const float crossBlend = (ownSide == 0) ? 1.0f : smoothstepf(ySplit - 0.045f, ySplit - 0.005f, y);
    const float midDamp    = lerpf(1.0f, lerpf(0.38f, 1.0f, smoothstepf(0.0f, 0.042f, std::abs(x))), crossBlend);
    const float wTotal     = clampf(yRamp * midDamp, 0.0f, 1.0f);

    float shareL = (ownSide > 0) ? 1.0f : ((ownSide < 0) ? 0.0f : (x >= 0.0f ? 1.0f : 0.0f));
    if (crossBlend > 1e-4f) {
        const float symShareL = 0.5f * (1.0f + clampf(x / 0.030f, -1.0f, 1.0f));
        shareL = lerpf(shareL, symShareL, crossBlend);
    }

    const float wL = wTotal * shareL;
    const float wR = wTotal * (1.0f - shareL);
    const float wP = std::max(0.0f, 1.0f - wTotal);

    v.boneIds[0] = BONE_PELVIS;  v.boneWeights[0] = wP;
    v.boneIds[1] = BONE_THIGH_L; v.boneWeights[1] = wL;
    v.boneIds[2] = BONE_THIGH_R; v.boneWeights[2] = wR;
    v.boneIds[3] = 0;            v.boneWeights[3] = 0.0f;
}

// ============================================================================
// PINCH-FREE QUAD-TOPOLOGY TORSO + PELVIS + TAUT CROTCH GUSSET + ATHLETIC LEGS
// ============================================================================

void buildUnifiedBodyAndLegs(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                             const DiverProportions& p, const DiverSkeleton& sk,
                             HumanBodyStyle style) {
    using namespace HumanMeshUtil;

    const bool isFemale  = (p.gender == DiverGender::Female);
    const bool isWetsuit = (style == HumanBodyStyle::WetsuitDraped);
    const float s        = p.heightScale;
    const float ySplit   = isWetsuit
                             ? (isFemale ? -0.136f : -0.120f)
                             : (isFemale ? -0.130f : -0.116f);

    const QVector3D bodyCol = isWetsuit ? p.accentColor : baseSkinColor(p.gender);
    const float     bodyMat = isWetsuit ? DIVER_MAT_NEOPRENE : DIVER_MAT_SKIN;

    constexpr int TORSO_RINGS = 56;
    constexpr int TORSO_SEGS  = 64;
    constexpr int LEG_RINGS   = 30;
    constexpr int LEG_SEGS    = 36;
    constexpr int ARCH_COLS   = 4;

    // 11-knot athletic leg cross-sections aligned exactly to knee bone (tLeg ≈ 0.44..0.45) and calf peak (0.65..0.66)
    static constexpr std::array<Knot, 11> kFemaleLegRxOut = {{
        {0.00f, 0.106f}, {0.08f, 0.104f}, {0.18f, 0.095f}, {0.30f, 0.079f}, {0.40f, 0.064f},
        {0.45f, 0.059f}, {0.54f, 0.056f}, {0.65f, 0.062f}, {0.79f, 0.046f}, {0.92f, 0.036f}, {1.00f, 0.037f}
    }};
    static constexpr std::array<Knot, 11> kFemaleLegRxIn = {{
        {0.00f, 0.083f}, {0.08f, 0.082f}, {0.18f, 0.074f}, {0.30f, 0.062f}, {0.40f, 0.056f},
        {0.45f, 0.055f}, {0.54f, 0.050f}, {0.65f, 0.058f}, {0.79f, 0.042f}, {0.92f, 0.034f}, {1.00f, 0.035f}
    }};
    static constexpr std::array<Knot, 11> kFemaleLegRzFront = {{
        {0.00f, 0.095f}, {0.08f, 0.102f}, {0.18f, 0.098f}, {0.30f, 0.084f}, {0.40f, 0.070f},
        {0.45f, 0.065f}, {0.54f, 0.058f}, {0.65f, 0.056f}, {0.79f, 0.046f}, {0.92f, 0.039f}, {1.00f, 0.041f}
    }};
    static constexpr std::array<Knot, 11> kFemaleLegRzBack = {{
        {0.00f, 0.122f}, {0.08f, 0.115f}, {0.18f, 0.104f}, {0.30f, 0.086f}, {0.40f, 0.066f},
        {0.45f, 0.059f}, {0.54f, 0.058f}, {0.65f, 0.072f}, {0.79f, 0.052f}, {0.92f, 0.042f}, {1.00f, 0.043f}
    }};

    static constexpr std::array<Knot, 11> kMaleLegRxOut = {{
        {0.00f, 0.090f}, {0.09f, 0.097f}, {0.20f, 0.094f}, {0.32f, 0.080f}, {0.41f, 0.067f},
        {0.45f, 0.063f}, {0.54f, 0.061f}, {0.66f, 0.067f}, {0.79f, 0.051f}, {0.92f, 0.040f}, {1.00f, 0.041f}
    }};
    static constexpr std::array<Knot, 11> kMaleLegRxIn = {{
        {0.00f, 0.076f}, {0.09f, 0.076f}, {0.20f, 0.071f}, {0.32f, 0.062f}, {0.41f, 0.059f},
        {0.45f, 0.059f}, {0.54f, 0.054f}, {0.66f, 0.062f}, {0.79f, 0.047f}, {0.92f, 0.038f}, {1.00f, 0.039f}
    }};
    static constexpr std::array<Knot, 11> kMaleLegRzFront = {{
        {0.00f, 0.095f}, {0.09f, 0.102f}, {0.20f, 0.098f}, {0.32f, 0.085f}, {0.41f, 0.072f},
        {0.45f, 0.067f}, {0.54f, 0.062f}, {0.66f, 0.060f}, {0.79f, 0.050f}, {0.92f, 0.044f}, {1.00f, 0.046f}
    }};
    static constexpr std::array<Knot, 11> kMaleLegRzBack = {{
        {0.00f, 0.106f}, {0.09f, 0.103f}, {0.20f, 0.096f}, {0.32f, 0.082f}, {0.41f, 0.066f},
        {0.45f, 0.061f}, {0.54f, 0.061f}, {0.66f, 0.074f}, {0.79f, 0.054f}, {0.92f, 0.046f}, {1.00f, 0.047f}
    }};

    const float hipXAbs   = std::abs(sk.bindPos[BONE_THIGH_L].x() / s);
    const float kneeXAbs  = std::abs(sk.bindPos[BONE_SHIN_L].x()  / s);
    const float ankleXAbs = std::abs(sk.bindPos[BONE_FOOT_L].x()  / s);

    auto evalLegPure = [&](int sideIdx, float tLeg, int j) -> QVector3D {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        const float y    = lerpf(ySplit, -0.92f, tLeg);
        const float phi  = (kTwoPi * static_cast<float>(j)) / static_cast<float>(LEG_SEGS);
        const float ca   = std::cos(phi);
        const float sa   = std::sin(phi);

        // Natural anatomical Q-angle femur convergence right from the hip down to the knee
        float cxAbs = hipXAbs;
        if (y >= -0.48f) {
            const float uF = clampf((ySplit - y) / std::max(0.05f, ySplit - (-0.48f)), 0.0f, 1.0f);
            const float fCurve = uF * (1.35f - 0.35f * uF);
            cxAbs = lerpf(hipXAbs, kneeXAbs, fCurve);
        } else {
            cxAbs = lerpf(kneeXAbs, ankleXAbs, smoothstepf(-0.48f, -0.90f, y));
        }

        const float cz = -0.012f * (1.0f - smoothstepf(0.0f, 0.24f, tLeg))
                         + 0.010f * std::exp(-std::pow((tLeg - 0.44f) / 0.13f, 2.0f))
                         - 0.012f * std::exp(-std::pow((tLeg - 0.65f) / 0.11f, 2.0f));

        const float rxOut = isFemale ? evalCurve(kFemaleLegRxOut, tLeg)   : evalCurve(kMaleLegRxOut, tLeg);
        const float rxIn  = isFemale ? evalCurve(kFemaleLegRxIn, tLeg)    : evalCurve(kMaleLegRxIn, tLeg);
        const float rzF   = isFemale ? evalCurve(kFemaleLegRzFront, tLeg) : evalCurve(kMaleLegRzFront, tLeg);
        const float rzB   = isFemale ? evalCurve(kFemaleLegRzBack, tLeg)  : evalCurve(kMaleLegRzBack, tLeg);

        const float isOuter = smoothstepf(-0.25f, 0.25f, ca * side);
        const float isFront = smoothstepf(-0.25f, 0.25f, sa);
        const float rx = lerpf(rxIn, rxOut, isOuter);
        const float rz = lerpf(rzB, rzF, isFront);

        const float kneeCap = (sa > 0.35f)
                                  ? (std::exp(-std::pow((tLeg - 0.445f) / 0.052f, 2.0f)) * sa * 0.007f)
                                  : 0.0f;

        return QVector3D(side * cxAbs + ca * rx, y, cz + sa * rz + kneeCap);
    };

    // Pinch-free split ring matched to hipX - rxIn(0): 1.5 cm half-width female, 1.3 cm male
    const float zFrontEdge   = isFemale ?  0.072f :  0.070f;
    const float zFrontMid    = isFemale ?  0.075f :  0.073f;
    const float zBackEdge    = isWetsuit ? (isFemale ? -0.118f : -0.102f) : (isFemale ? -0.108f : -0.094f);
    const float zBackMid     = isWetsuit ? (isFemale ? -0.115f : -0.100f) : (isFemale ? -0.104f : -0.091f);
    const float archInnerX   = isFemale ? 0.015f : 0.013f;
    const float slingDropAmp = isWetsuit ? (isFemale ? 0.013f : 0.012f) : (isFemale ? 0.018f : 0.016f);
    const float archCrownUp  = isWetsuit ? 0.002f : 0.003f;

    std::array<QVector3D, TORSO_SEGS> splitRingPos{};

    for (int c = 0; c < TORSO_SEGS; ++c) {
        if (c <= 14) {
            splitRingPos[c] = evalLegPure(0, 0.0f, c);
        } else if (c >= 50) {
            splitRingPos[c] = evalLegPure(0, 0.0f, c - 28);
        } else if (c >= 18 && c <= 46) {
            splitRingPos[c] = evalLegPure(1, 0.0f, c - 14);
        }
    }

    auto smoothCornerZ = [&](int cIdx, float targetZ, float weight) {
        splitRingPos[cIdx].setZ(lerpf(splitRingPos[cIdx].z(), targetZ, weight));
    };
    smoothCornerZ(14, zFrontEdge, 1.00f);
    smoothCornerZ(13, zFrontEdge + 0.005f, 0.55f);
    smoothCornerZ(12, zFrontEdge + 0.009f, 0.22f);
    smoothCornerZ(18, zFrontEdge, 1.00f);
    smoothCornerZ(19, zFrontEdge + 0.005f, 0.55f);
    smoothCornerZ(20, zFrontEdge + 0.009f, 0.22f);

    smoothCornerZ(50, zBackEdge, 1.00f);
    smoothCornerZ(51, zBackEdge - 0.006f, 0.62f);
    smoothCornerZ(52, zBackEdge - 0.009f, 0.28f);
    smoothCornerZ(46, zBackEdge, 1.00f);
    smoothCornerZ(45, zBackEdge - 0.006f, 0.62f);
    smoothCornerZ(44, zBackEdge - 0.009f, 0.28f);

    for (int m = 1; m < ARCH_COLS; ++m) {
        const float u = static_cast<float>(m) / static_cast<float>(ARCH_COLS);
        const float v = 1.0f - 2.0f * u;
        const float x = lerpf(splitRingPos[14].x(), splitRingPos[18].x(), u);
        const float z = lerpf(zFrontMid, zFrontEdge, v * v);
        splitRingPos[14 + m] = QVector3D(x, ySplit, z);
    }

    for (int m = 1; m < ARCH_COLS; ++m) {
        const float u = static_cast<float>(m) / static_cast<float>(ARCH_COLS);
        const float v = 1.0f - 2.0f * u;
        const float x = lerpf(splitRingPos[50].x(), splitRingPos[46].x(), u);
        const float z = lerpf(zBackMid, zBackEdge, v * v);
        splitRingPos[50 - m] = QVector3D(x, ySplit, z);
    }

    auto evalTorsoPos = [&](float t, int c) -> QVector3D {
        const QVector3D& sp = splitRingPos[c];
        const float y   = lerpf(0.670f, sp.y(), t);
        const float ang = (kTwoPi * static_cast<float>(c)) / static_cast<float>(TORSO_SEGS);
        QVector3D pt = evalTorsoBaseSurface(p, y, ang, style);

        const float morph = smoothstepf(0.84f, 1.0f, t);
        if (morph > 0.0001f) {
            pt.setX(lerpf(pt.x(), sp.x(), morph));
            pt.setZ(lerpf(pt.z(), sp.z(), morph));
        }
        return pt;
    };

    const uint32_t bodyVertStart = static_cast<uint32_t>(verts.size());
    std::vector<uint32_t> bodyTris;
    bodyTris.reserve(44000);
    std::vector<int8_t> vertSideTag; // 0 = torso/gusset, +1 = Left leg, -1 = Right leg
    vertSideTag.reserve(8000);

    const uint32_t torsoBase = static_cast<uint32_t>(verts.size());
    auto torsoIdx = [&](int r, int c) -> uint32_t {
        return torsoBase + static_cast<uint32_t>(r * TORSO_SEGS + (c % TORSO_SEGS));
    };

    for (int r = 0; r <= TORSO_RINGS; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(TORSO_RINGS);
        for (int c = 0; c < TORSO_SEGS; ++c) {
            const QVector3D ptU = (r == TORSO_RINGS) ? splitRingPos[c] : evalTorsoPos(t, c);

            uint8_t b0 = 0, b1 = 0, b2 = 0;
            float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
            computeTorsoSkinWeights(p, ptU, b0, w0, b1, w1, b2, w2);

            DiverVertex v = makeVertex4(ptU * s, QVector3D(0.0f, 1.0f, 0.0f),
                                        bodyCol, bodyMat, b0, w0, b1, w1, b2, w2);
            if (ptU.y() <= -0.02f) {
                assignPelvisLegsWeights(v, ptU.x(), ptU.y(), ySplit, 0);
            }
            verts.push_back(v);
            vertSideTag.push_back(0);
        }
    }

    const uint32_t neckCapIdx = static_cast<uint32_t>(verts.size());
    verts.push_back(makeVertex4(QVector3D(0.0f, 0.676f, 0.018f) * s, QVector3D(0.0f, 1.0f, 0.0f),
                                bodyCol, bodyMat, BONE_HEAD, 1.0f));
    vertSideTag.push_back(0);
    for (int c = 0; c < TORSO_SEGS; ++c) {
        const int cNext = (c + 1) % TORSO_SEGS;
        bodyTris.insert(bodyTris.end(), {neckCapIdx, torsoIdx(0, cNext), torsoIdx(0, c)});
    }
    for (int r = 0; r < TORSO_RINGS; ++r) {
        for (int c = 0; c < TORSO_SEGS; ++c) {
            const int cNext = (c + 1) % TORSO_SEGS;
            const uint32_t i00 = torsoIdx(r,     c);
            const uint32_t i10 = torsoIdx(r,     cNext);
            const uint32_t i01 = torsoIdx(r + 1, c);
            const uint32_t i11 = torsoIdx(r + 1, cNext);
            bodyTris.insert(bodyTris.end(), {i00, i10, i01, i10, i11, i01});
        }
    }

    std::array<uint32_t, 9> crotchLeft{};
    std::array<uint32_t, 9> crotchRight{};

    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side     = (sideIdx == 0) ? 1.0f : -1.0f;
        const int   sideSign = (sideIdx == 0) ? 1 : -1;
        const uint8_t bThigh = static_cast<uint8_t>((sideIdx == 0) ? BONE_THIGH_L : BONE_THIGH_R);
        const uint8_t bShin  = static_cast<uint8_t>((sideIdx == 0) ? BONE_SHIN_L  : BONE_SHIN_R);
        const uint8_t bFoot  = static_cast<uint8_t>((sideIdx == 0) ? BONE_FOOT_L  : BONE_FOOT_R);

        const QVector3D& pCornerFront = (sideIdx == 0) ? splitRingPos[14] : splitRingPos[18];
        const QVector3D& pCornerBack  = (sideIdx == 0) ? splitRingPos[50] : splitRingPos[46];

        std::vector<std::array<uint32_t, LEG_SEGS>> legRing(LEG_RINGS + 1);
        std::array<QVector3D, LEG_SEGS> delta0{};

        for (int j = 0; j < LEG_SEGS; ++j) {
            bool isWelded = false;
            uint32_t weldedIdx = 0;
            int innerK = -1;

            if (sideIdx == 0) {
                if (j <= 14) {
                    isWelded = true; weldedIdx = torsoIdx(TORSO_RINGS, j);
                } else if (j >= 22) {
                    isWelded = true; weldedIdx = torsoIdx(TORSO_RINGS, j + 28);
                } else {
                    innerK = j - 14; // 1..7
                }
            } else {
                if (j >= 4 && j <= 32) {
                    isWelded = true; weldedIdx = torsoIdx(TORSO_RINGS, j + 14);
                } else {
                    innerK = (4 - j + LEG_SEGS) % LEG_SEGS; // 1..7
                }
            }

            if (isWelded) {
                legRing[0][j] = weldedIdx;
            } else {
                const float u     = static_cast<float>(innerK) / 8.0f;
                const float uArch = std::sin(u * kPi);
                const float xLin  = lerpf(pCornerFront.x(), pCornerBack.x(), u);
                const float xC    = lerpf(xLin, side * archInnerX, uArch);
                const float yC    = ySplit - slingDropAmp * uArch;
                const float zC    = lerpf(pCornerFront.z(), pCornerBack.z(), u);
                const QVector3D ptU(xC, yC, zC);

                DiverVertex v = makeVertex4(ptU * s, QVector3D(-side, -0.5f, 0.0f),
                                            bodyCol, bodyMat, BONE_PELVIS, 1.0f);
                assignPelvisLegsWeights(v, xC, yC, ySplit, 0);
                legRing[0][j] = static_cast<uint32_t>(verts.size());
                verts.push_back(v);
                vertSideTag.push_back(0);
            }

            const QVector3D actualU = verts[legRing[0][j]].pos / s;
            delta0[j] = actualU - evalLegPure(sideIdx, 0.0f, j);
        }

        for (int k = 0; k <= 8; ++k) {
            if (sideIdx == 0) {
                crotchLeft[k] = legRing[0][14 + k];
            } else {
                crotchRight[k] = legRing[0][(4 - k + LEG_SEGS) % LEG_SEGS];
            }
        }

        for (int r = 1; r <= LEG_RINGS; ++r) {
            const float tLeg  = static_cast<float>(r) / static_cast<float>(LEG_RINGS);
            const float decay = std::pow(1.0f - smoothstepf(0.0f, 0.20f, tLeg), 1.55f);

            for (int j = 0; j < LEG_SEGS; ++j) {
                const QVector3D ptU = evalLegPure(sideIdx, tLeg, j) + delta0[j] * decay;
                const float y = ptU.y();

                DiverVertex v = makeVertex4(ptU * s, QVector3D(side, 0.0f, 0.0f),
                                            bodyCol, bodyMat, bThigh, 1.0f);
                if (y > -0.25f) {
                    assignPelvisLegsWeights(v, ptU.x(), y, ySplit, sideSign);
                } else if (y > -0.56f) {
                    const float ws = smoothstepf(-0.40f, -0.56f, y);
                    v = makeVertex4(ptU * s, QVector3D(side, 0.0f, 0.0f),
                                    bodyCol, bodyMat, bThigh, 1.0f - ws, bShin, ws);
                } else {
                    const float wf = smoothstepf(-0.83f, -0.92f, y);
                    v = makeVertex4(ptU * s, QVector3D(side, 0.0f, 0.0f),
                                    bodyCol, bodyMat, bShin, 1.0f - wf, bFoot, wf);
                }

                legRing[r][j] = static_cast<uint32_t>(verts.size());
                verts.push_back(v);
                vertSideTag.push_back(static_cast<int8_t>(sideSign));
            }
        }

        for (int r = 0; r < LEG_RINGS; ++r) {
            for (int j = 0; j < LEG_SEGS; ++j) {
                const int jNext = (j + 1) % LEG_SEGS;
                const uint32_t i00 = legRing[r][j];
                const uint32_t i10 = legRing[r][jNext];
                const uint32_t i01 = legRing[r + 1][j];
                const uint32_t i11 = legRing[r + 1][jNext];
                bodyTris.insert(bodyTris.end(), {i00, i10, i01, i10, i11, i01});
            }
        }

        const uint32_t botCapIdx = static_cast<uint32_t>(verts.size());
        verts.push_back(makeVertex4(QVector3D(side * ankleXAbs, -0.935f, 0.0f) * s,
                                    QVector3D(0.0f, -1.0f, 0.0f),
                                    bodyCol, bodyMat, bFoot, 1.0f));
        vertSideTag.push_back(static_cast<int8_t>(sideSign));
        for (int j = 0; j < LEG_SEGS; ++j) {
            const int jNext = (j + 1) % LEG_SEGS;
            bodyTris.insert(bodyTris.end(), {botCapIdx, legRing[LEG_RINGS][j], legRing[LEG_RINGS][jNext]});
        }
    }

    // Pure 8x4 quad gusset bridging front pelvis (c=14..18) -> back pelvis (c=50..46) & both inner thighs
    std::array<std::array<uint32_t, ARCH_COLS + 1>, 9> archGrid{};
    for (int m = 0; m <= ARCH_COLS; ++m) {
        archGrid[0][m] = torsoIdx(TORSO_RINGS, 14 + m);
        archGrid[8][m] = torsoIdx(TORSO_RINGS, 50 - m);
    }
    for (int k = 1; k <= 7; ++k) {
        archGrid[k][0]         = crotchLeft[k];
        archGrid[k][ARCH_COLS] = crotchRight[k];

        const float u     = static_cast<float>(k) / 8.0f;
        const float uArch = std::sin(u * kPi);
        const QVector3D pL = verts[crotchLeft[k]].pos  / s;
        const QVector3D pR = verts[crotchRight[k]].pos / s;

        for (int m = 1; m < ARCH_COLS; ++m) {
            const float tX = static_cast<float>(m) / static_cast<float>(ARCH_COLS);
            const float v  = 1.0f - 2.0f * tX;
            const QVector3D pFront = verts[archGrid[0][m]].pos / s;
            const QVector3D pBack  = verts[archGrid[8][m]].pos / s;

            const float xA = lerpf(pL.x(), pR.x(), tX);
            const float zA = lerpf(pFront.z(), pBack.z(), u);
            const float yA = ySplit - slingDropAmp * uArch + archCrownUp * (1.0f - v * v) * uArch;
            const QVector3D ptU(xA, yA, zA);

            DiverVertex vert = makeVertex4(ptU * s, QVector3D(0.0f, -1.0f, 0.0f),
                                           bodyCol, bodyMat, BONE_PELVIS, 1.0f);
            assignPelvisLegsWeights(vert, xA, yA, ySplit, 0);
            archGrid[k][m] = static_cast<uint32_t>(verts.size());
            verts.push_back(vert);
            vertSideTag.push_back(0);
        }
    }

    for (int k = 0; k < 8; ++k) {
        for (int m = 0; m < ARCH_COLS; ++m) {
            const uint32_t p00 = archGrid[k][m];
            const uint32_t p01 = archGrid[k][m + 1];
            const uint32_t p10 = archGrid[k + 1][m];
            const uint32_t p11 = archGrid[k + 1][m + 1];
            bodyTris.insert(bodyTris.end(), {p00, p01, p10, p01, p11, p10});
        }
    }

    // Volume-preserving Taubin smoothing across the hip/glute/gusset/upper-thigh junction
    const uint32_t bodyVertEnd = static_cast<uint32_t>(verts.size());
    const size_t bodyCount = bodyVertEnd - bodyVertStart;

    std::vector<std::vector<uint32_t>> adj(bodyCount);
    auto addEdge = [&](uint32_t a, uint32_t b) {
        auto& list = adj[a];
        if (std::find(list.begin(), list.end(), b) == list.end()) {
            list.push_back(b);
        }
    };
    for (size_t i = 0; i + 2 < bodyTris.size(); i += 3) {
        const uint32_t a = bodyTris[i + 0] - bodyVertStart;
        const uint32_t b = bodyTris[i + 1] - bodyVertStart;
        const uint32_t c = bodyTris[i + 2] - bodyVertStart;
        addEdge(a, b); addEdge(b, a);
        addEdge(b, c); addEdge(c, b);
        addEdge(c, a); addEdge(a, c);
    }

    std::vector<float> smoothW(bodyCount, 0.0f);
    std::vector<uint8_t> lockMidX(bodyCount, 0u);
    std::vector<QVector3D> curPos(bodyCount);
    std::vector<QVector3D> tmpPos(bodyCount);

    for (size_t li = 0; li < bodyCount; ++li) {
        curPos[li] = verts[bodyVertStart + li].pos;
        const QVector3D ptU = curPos[li] / s;
        if (std::abs(ptU.x()) < 1e-4f) {
            lockMidX[li] = 1u;
        }
        float w = smoothBell(std::pow((ptU.y() - ySplit) / 0.140f, 2.0f));
        if (w > 1e-4f && !isWetsuit) {
            if (std::abs(ptU.x()) < 0.026f && ptU.z() < -0.06f && ptU.y() > ySplit + 0.040f) {
                w *= lerpf(0.35f, 1.0f, smoothstepf(0.0f, 0.026f, std::abs(ptU.x())));
            }
        }
        smoothW[li] = w;
    }

    const int taubinIters = isWetsuit ? 9 : 8;
    constexpr float kLambda =  0.45f;
    constexpr float kMu     = -0.46f;

    for (int iter = 0; iter < taubinIters; ++iter) {
        for (size_t li = 0; li < bodyCount; ++li) {
            const float w = smoothW[li];
            if (w <= 1e-4f || adj[li].empty()) {
                tmpPos[li] = curPos[li];
                continue;
            }
            QVector3D avg(0.0f, 0.0f, 0.0f);
            for (uint32_t nb : adj[li]) avg += curPos[nb];
            avg /= static_cast<float>(adj[li].size());
            tmpPos[li] = curPos[li] + (avg - curPos[li]) * (kLambda * w);
            if (lockMidX[li]) tmpPos[li].setX(0.0f);
        }
        for (size_t li = 0; li < bodyCount; ++li) {
            const float w = smoothW[li];
            if (w <= 1e-4f || adj[li].empty()) {
                curPos[li] = tmpPos[li];
                continue;
            }
            QVector3D avg(0.0f, 0.0f, 0.0f);
            for (uint32_t nb : adj[li]) avg += tmpPos[nb];
            avg /= static_cast<float>(adj[li].size());
            curPos[li] = tmpPos[li] + (avg - tmpPos[li]) * (kMu * w);
            if (lockMidX[li]) curPos[li].setX(0.0f);
        }
    }

    for (size_t li = 0; li < bodyCount; ++li) {
        if (smoothW[li] > 1e-4f) {
            verts[bodyVertStart + li].pos = curPos[li];
            const QVector3D ptU = curPos[li] / s;
            if (ptU.y() <= -0.02f && ptU.y() > -0.25f) {
                assignPelvisLegsWeights(verts[bodyVertStart + li],
                                        lockMidX[li] ? 0.0f : ptU.x(),
                                        ptU.y(), ySplit, vertSideTag[li]);
            }
        }
    }

    std::vector<QVector3D> accumN(bodyCount, QVector3D(0.0f, 0.0f, 0.0f));
    for (size_t i = 0; i + 2 < bodyTris.size(); i += 3) {
        const uint32_t i0 = bodyTris[i + 0];
        const uint32_t i1 = bodyTris[i + 1];
        const uint32_t i2 = bodyTris[i + 2];
        const QVector3D fn = QVector3D::crossProduct(verts[i1].pos - verts[i0].pos,
                                                     verts[i2].pos - verts[i0].pos);
        accumN[i0 - bodyVertStart] += fn;
        accumN[i1 - bodyVertStart] += fn;
        accumN[i2 - bodyVertStart] += fn;
    }

    for (uint32_t vi = bodyVertStart; vi < bodyVertEnd; ++vi) {
        const QVector3D& n = accumN[vi - bodyVertStart];
        verts[vi].normal = (n.lengthSquared() > 1e-10f) ? n.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    }

    inds.insert(inds.end(), bodyTris.begin(), bodyTris.end());
}

// ============================================================================
// SEAMLESS ORGANIC ARM LOFT (DELTOID -> BICEPS -> FOREARM -> WRIST)
// ============================================================================

void appendOrganicArm(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                      const DiverProportions& p, const DiverSkeleton& sk,
                      int sideIdx, HumanBodyStyle style) {
    using namespace HumanMeshUtil;

    const bool isFemale  = (p.gender == DiverGender::Female);
    const bool isWetsuit = (style == HumanBodyStyle::WetsuitDraped);
    const float side     = (sideIdx == 0) ? 1.0f : -1.0f;
    const float s        = p.heightScale;

    const QVector3D armCol = isWetsuit ? p.accentColor : baseSkinColor(p.gender);
    const float     armMat = isWetsuit ? DIVER_MAT_NEOPRENE : DIVER_MAT_SKIN;

    const uint8_t bClav = static_cast<uint8_t>((sideIdx == 0) ? BONE_CLAVICLE_L  : BONE_CLAVICLE_R);
    const uint8_t bUArm = static_cast<uint8_t>((sideIdx == 0) ? BONE_UPPER_ARM_L : BONE_UPPER_ARM_R);
    const uint8_t bFArm = static_cast<uint8_t>((sideIdx == 0) ? BONE_FOREARM_L   : BONE_FOREARM_R);
    const uint8_t bHand = static_cast<uint8_t>((sideIdx == 0) ? BONE_HAND_L      : BONE_HAND_R);

    const QVector3D pShoulder = sk.bindPos[bUArm] / s;
    const QVector3D pElbow    = sk.bindPos[bFArm] / s;
    const QVector3D pWrist    = sk.bindPos[bHand] / s;

    const QVector3D pRoot(pShoulder.x() - side * 0.030f, pShoulder.y() + 0.025f, pShoulder.z());

    static constexpr std::array<Knot, 8> kArmRadScale = {{
        {0.00f, 0.92f}, {0.10f, 1.18f}, {0.28f, 1.04f}, {0.46f, 0.88f},
        {0.56f, 0.84f}, {0.70f, 0.88f}, {0.88f, 0.64f}, {1.00f, 0.56f}
    }};

    constexpr int RINGS = 26;
    constexpr int SEGS  = 22;
    const float baseRad = isFemale ? 0.044f : 0.058f;

    std::vector<QVector3D> gridPos((RINGS + 1) * SEGS);
    std::vector<float>     ringT(RINGS + 1);

    for (int r = 0; r <= RINGS; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(RINGS);
        ringT[r] = t;

        QVector3D center;
        if (t < 0.08f) {
            center = mixVec(pRoot, pShoulder, t / 0.08f);
        } else if (t < 0.54f) {
            center = mixVec(pShoulder, pElbow, (t - 0.08f) / 0.46f);
        } else {
            center = mixVec(pElbow, pWrist, (t - 0.54f) / 0.46f);
        }

        const float rad = baseRad * evalCurve(kArmRadScale, t);
        const float rx  = rad * (t > 0.72f ? 0.88f : 1.0f);
        const float rz  = rad * (t > 0.72f ? 1.08f : 1.02f);

        for (int c = 0; c < SEGS; ++c) {
            const float ang = (kTwoPi * static_cast<float>(c)) / static_cast<float>(SEGS);
            const QVector3D pt(center.x() + std::cos(ang) * rx, center.y(), center.z() + std::sin(ang) * rz);
            gridPos[static_cast<size_t>(r) * SEGS + c] = pt * s;
        }
    }

    const QVector3D topCap = (pRoot + QVector3D(-side * 0.015f, 0.020f, 0.0f)) * s;
    const QVector3D botCap = (pWrist + QVector3D(0.0f, -0.015f, 0.0f)) * s;

    const uint32_t base = static_cast<uint32_t>(verts.size());
    for (int r = 0; r <= RINGS; ++r) {
        const float t = ringT[r];
        uint8_t b0 = bUArm, b1 = bUArm;
        float w0 = 1.0f, w1 = 0.0f;
        if (t < 0.14f) {
            const float wu = smoothstepf(0.00f, 0.14f, t);
            b0 = bClav; w0 = 1.0f - wu;
            b1 = bUArm; w1 = wu;
        } else if (t < 0.64f) {
            const float wf = smoothstepf(0.44f, 0.64f, t);
            b0 = bUArm; w0 = 1.0f - wf;
            b1 = bFArm; w1 = wf;
        } else {
            const float wh = smoothstepf(0.86f, 1.00f, t);
            b0 = bFArm; w0 = 1.0f - wh;
            b1 = bHand; w1 = wh;
        }

        for (int c = 0; c < SEGS; ++c) {
            const int cPrev = (c - 1 + SEGS) % SEGS;
            const int cNext = (c + 1) % SEGS;
            const QVector3D& pPrev = (r > 0) ? gridPos[static_cast<size_t>(r - 1) * SEGS + c] : topCap;
            const QVector3D& pNext = (r < RINGS) ? gridPos[static_cast<size_t>(r + 1) * SEGS + c] : botCap;
            const QVector3D tUp  = pPrev - pNext;
            const QVector3D tAng = gridPos[static_cast<size_t>(r) * SEGS + cNext]
                                   - gridPos[static_cast<size_t>(r) * SEGS + cPrev];
            QVector3D n = QVector3D::crossProduct(tUp, tAng);
            if (n.lengthSquared() < 1e-8f) n = QVector3D(side, 0.0f, 0.0f);
            n.normalize();

            const size_t idx = static_cast<size_t>(r) * SEGS + c;
            verts.push_back(makeVertex4(gridPos[idx], n, armCol, armMat, b0, w0, b1, w1));
        }
    }

    const uint32_t topIdx = static_cast<uint32_t>(verts.size());
    verts.push_back(makeVertex4(topCap, QVector3D(0.0f, 1.0f, 0.0f), armCol, armMat, bClav, 1.0f));
    const uint32_t botIdx = static_cast<uint32_t>(verts.size());
    verts.push_back(makeVertex4(botCap, QVector3D(0.0f, -1.0f, 0.0f), armCol, armMat, bHand, 1.0f));

    for (int r = 0; r < RINGS; ++r) {
        const uint32_t r0 = base + static_cast<uint32_t>(r * SEGS);
        const uint32_t r1 = base + static_cast<uint32_t>((r + 1) * SEGS);
        for (int c = 0; c < SEGS; ++c) {
            const int cNext = (c + 1) % SEGS;
            emitTriCCW(verts, inds, r0 + c, r0 + cNext, r1 + c);
            emitTriCCW(verts, inds, r0 + cNext, r1 + cNext, r1 + c);
        }
    }
    const uint32_t lastR = base + static_cast<uint32_t>(RINGS * SEGS);
    for (int c = 0; c < SEGS; ++c) {
        const int cNext = (c + 1) % SEGS;
        emitTriCCW(verts, inds, topIdx, base + c, base + cNext);
        emitTriCCW(verts, inds, botIdx, lastR + cNext, lastR + c);
    }
}

void appendArticulatedHand(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                           const DiverProportions& p, const DiverSkeleton& sk,
                           int sideIdx, HumanBodyStyle style) {
    using namespace HumanMeshUtil;

    const bool isFemale  = (p.gender == DiverGender::Female);
    const bool isWetsuit = (style == HumanBodyStyle::WetsuitDraped);
    const float side     = (sideIdx == 0) ? 1.0f : -1.0f;
    const float s        = p.heightScale;

    const QVector3D handCol = isWetsuit ? p.accentColor : baseSkinColor(p.gender);
    const float     handMat = isWetsuit ? DIVER_MAT_NEOPRENE : DIVER_MAT_SKIN;
    const float     tipMat  = isWetsuit ? DIVER_MAT_ACCENT   : DIVER_MAT_SKIN;

    const int hand   = (sideIdx == 0) ? BONE_HAND_L    : BONE_HAND_R;
    const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L : BONE_THUMB_1_R;

    const QVector3D palmC = sk.bindPos[hand] + QVector3D(0.0f, -0.046f * s, 0.002f * s);
    const QVector3D palmR = isFemale
                                ? QVector3D(0.015f, 0.047f, 0.039f) * s
                                : QVector3D(0.018f, 0.050f, 0.043f) * s;
    appendEllipsoid(verts, inds, palmC, palmR, 8, 14, handCol, handMat, static_cast<uint8_t>(hand));
    appendEllipsoid(verts, inds, sk.bindPos[hand] + QVector3D(-side * 0.006f * s, -0.032f * s, 0.028f * s),
                    QVector3D(0.014f, 0.022f, 0.017f) * s, 6, 10, handCol, handMat, static_cast<uint8_t>(hand));

    const float tipLens[5] = {0.018f, 0.018f, 0.019f, 0.018f, 0.016f};
    const float fRads[5]   = {0.0102f, 0.0085f, 0.0089f, 0.0083f, 0.0074f};
    for (int f = 0; f < 5; ++f) {
        const int b0 = thumb1 + f * 3;
        const QVector3D j0 = sk.bindPos[b0 + 0];
        const QVector3D j1 = sk.bindPos[b0 + 1];
        const QVector3D j2 = sk.bindPos[b0 + 2];
        const QVector3D dir = (j2 - j1).normalized();
        const QVector3D tip = j2 + dir * (tipLens[f] * s);
        const float r = fRads[f] * s;

        appendSkinnedLimb(verts, inds, j0, j1, r, r, r * 0.92f, r * 0.92f, 2, 7,
                          handCol, handMat,
                          static_cast<uint8_t>(b0), static_cast<uint8_t>(b0 + 1), 0.72f, 1.0f);
        appendSkinnedLimb(verts, inds, j1, j2, r * 0.92f, r * 0.92f, r * 0.82f, r * 0.82f, 2, 7,
                          handCol, handMat,
                          static_cast<uint8_t>(b0 + 1), static_cast<uint8_t>(b0 + 2), 0.72f, 1.0f);
        appendSkinnedLimb(verts, inds, j2, tip, r * 0.82f, r * 0.82f, r * 0.58f, r * 0.58f, 2, 7,
                          handCol, tipMat,
                          static_cast<uint8_t>(b0 + 2), static_cast<uint8_t>(b0 + 2), 1.0f, 1.0f);
    }
}

void appendBareFoot(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                    const DiverProportions& p, const DiverSkeleton& sk, int sideIdx) {
    using namespace HumanMeshUtil;

    const float s = p.heightScale;
    const uint8_t bFoot = static_cast<uint8_t>((sideIdx == 0) ? BONE_FOOT_L : BONE_FOOT_R);
    const QVector3D pAnkle = sk.bindPos[bFoot];
    const QVector3D skin   = baseSkinColor(p.gender);

    appendEllipsoid(verts, inds, pAnkle + QVector3D(0.0f, -0.042f * s, -0.014f * s),
                    QVector3D(0.036f, 0.042f, 0.044f) * s, 7, 12, skin, DIVER_MAT_SKIN, bFoot);
    appendSkinnedLimb(verts, inds,
                      pAnkle + QVector3D(0.0f, -0.058f * s, -0.015f * s),
                      pAnkle + QVector3D(0.0f, -0.068f * s,  0.145f * s),
                      0.036f * s, 0.028f * s, 0.042f * s, 0.017f * s,
                      5, 12, skin, DIVER_MAT_SKIN, bFoot, bFoot, 1.0f, 1.0f);
}
} // namespace

// ============================================================================
// SHARED ANALYTICAL TORSO SURFACE, SKINNING & PRIMITIVES (HumanMeshUtil)
// ============================================================================

namespace HumanMeshUtil {

float computePelvisThighWeight(float x, float y) {
    const float sideMask  = smoothstepf(0.012f, 0.075f, std::abs(x));
    const float baseRamp  = smoothstepf(0.015f, -0.240f, y);
    const float lowerFull = smoothstepf(-0.155f, -0.250f, y);
    return clampf(baseRamp * lerpf(sideMask, 1.0f, lowerFull), 0.0f, 1.0f);
}

void computeTorsoSkinWeights(const DiverProportions& p, const QVector3D& ptUnscaled,
                             uint8_t& b0, float& w0,
                             uint8_t& b1, float& w1,
                             uint8_t& b2, float& w2) {
    const float y = ptUnscaled.y();
    const float x = ptUnscaled.x();

    static constexpr float kBoneY[6] = {0.00f, 0.14f, 0.29f, 0.44f, 0.56f, 0.66f};
    static constexpr uint8_t kBoneId[6] = {
        BONE_PELVIS, BONE_SPINE_LOWER, BONE_SPINE_UPPER,
        BONE_CHEST,  BONE_NECK,        BONE_HEAD
    };

    b0 = BONE_PELVIS; w0 = 1.0f;
    b1 = BONE_PELVIS; w1 = 0.0f;
    b2 = 0;           w2 = 0.0f;

    if (y >= kBoneY[5]) {
        b0 = BONE_HEAD; w0 = 1.0f;
        return;
    }
    if (y > kBoneY[0]) {
        for (int k = 0; k < 5; ++k) {
            if (y <= kBoneY[k + 1]) {
                const float t = smoothstepf(kBoneY[k], kBoneY[k + 1], y);
                b0 = kBoneId[k];     w0 = 1.0f - t;
                b1 = kBoneId[k + 1]; w1 = t;
                break;
            }
        }
        if (y > 0.44f && y < 0.55f && std::abs(x) > p.chestRadiusX * 0.65f) {
            const float clavW = 0.32f
                                * smoothstepf(p.chestRadiusX * 0.65f, p.shoulderHalfWidth * 0.96f, std::abs(x))
                                * smoothstepf(0.44f, 0.49f, y)
                                * (1.0f - smoothstepf(0.51f, 0.55f, y));
            b2 = (x >= 0.0f) ? BONE_CLAVICLE_L : BONE_CLAVICLE_R;
            w2 = clavW;
            w0 *= (1.0f - clavW);
            w1 *= (1.0f - clavW);
        }
        return;
    }

    const float legW = computePelvisThighWeight(x, y);
    b0 = BONE_PELVIS;
    w0 = 1.0f - legW;
    b1 = (x >= 0.0f) ? BONE_THIGH_L : BONE_THIGH_R;
    w1 = legW;
}

QVector3D evalTorsoBaseSurface(const DiverProportions& p, float y, float ang, HumanBodyStyle style) {
    const bool isFemale  = (p.gender == DiverGender::Female);
    const bool isWetsuit = (style == HumanBodyStyle::WetsuitDraped);

    static constexpr std::array<Knot, 12> kFemaleRx = {{
        {-0.140f, 0.204f}, {-0.075f, 0.212f}, {-0.015f, 0.202f}, { 0.060f, 0.168f},
        { 0.120f, 0.134f}, { 0.175f, 0.118f}, { 0.265f, 0.140f}, { 0.365f, 0.158f},
        { 0.455f, 0.176f}, { 0.500f, 0.168f}, { 0.545f, 0.096f}, { 0.670f, 0.050f}
    }};
    static constexpr std::array<Knot, 12> kFemaleRzFront = {{
        {-0.140f, 0.094f}, {-0.075f, 0.102f}, {-0.015f, 0.105f}, { 0.060f, 0.102f},
        { 0.120f, 0.093f}, { 0.175f, 0.088f}, { 0.265f, 0.096f}, { 0.365f, 0.104f},
        { 0.455f, 0.098f}, { 0.500f, 0.084f}, { 0.545f, 0.064f}, { 0.670f, 0.048f}
    }};
    static constexpr std::array<Knot, 12> kFemaleRzBack = {{
        {-0.140f, 0.120f}, {-0.075f, 0.120f}, {-0.015f, 0.110f}, { 0.060f, 0.096f},
        { 0.120f, 0.087f}, { 0.175f, 0.084f}, { 0.265f, 0.096f}, { 0.365f, 0.106f},
        { 0.455f, 0.102f}, { 0.500f, 0.086f}, { 0.545f, 0.064f}, { 0.670f, 0.048f}
    }};
    static constexpr std::array<Knot, 8> kFemaleCenterZ = {{
        {-0.140f, -0.010f}, {-0.050f, -0.008f}, {0.175f, 0.014f}, {0.310f, 0.004f},
        { 0.430f, -0.004f}, { 0.520f,  0.006f}, {0.590f, 0.014f}, {0.670f, 0.020f}
    }};

    static constexpr std::array<Knot, 12> kMaleRx = {{
        {-0.122f, 0.179f}, {-0.055f, 0.176f}, { 0.010f, 0.170f}, { 0.075f, 0.162f},
        { 0.155f, 0.152f}, { 0.255f, 0.172f}, { 0.365f, 0.208f}, { 0.455f, 0.232f},
        { 0.505f, 0.224f}, { 0.550f, 0.122f}, { 0.595f, 0.066f}, { 0.670f, 0.060f}
    }};
    static constexpr std::array<Knot, 12> kMaleRzFront = {{
        {-0.122f, 0.094f}, {-0.055f, 0.104f}, { 0.010f, 0.108f}, { 0.075f, 0.106f},
        { 0.155f, 0.106f}, { 0.255f, 0.118f}, { 0.365f, 0.134f}, { 0.455f, 0.126f},
        { 0.505f, 0.100f}, { 0.550f, 0.072f}, { 0.595f, 0.062f}, { 0.670f, 0.058f}
    }};
    static constexpr std::array<Knot, 12> kMaleRzBack = {{
        {-0.122f, 0.104f}, {-0.055f, 0.106f}, { 0.010f, 0.104f}, { 0.075f, 0.100f},
        { 0.155f, 0.100f}, { 0.255f, 0.114f}, { 0.365f, 0.128f}, { 0.455f, 0.122f},
        { 0.505f, 0.098f}, { 0.550f, 0.074f}, { 0.595f, 0.062f}, { 0.670f, 0.058f}
    }};
    static constexpr std::array<Knot, 8> kMaleCenterZ = {{
        {-0.122f, -0.006f}, {-0.025f, -0.004f}, {0.150f, 0.008f}, {0.310f, 0.000f},
        { 0.430f, -0.006f}, { 0.520f,  0.004f}, {0.590f, 0.012f}, {0.670f, 0.018f}
    }};

    const float ca       = std::cos(ang);
    const float sa       = std::sin(ang);
    const float sideSign = (ca >= 0.0f) ? 1.0f : -1.0f;

    const float rx  = isFemale ? evalCurve(kFemaleRx, y)      : evalCurve(kMaleRx, y);
    const float rzF = isFemale ? evalCurve(kFemaleRzFront, y) : evalCurve(kMaleRzFront, y);
    const float rzB = isFemale ? evalCurve(kFemaleRzBack, y)  : evalCurve(kMaleRzBack, y);
    const float cz  = isFemale ? evalCurve(kFemaleCenterZ, y) : evalCurve(kMaleCenterZ, y);

    const float rz = lerpf(rzB, rzF, smoothstepf(-0.18f, 0.18f, sa));

    const float cornerSquarish = (isFemale ? 0.025f : 0.052f)
                                 * smoothstepf(0.18f, 0.46f, y)
                                 * (1.0f - smoothstepf(0.49f, 0.56f, y));
    const float cornerBoost = 1.0f + cornerSquarish * std::pow(std::sin(2.0f * ang), 2.0f);

    float x = ca * rx * cornerBoost;
    float z = cz + sa * rz * cornerBoost;

    if (sa < -0.35f) {
        const float backCenter = std::exp(-std::pow(x / 0.028f, 2.0f));
        const float spineSpan  = smoothstepf(0.05f, 0.16f, y) * (1.0f - smoothstepf(0.45f, 0.53f, y));
        z += backCenter * spineSpan * smoothstepf(-0.45f, -0.88f, sa) * (isFemale ? 0.013f : 0.010f);
    }

    if (sa < -0.02f && y < 0.12f) {
        const float gXCenter = isFemale ?  0.090f :  0.068f;
        const float gXRad    = isFemale ?  0.132f :  0.096f;
        const float gYCenter = isFemale ? -0.076f : -0.054f;
        const float gYRad    = (y > gYCenter) ? (isFemale ? 0.168f : 0.128f)
                                           : (isFemale ? 0.128f : 0.098f);

        const float dx = (std::abs(x) - gXCenter) / gXRad;
        const float dy = (y - gYCenter) / gYRad;
        const float bell = smoothBell(dx * dx + dy * dy) * smoothstepf(-0.04f, -0.58f, sa);

        const float gluteProj = isFemale ? 0.036f : 0.013f;
        z -= bell * gluteProj;
        x += sideSign * bell * (isFemale ? 0.008f : 0.002f);

        // Subtle gluteal definition fading out cleanly above the gusset
        const float cleftFade = smoothstepf(isFemale ? -0.095f : -0.085f, isFemale ? -0.042f : -0.035f, y);
        const float cleftX = std::exp(-std::pow(x / (isFemale ? 0.030f : 0.022f), 2.0f));
        const float cleftY = smoothBell(std::pow((y - gYCenter) / (isFemale ? 0.118f : 0.085f), 2.0f));
        const float cleftDepth = isWetsuit
                                     ? (isFemale ? 0.009f : 0.004f)
                                     : (isFemale ? 0.018f : 0.008f);
        const float cleft  = cleftX * cleftY * cleftFade * smoothstepf(-0.62f, -0.94f, sa);
        z += cleft * cleftDepth;
    }

    if (sa > 0.02f && y > 0.20f && y < 0.52f) {
        if (isFemale && p.breastVolume > 0.05f) {
            if (style == HumanBodyStyle::AnatomicalBase) {
                const float frontGate = smoothstepf(0.08f, 0.50f, sa);
                const float bXCenter  = 0.073f;
                const float bXRad     = 0.072f;
                const float bYCenter  = 0.344f;
                const float bYRad     = (y > bYCenter) ? 0.108f : 0.058f;
                const float dx        = (std::abs(x) - bXCenter) / bXRad;
                const float dy        = (y - bYCenter) / bYRad;
                const float breast    = smoothBell(dx * dx + dy * dy) * frontGate;

                z += breast * 0.068f * p.breastVolume;
                x += sideSign * breast * 0.013f * p.breastVolume;

                const float sternum = std::exp(-std::pow(x / 0.021f, 2.0f))
                                      * smoothBell(std::pow((y - 0.350f) / 0.072f, 2.0f))
                                      * smoothstepf(0.62f, 0.94f, sa);
                const float underFold = std::exp(-std::pow((y - 0.285f) / 0.020f, 2.0f))
                                        * smoothBell(std::pow((std::abs(x) - bXCenter) / 0.065f, 2.0f))
                                        * smoothstepf(0.25f, 0.72f, sa);
                z -= (sternum * 0.012f + underFold * 0.008f) * p.breastVolume;
            } else {
                const float frontGate = smoothstepf(0.04f, 0.46f, sa);
                const float bYCenter  = 0.352f;
                const float bYRad     = (y > bYCenter) ? 0.132f : 0.092f;
                const float dy        = (y - bYCenter) / bYRad;

                const float bridgeX = x / 0.168f;
                const float bridge  = smoothBell(bridgeX * bridgeX + dy * dy * 0.92f) * frontGate;

                const float bXCenter = 0.068f;
                const float bXRad    = 0.104f;
                const float dx       = (std::abs(x) - bXCenter) / bXRad;
                const float lobe     = smoothBell(dx * dx + dy * dy) * frontGate;

                const float rawProj  = bridge * 0.026f + lobe * 0.032f;
                const float compProj = rawProj - 0.18f * (lobe * lobe) * 0.020f;

                z += compProj * p.breastVolume;
                x += sideSign * lobe * 0.008f * p.breastVolume;

                const float valley = std::exp(-std::pow(x / 0.030f, 2.0f))
                                     * smoothBell(dy * dy)
                                     * smoothstepf(0.60f, 0.92f, sa);
                z -= valley * 0.0045f * p.breastVolume;
            }
        } else {
            const float pecX = (std::abs(x) - 0.090f) / 0.102f;
            const float pecY = (y - 0.402f) / (y > 0.402f ? 0.088f : 0.062f);
            const float pec  = smoothBell(pecX * pecX + pecY * pecY) * smoothstepf(0.15f, 0.58f, sa);
            z += pec * 0.024f;
            const float sternum = std::exp(-std::pow(x / 0.022f, 2.0f))
                                  * smoothBell(std::pow((y - 0.40f) / 0.075f, 2.0f))
                                  * smoothstepf(0.65f, 0.94f, sa);
            z -= sternum * 0.005f;
        }
    }

    return QVector3D(x, y, z);
}

QVector3D evalTorsoOutwardNormal(const DiverProportions& p, float y, float ang, HumanBodyStyle style) {
    constexpr float kEpsY = 0.004f;
    constexpr float kEpsA = 0.025f;
    const QVector3D tUp  = evalTorsoBaseSurface(p, y + kEpsY, ang, style)
                          - evalTorsoBaseSurface(p, y - kEpsY, ang, style);
    const QVector3D tAng = evalTorsoBaseSurface(p, y, ang + kEpsA, style)
                           - evalTorsoBaseSurface(p, y, ang - kEpsA, style);
    QVector3D n = QVector3D::crossProduct(tUp, tAng);
    if (n.lengthSquared() < 1e-8f) {
        return QVector3D(std::cos(ang), 0.0f, std::sin(ang)).normalized();
    }
    return n.normalized();
}

void emitTriCCW(const std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                uint32_t i0, uint32_t i1, uint32_t i2) {
    const QVector3D& p0 = verts[i0].pos;
    const QVector3D& p1 = verts[i1].pos;
    const QVector3D& p2 = verts[i2].pos;
    const QVector3D faceN = QVector3D::crossProduct(p1 - p0, p2 - p0);
    const QVector3D avgN  = verts[i0].normal + verts[i1].normal + verts[i2].normal;
    if (QVector3D::dotProduct(faceN, avgN) >= 0.0f) {
        inds.insert(inds.end(), {i0, i1, i2});
    } else {
        inds.insert(inds.end(), {i0, i2, i1});
    }
}

DiverVertex makeVertex4(const QVector3D& pos, const QVector3D& norm,
                        const QVector3D& col, float matId,
                        uint8_t b0, float w0,
                        uint8_t b1, float w1,
                        uint8_t b2, float w2,
                        uint8_t b3, float w3) {
    DiverVertex v;
    v.pos        = pos;
    v.normal     = (norm.lengthSquared() > 1e-8f) ? norm.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    v.color      = col;
    v.materialId = matId;

    w0 = std::max(0.0f, w0);
    w1 = std::max(0.0f, w1);
    w2 = std::max(0.0f, w2);
    w3 = std::max(0.0f, w3);
    const float sum = w0 + w1 + w2 + w3;
    const float inv = (sum > 1e-5f) ? (1.0f / sum) : 1.0f;

    v.boneIds[0] = b0; v.boneWeights[0] = (sum > 1e-5f) ? (w0 * inv) : 1.0f;
    v.boneIds[1] = b1; v.boneWeights[1] = w1 * inv;
    v.boneIds[2] = b2; v.boneWeights[2] = w2 * inv;
    v.boneIds[3] = b3; v.boneWeights[3] = w3 * inv;
    return v;
}

void appendEllipsoid(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                     const QVector3D& center, const QVector3D& radii,
                     int stacks, int slices,
                     const QVector3D& col, float matId, uint8_t boneId) {
    const uint32_t base = static_cast<uint32_t>(verts.size());
    for (int i = 0; i <= stacks; ++i) {
        const float phi = -0.5f * kPi + kPi * static_cast<float>(i) / static_cast<float>(stacks);
        const float cp  = std::cos(phi);
        const float sp  = std::sin(phi);
        for (int j = 0; j <= slices; ++j) {
            const float th = kTwoPi * static_cast<float>(j) / static_cast<float>(slices);
            const float ct = std::cos(th);
            const float st = std::sin(th);
            const QVector3D unit(cp * ct, sp, cp * st);
            const QVector3D p(center.x() + unit.x() * radii.x(),
                              center.y() + unit.y() * radii.y(),
                              center.z() + unit.z() * radii.z());
            const QVector3D n(unit.x() / std::max(radii.x(), 1e-4f),
                              unit.y() / std::max(radii.y(), 1e-4f),
                              unit.z() / std::max(radii.z(), 1e-4f));
            verts.push_back(makeVertex4(p, n, col, matId, boneId, 1.0f));
        }
    }
    const int stride = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const uint32_t i00 = base + i * stride + j;
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = i00 + stride;
            const uint32_t i11 = i01 + 1;
            if (i > 0)          emitTriCCW(verts, inds, i00, i01, i10);
            if (i + 1 < stacks) emitTriCCW(verts, inds, i10, i01, i11);
        }
    }
}

void appendSkinnedLimb(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                       const QVector3D& pA, const QVector3D& pB,
                       float rxA, float rzA, float rxB, float rzB,
                       int rings, int segs,
                       const QVector3D& col, float matId,
                       uint8_t boneA, uint8_t boneB,
                       float blendStart, float blendEnd) {
    QVector3D axis = pB - pA;
    const float len = axis.length();
    if (len < 1e-5f) return;
    axis /= len;

    QVector3D ref = (std::abs(axis.x()) < 0.85f) ? QVector3D(1.0f, 0.0f, 0.0f) : QVector3D(0.0f, 0.0f, 1.0f);
    QVector3D sideZ = QVector3D::crossProduct(ref, axis).normalized();
    QVector3D sideX = QVector3D::crossProduct(axis, sideZ).normalized();

    const uint32_t base = static_cast<uint32_t>(verts.size());
    const int totalRings = rings + 2;
    for (int i = 0; i <= totalRings; ++i) {
        float t = 0.0f;
        float capScale = 1.0f;
        QVector3D capAxisOffset(0.0f, 0.0f, 0.0f);
        if (i == 0) {
            t = 0.0f;
            capScale = 0.01f;
            capAxisOffset = -axis * (0.42f * std::min(rxA, rzA));
        } else if (i == totalRings) {
            t = 1.0f;
            capScale = 0.01f;
            capAxisOffset = axis * (0.42f * std::min(rxB, rzB));
        } else {
            t = static_cast<float>(i - 1) / static_cast<float>(rings);
        }

        const QVector3D center = pA + axis * (len * t) + capAxisOffset;
        const float rx = (rxA + (rxB - rxA) * t) * capScale;
        const float rz = (rzA + (rzB - rzA) * t) * capScale;
        const float wB = smoothstepf(blendStart, blendEnd, t);
        const float wA = 1.0f - wB;

        for (int j = 0; j <= segs; ++j) {
            const float ang = kTwoPi * static_cast<float>(j) / static_cast<float>(segs);
            const float ca = std::cos(ang), sa = std::sin(ang);
            const QVector3D offset = sideX * (ca * rx) + sideZ * (sa * rz);
            QVector3D norm;
            if (i == 0) {
                norm = -axis;
            } else if (i == totalRings) {
                norm = axis;
            } else {
                norm = sideX * (ca / std::max(rx, 1e-4f)) + sideZ * (sa / std::max(rz, 1e-4f));
            }
            verts.push_back(makeVertex4(center + offset, norm, col, matId, boneA, wA, boneB, wB));
        }
    }

    const int stride = segs + 1;
    for (int i = 0; i < totalRings; ++i) {
        for (int j = 0; j < segs; ++j) {
            const uint32_t i00 = base + i * stride + j;
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = i00 + stride;
            const uint32_t i11 = i01 + 1;
            emitTriCCW(verts, inds, i00, i01, i10);
            emitTriCCW(verts, inds, i10, i01, i11);
        }
    }
}

void appendDiscZ(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                 const QVector3D& center, float radX, float radY, float halfDepth,
                 int segs, const QVector3D& col, float matId, uint8_t boneId) {
    const float zBack  = center.z() - halfDepth;
    const float zFront = center.z() + halfDepth;

    const uint32_t sideBase = static_cast<uint32_t>(verts.size());
    for (int j = 0; j <= segs; ++j) {
        const float a = kTwoPi * static_cast<float>(j) / static_cast<float>(segs);
        const float ca = std::cos(a), sa = std::sin(a);
        const QVector3D n(ca / std::max(radX, 1e-4f), sa / std::max(radY, 1e-4f), 0.0f);
        verts.push_back(makeVertex4(QVector3D(center.x() + ca * radX, center.y() + sa * radY, zBack),
                                    n, col, matId, boneId, 1.0f));
        verts.push_back(makeVertex4(QVector3D(center.x() + ca * radX, center.y() + sa * radY, zFront),
                                    n, col, matId, boneId, 1.0f));
    }
    for (int j = 0; j < segs; ++j) {
        const uint32_t b0 = sideBase + j * 2;
        emitTriCCW(verts, inds, b0, b0 + 2, b0 + 1);
        emitTriCCW(verts, inds, b0 + 2, b0 + 3, b0 + 1);
    }

    for (int cap = 0; cap < 2; ++cap) {
        const bool isFront = (cap == 0);
        const float z = isFront ? zFront : zBack;
        const QVector3D n(0.0f, 0.0f, isFront ? 1.0f : -1.0f);
        const uint32_t cIdx = static_cast<uint32_t>(verts.size());
        verts.push_back(makeVertex4(QVector3D(center.x(), center.y(), z), n, col, matId, boneId, 1.0f));
        const uint32_t rBase = static_cast<uint32_t>(verts.size());
        for (int j = 0; j < segs; ++j) {
            const float a = kTwoPi * static_cast<float>(j) / static_cast<float>(segs);
            verts.push_back(makeVertex4(QVector3D(center.x() + std::cos(a) * radX,
                                                  center.y() + std::sin(a) * radY, z),
                                        n, col, matId, boneId, 1.0f));
        }
        for (int j = 0; j < segs; ++j) {
            const int jNext = (j + 1) % segs;
            emitTriCCW(verts, inds, cIdx, rBase + j, rBase + jNext);
        }
    }
}

void appendSkinnedTube(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                       const std::vector<TubeNode>& nodes, int segs,
                       const QVector3D& col, float matId) {
    const int n = static_cast<int>(nodes.size());
    if (n < 2 || segs < 3) return;

    const uint32_t base = static_cast<uint32_t>(verts.size());
    QVector3D prevU;
    bool hasFrame = false;

    for (int i = 0; i < n; ++i) {
        QVector3D tang;
        if (i == 0)          tang = nodes[1].pos - nodes[0].pos;
        else if (i == n - 1) tang = nodes[i].pos - nodes[i - 1].pos;
        else                 tang = nodes[i + 1].pos - nodes[i - 1].pos;
        if (tang.lengthSquared() < 1e-8f) tang = QVector3D(0.0f, 0.0f, -1.0f);
        tang.normalize();

        QVector3D u;
        if (hasFrame) {
            u = prevU - tang * QVector3D::dotProduct(prevU, tang);
        }
        if (!hasFrame || u.lengthSquared() < 1e-4f) {
            u = QVector3D::crossProduct(tang, QVector3D(0.0f, 1.0f, 0.0f));
            if (u.lengthSquared() < 1e-4f) {
                u = QVector3D::crossProduct(tang, QVector3D(1.0f, 0.0f, 0.0f));
            }
        }
        u.normalize();
        prevU = u;
        hasFrame = true;
        const QVector3D v = QVector3D::crossProduct(tang, u).normalized();

        const auto& nd = nodes[i];
        for (int j = 0; j < segs; ++j) {
            const float a = kTwoPi * static_cast<float>(j) / static_cast<float>(segs);
            const float ca = std::cos(a), sa = std::sin(a);
            const QVector3D off  = u * (ca * nd.rx) + v * (sa * nd.ry);
            const QVector3D norm = (u * (ca / std::max(nd.rx, 1e-4f)) + v * (sa / std::max(nd.ry, 1e-4f))).normalized();
            verts.push_back(makeVertex4(nd.pos + off, norm, col, matId,
                                        nd.b0, nd.w0, nd.b1, nd.w1, nd.b2, nd.w2));
        }
    }

    for (int i = 0; i + 1 < n; ++i) {
        const uint32_t r0 = base + static_cast<uint32_t>(i * segs);
        const uint32_t r1 = base + static_cast<uint32_t>((i + 1) * segs);
        for (int j = 0; j < segs; ++j) {
            const int jNext = (j + 1) % segs;
            emitTriCCW(verts, inds, r0 + j, r1 + j, r0 + jNext);
            emitTriCCW(verts, inds, r0 + jNext, r1 + j, r1 + jNext);
        }
    }
}

void appendSurfaceRibbon(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                         const std::vector<RibbonNode>& nodes, bool closed,
                         const QVector3D& col, float matId) {
    const int n = static_cast<int>(nodes.size());
    if (n < 2) return;

    constexpr int SEGS = 8;
    const uint32_t base = static_cast<uint32_t>(verts.size());

    for (int i = 0; i < n; ++i) {
        QVector3D tang;
        if (closed) {
            const int prev = (i - 1 + n) % n;
            const int next = (i + 1) % n;
            tang = nodes[next].pos - nodes[prev].pos;
        } else if (i == 0) {
            tang = nodes[1].pos - nodes[0].pos;
        } else if (i == n - 1) {
            tang = nodes[i].pos - nodes[i - 1].pos;
        } else {
            tang = nodes[i + 1].pos - nodes[i - 1].pos;
        }
        if (tang.lengthSquared() < 1e-8f) tang = QVector3D(0.0f, -1.0f, 0.0f);
        tang.normalize();

        const auto& nd = nodes[i];
        QVector3D nRef = (nd.nOut.lengthSquared() > 1e-6f) ? nd.nOut.normalized() : QVector3D(0.0f, 0.0f, 1.0f);
        QVector3D side = QVector3D::crossProduct(nRef, tang);
        if (side.lengthSquared() < 1e-6f) {
            side = QVector3D::crossProduct(QVector3D(1.0f, 0.0f, 0.0f), tang);
        }
        side.normalize();
        const QVector3D up = QVector3D::crossProduct(tang, side).normalized();

        for (int j = 0; j < SEGS; ++j) {
            const float a  = kTwoPi * static_cast<float>(j) / static_cast<float>(SEGS);
            const float ca = std::cos(a);
            const float sa = std::sin(a);
            const float sx = std::copysign(std::pow(std::abs(ca), 0.72f), ca);
            const float sy = std::copysign(std::pow(std::abs(sa), 0.72f), sa);
            const QVector3D off  = side * (sx * nd.halfWidth) + up * (sy * nd.halfThick);
            const QVector3D norm = (side * (ca / std::max(nd.halfWidth, 1e-4f))
                                    + up   * (sa / std::max(nd.halfThick, 1e-4f))).normalized();
            verts.push_back(makeVertex4(nd.pos + off, norm, col, matId,
                                        nd.b0, nd.w0, nd.b1, nd.w1, nd.b2, nd.w2));
        }
    }

    const int segCount = closed ? n : (n - 1);
    for (int i = 0; i < segCount; ++i) {
        const int iNext = (i + 1) % n;
        const uint32_t r0 = base + static_cast<uint32_t>(i * SEGS);
        const uint32_t r1 = base + static_cast<uint32_t>(iNext * SEGS);
        for (int j = 0; j < SEGS; ++j) {
            const int jNext = (j + 1) % SEGS;
            emitTriCCW(verts, inds, r0 + j, r1 + j, r0 + jNext);
            emitTriCCW(verts, inds, r0 + jNext, r1 + j, r1 + jNext);
        }
    }
}

void appendBoxBone(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                   const QVector3D& center, const QVector3D& halfExt,
                   const QVector3D& col, float matId,
                   uint8_t b0, float w0, uint8_t b1, float w1,
                   uint8_t b2, float w2) {
    struct Face { QVector3D n, u, v; };
    const Face faces[6] = {
        {{ 0,  0,  1}, { 1, 0, 0}, {0, 1, 0}},
        {{ 0,  0, -1}, {-1, 0, 0}, {0, 1, 0}},
        {{ 1,  0,  0}, { 0, 0,-1}, {0, 1, 0}},
        {{-1,  0,  0}, { 0, 0, 1}, {0, 1, 0}},
        {{ 0,  1,  0}, { 1, 0, 0}, {0, 0,-1}},
        {{ 0, -1,  0}, { 1, 0, 0}, {0, 0, 1}}
    };
    for (const auto& f : faces) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        const QVector3D fc = center + QVector3D(f.n.x() * halfExt.x(), f.n.y() * halfExt.y(), f.n.z() * halfExt.z());
        const QVector3D du(f.u.x() * halfExt.x(), f.u.y() * halfExt.y(), f.u.z() * halfExt.z());
        const QVector3D dv(f.v.x() * halfExt.x(), f.v.y() * halfExt.y(), f.v.z() * halfExt.z());
        verts.push_back(makeVertex4(fc - du - dv, f.n, col, matId, b0, w0, b1, w1, b2, w2));
        verts.push_back(makeVertex4(fc + du - dv, f.n, col, matId, b0, w0, b1, w1, b2, w2));
        verts.push_back(makeVertex4(fc + du + dv, f.n, col, matId, b0, w0, b1, w1, b2, w2));
        verts.push_back(makeVertex4(fc - du + dv, f.n, col, matId, b0, w0, b1, w1, b2, w2));
        emitTriCCW(verts, inds, base + 0, base + 1, base + 2);
        emitTriCCW(verts, inds, base + 0, base + 2, base + 3);
    }
}

} // namespace HumanMeshUtil

// ============================================================================
// 54-BONE SKELETON BUILDER (SHARED BY BASE HUMANS & SCUBA DIVERS)
// ============================================================================

DiverSkeleton DiverSkeleton::build(const DiverProportions& p) {
    DiverSkeleton sk{};
    const bool isFemale = (p.gender == DiverGender::Female);
    const float s = p.heightScale;

    auto setBone = [&](int idx, int parent, const QVector3D& posUnscaled) {
        sk.parents[idx] = parent;
        sk.bindPos[idx] = posUnscaled * s;
    };

    setBone(BONE_PELVIS,      -1,               QVector3D(0.0f,  0.00f,  0.00f));
    setBone(BONE_SPINE_LOWER, BONE_PELVIS,      QVector3D(0.0f,  0.14f,  0.01f));
    setBone(BONE_SPINE_UPPER, BONE_SPINE_LOWER, QVector3D(0.0f,  0.29f,  0.00f));
    setBone(BONE_CHEST,       BONE_SPINE_UPPER, QVector3D(0.0f,  0.44f, -0.005f));
    setBone(BONE_NECK,        BONE_CHEST,       QVector3D(0.0f,  0.56f,  0.01f));
    setBone(BONE_HEAD,        BONE_NECK,        QVector3D(0.0f,  0.66f,  0.02f));

    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        const int clav   = (sideIdx == 0) ? BONE_CLAVICLE_L  : BONE_CLAVICLE_R;
        const int uArm   = (sideIdx == 0) ? BONE_UPPER_ARM_L : BONE_UPPER_ARM_R;
        const int fArm   = (sideIdx == 0) ? BONE_FOREARM_L   : BONE_FOREARM_R;
        const int hand   = (sideIdx == 0) ? BONE_HAND_L      : BONE_HAND_R;
        const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L   : BONE_THUMB_1_R;

        const float sx   = side * p.shoulderHalfWidth;
        const float armX = sx + side * 0.022f;

        setBone(clav, BONE_CHEST, QVector3D(side * 0.06f, 0.50f,  0.00f));
        setBone(uArm, clav,       QVector3D(sx,           0.485f,-0.01f));
        setBone(fArm, uArm,       QVector3D(armX,         0.20f, -0.01f));
        setBone(hand, fArm,       QVector3D(armX,        -0.06f,  0.01f));

        struct FingerDef { float zOff; float yOff; float len1; float len2; float len3; bool isThumb; };
        const FingerDef fDefs[5] = {
            { 0.036f, -0.032f, 0.028f, 0.024f, 0.018f, true  }, // Thumb
            { 0.030f, -0.088f, 0.034f, 0.024f, 0.018f, false }, // Index
            { 0.010f, -0.092f, 0.038f, 0.026f, 0.019f, false }, // Middle
            {-0.010f, -0.089f, 0.035f, 0.024f, 0.018f, false }, // Ring
            {-0.029f, -0.082f, 0.028f, 0.020f, 0.016f, false }  // Pinky
        };
        const QVector3D handPosUnscaled(armX, -0.06f, 0.01f);
        for (int f = 0; f < 5; ++f) {
            const int b0 = thumb1 + f * 3;
            const auto& fd = fDefs[f];
            const QVector3D p0 = handPosUnscaled + QVector3D(fd.isThumb ? (-side * 0.010f) : 0.0f, fd.yOff, fd.zOff);
            const QVector3D dir = fd.isThumb
                                      ? QVector3D(-side * 0.16f, -0.82f, 0.54f).normalized()
                                      : QVector3D(0.0f, -1.0f, 0.0f);
            setBone(b0 + 0, hand,   p0);
            setBone(b0 + 1, b0 + 0, p0 + dir * fd.len1);
            setBone(b0 + 2, b0 + 1, p0 + dir * (fd.len1 + fd.len2));
        }
    }

    // Natural anatomical Q-angle convergence from hip to knee & slim ankle alignment
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        const int thigh  = (sideIdx == 0) ? BONE_THIGH_L   : BONE_THIGH_R;
        const int shin   = (sideIdx == 0) ? BONE_SHIN_L    : BONE_SHIN_R;
        const int foot   = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        const float hipX   = side * (isFemale ? 0.098f : 0.089f);
        const float kneeX  = side * (isFemale ? 0.066f : 0.071f);
        const float ankleX = side * (isFemale ? 0.062f : 0.068f);

        setBone(thigh,  BONE_PELVIS, QVector3D(hipX,   -0.06f, 0.00f));
        setBone(shin,   thigh,       QVector3D(kneeX,  -0.48f, 0.01f));
        setBone(foot,   shin,        QVector3D(ankleX, -0.90f, 0.00f));
        setBone(finMid, foot,        QVector3D(ankleX, -1.16f, 0.06f));
        setBone(finTip, finMid,      QVector3D(ankleX, -1.42f, 0.10f));
    }

    for (int i = 0; i < DIVER_BONE_COUNT; ++i) {
        const int par = sk.parents[i];
        sk.localBindOffset[i] = (par < 0) ? sk.bindPos[i] : (sk.bindPos[i] - sk.bindPos[par]);
        sk.invBindMatrices[i].setToIdentity();
        sk.invBindMatrices[i].translate(-sk.bindPos[i]);
    }

    sk.regulatorLocalPos = QVector3D(0.0f, -0.020f, p.headRadius * 1.15f) * s;
    sk.tankValveLocalPos = QVector3D(0.0f,  0.12f, -0.23f) * s;
    return sk;
}

// ============================================================================
// BASE HUMAN MESH ENTRY POINTS
// ============================================================================

void HumanMeshGenerator::buildBaseBody(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                                       const DiverProportions& p, const DiverSkeleton& sk,
                                       HumanBodyStyle style) {
    using namespace HumanMeshUtil;

    const bool isWetsuit = (style == HumanBodyStyle::WetsuitDraped);
    const float s        = p.heightScale;
    const float rH       = p.headRadius;

    buildUnifiedBodyAndLegs(verts, inds, p, sk, style);

    const QVector3D headC = sk.bindPos[BONE_HEAD] + QVector3D(0.0f, 0.052f * s, 0.004f * s);
    appendEllipsoid(verts, inds, headC,
                    QVector3D(rH * 0.90f, rH * 1.14f, rH * 1.05f) * s,
                    14, 24,
                    isWetsuit ? p.accentColor : baseSkinColor(p.gender),
                    isWetsuit ? DIVER_MAT_NEOPRENE : DIVER_MAT_SKIN,
                    BONE_HEAD);

    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        appendOrganicArm(verts, inds, p, sk, sideIdx, style);
        appendArticulatedHand(verts, inds, p, sk, sideIdx, style);
    }

    if (!isWetsuit) {
        for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
            appendBareFoot(verts, inds, p, sk, sideIdx);
        }
    }
}

DiverMeshData HumanMeshGenerator::generate(DiverGender gender) {
    DiverMeshData mesh;
    mesh.gender   = gender;
    mesh.props    = DiverProportions::forGender(gender);
    mesh.skeleton = DiverSkeleton::build(mesh.props);

    mesh.vertices.reserve(16000);
    mesh.indices.reserve(56000);
    buildBaseBody(mesh.vertices, mesh.indices, mesh.props, mesh.skeleton, HumanBodyStyle::AnatomicalBase);
    return mesh;
}
