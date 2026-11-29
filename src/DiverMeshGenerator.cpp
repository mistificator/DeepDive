#include "DiverModel.h"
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

// ============================================================================
// CURVED SCUBA MASK (CLEAR OF FOREHEAD), FLAT 2ND-STAGE REGULATOR & AIR HOSE
// ============================================================================

void buildMaskAndRegulator(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                           const DiverProportions& p, const DiverSkeleton& sk,
                           const QVector3D& rightTankValvePos) {
    using namespace HumanMeshUtil;

    const float s  = p.heightScale;
    const float rH = p.headRadius;
    const QVector3D headOrigin = sk.bindPos[BONE_HEAD];

    const QVector3D darkSilicone(0.075f, 0.082f, 0.098f);
    const QVector3D regHousing  (0.115f, 0.125f, 0.145f);
    const QVector3D hoseRubber  (0.085f, 0.092f, 0.108f);
    const QVector3D visorGlass  (0.07f,  0.22f,  0.32f);

    // Shared quadratic curvature keeps silicone skirt, colored bezel & glass visor parallel and proud of the forehead
    constexpr int M_COLS = 16;
    const float eyeY = 0.056f;
    auto buildCurvedMaskBand = [&](float halfW, float halfH, float zBack, float zFront,
                                   const QVector3D& col, float matId) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        for (int i = 0; i <= M_COLS; ++i) {
            const float u  = (static_cast<float>(i) / static_cast<float>(M_COLS)) * 2.0f - 1.0f;
            const float x  = u * halfW;
            const float xr = x / rH;
            const float zCurve = -0.46f * (xr * xr) * rH;
            const float hTaper = halfH * (1.0f - 0.14f * u * u);
            const float noseNotch = 0.007f * std::exp(-(u * u) / 0.09f);

            const float yTop = eyeY + hTaper;
            const float yBot = eyeY - hTaper + noseNotch;

            const QVector3D pTB(x, yTop, zBack  + zCurve);
            const QVector3D pTF(x, yTop, zFront + zCurve);
            const QVector3D pBF(x, yBot, zFront + zCurve);
            const QVector3D pBB(x, yBot, zBack  + zCurve);

            const QVector3D nFront(0.92f * xr, 0.0f, 1.0f);
            verts.push_back(makeVertex4(headOrigin + pTB * s, QVector3D(0.5f * xr,  0.85f, -0.20f), col, matId, BONE_HEAD, 1.0f));
            verts.push_back(makeVertex4(headOrigin + pTF * s, (nFront + QVector3D(0.0f,  0.22f, 0.0f)), col, matId, BONE_HEAD, 1.0f));
            verts.push_back(makeVertex4(headOrigin + pBF * s, (nFront + QVector3D(0.0f, -0.22f, 0.0f)), col, matId, BONE_HEAD, 1.0f));
            verts.push_back(makeVertex4(headOrigin + pBB * s, QVector3D(0.5f * xr, -0.85f, -0.20f), col, matId, BONE_HEAD, 1.0f));
        }

        for (int i = 0; i < M_COLS; ++i) {
            const uint32_t a = base + static_cast<uint32_t>(i * 4);
            const uint32_t b = a + 4;
            emitTriCCW(verts, inds, a + 0, b + 0, a + 1); emitTriCCW(verts, inds, b + 0, b + 1, a + 1);
            emitTriCCW(verts, inds, a + 1, b + 1, a + 2); emitTriCCW(verts, inds, b + 1, b + 2, a + 2);
            emitTriCCW(verts, inds, a + 2, b + 2, a + 3); emitTriCCW(verts, inds, b + 2, b + 3, a + 3);
            emitTriCCW(verts, inds, a + 3, b + 3, a + 0); emitTriCCW(verts, inds, b + 3, b + 0, a + 0);
        }
        const uint32_t L0 = base;
        const uint32_t R0 = base + static_cast<uint32_t>(M_COLS * 4);
        emitTriCCW(verts, inds, L0 + 0, L0 + 1, L0 + 2); emitTriCCW(verts, inds, L0 + 0, L0 + 2, L0 + 3);
        emitTriCCW(verts, inds, R0 + 0, R0 + 2, R0 + 1); emitTriCCW(verts, inds, R0 + 0, R0 + 3, R0 + 2);
    };

    buildCurvedMaskBand(rH * 0.84f, 0.044f, rH * 0.62f, rH * 1.21f,  darkSilicone,  DIVER_MAT_RUBBER);
    buildCurvedMaskBand(rH * 0.78f, 0.039f, rH * 1.15f, rH * 1.27f,  p.accentColor, DIVER_MAT_ACCENT);
    buildCurvedMaskBand(rH * 0.70f, 0.032f, rH * 1.21f, rH * 1.295f, visorGlass,    DIVER_MAT_GLASS);

    // Molded dark silicone nose pocket seated beneath mask bridge
    appendEllipsoid(verts, inds,
                    headOrigin + QVector3D(0.0f, 0.024f, rH * 1.14f) * s,
                    QVector3D(0.017f, 0.020f, 0.025f) * s,
                    7, 12, darkSilicone, DIVER_MAT_RUBBER, BONE_HEAD);

    // Mask strap wrapping around the hood
    std::vector<TubeNode> strapNodes;
    constexpr int STRAP_PTS = 18;
    strapNodes.reserve(STRAP_PTS);
    for (int i = 0; i < STRAP_PTS; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(STRAP_PTS - 1);
        const float ang = lerpf(0.28f * kPi, 1.72f * kPi, u);
        const float x = std::sin(ang) * (rH * 0.93f);
        const float z = std::cos(ang) * (rH * 1.06f) + 0.004f;
        const float y = 0.052f - 0.008f * (1.0f - std::abs(std::sin(ang)));
        strapNodes.push_back({headOrigin + QVector3D(x, y, z) * s,
                              0.006f * s, 0.014f * s, BONE_HEAD, 1.0f, BONE_HEAD, 0.0f});
    }
    appendSkinnedTube(verts, inds, strapNodes, 8, darkSilicone, DIVER_MAT_RUBBER);

    // Flat circular 2nd-stage regulator housing at mouth level
    const QVector3D regPos      = headOrigin + sk.regulatorLocalPos;
    const QVector3D mouthAnchor = headOrigin + QVector3D(0.0f, -0.020f, rH * 0.68f) * s;

    appendSkinnedLimb(verts, inds, mouthAnchor, regPos - QVector3D(0.0f, 0.0f, 0.008f * s),
                      0.015f * s, 0.011f * s, 0.016f * s, 0.012f * s,
                      2, 10, darkSilicone, DIVER_MAT_RUBBER, BONE_HEAD, BONE_HEAD, 1.0f, 1.0f);

    appendDiscZ(verts, inds, regPos, 0.027f * s, 0.025f * s, 0.010f * s,
                16, regHousing, DIVER_MAT_RUBBER, BONE_HEAD);
    appendDiscZ(verts, inds, regPos + QVector3D(0.0f, 0.0f, 0.009f * s),
                0.017f * s, 0.016f * s, 0.003f * s,
                14, p.accentColor, DIVER_MAT_ACCENT, BONE_HEAD);
    for (float side : {1.0f, -1.0f}) {
        appendSkinnedLimb(verts, inds,
                          regPos + QVector3D(side * 0.016f * s, -0.004f * s, -0.004f * s),
                          regPos + QVector3D(side * 0.044f * s, -0.008f * s, -0.016f * s),
                          0.010f * s, 0.008f * s, 0.007f * s, 0.006f * s,
                          2, 8, darkSilicone, DIVER_MAT_RUBBER, BONE_HEAD, BONE_HEAD, 1.0f, 1.0f);
    }

    // Flexible rubber air hose from right side of regulator -> neck -> over right trapezius -> 1st-stage valve
    const QVector3D hoseExit = regPos + QVector3D(-0.026f * s, 0.0f, -0.002f * s);
    const QVector3D chestPos = sk.bindPos[BONE_CHEST];
    const float shX = -(p.shoulderHalfWidth * 0.56f) * s;

    const std::array<QVector3D, 7> ctrl = {{
        hoseExit,
        headOrigin + QVector3D(-rH * 0.90f, -0.028f, rH * 0.56f) * s,
        headOrigin + QVector3D(-rH * 1.08f, -0.052f, -0.005f) * s,
        QVector3D(shX, chestPos.y() + 0.138f * s, -0.046f * s),
        QVector3D(shX * 0.96f, chestPos.y() + 0.132f * s, rightTankValvePos.z() + 0.055f * s),
        QVector3D(rightTankValvePos.x() * 1.12f, rightTankValvePos.y() + 0.012f * s, rightTankValvePos.z() + 0.022f * s),
        rightTankValvePos
    }};

    std::vector<TubeNode> hoseNodes;
    constexpr int SUBSTEPS = 4;
    hoseNodes.reserve((ctrl.size() - 1) * SUBSTEPS + 1);
    const int nCtrl = static_cast<int>(ctrl.size());
    for (int seg = 0; seg < nCtrl - 1; ++seg) {
        const QVector3D p0 = ctrl[std::max(0, seg - 1)];
        const QVector3D p1 = ctrl[seg];
        const QVector3D p2 = ctrl[seg + 1];
        const QVector3D p3 = ctrl[std::min(nCtrl - 1, seg + 2)];
        const int steps = (seg == nCtrl - 2) ? (SUBSTEPS + 1) : SUBSTEPS;
        for (int k = 0; k < steps; ++k) {
            const float t  = static_cast<float>(k) / static_cast<float>(SUBSTEPS);
            const float t2 = t * t;
            const float t3 = t2 * t;
            const QVector3D pos = 0.5f * ((2.0f * p1)
                                          + (-p0 + p2) * t
                                          + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2
                                          + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
            const float u = (static_cast<float>(seg) + t) / static_cast<float>(nCtrl - 1);
            uint8_t b0 = BONE_HEAD, b1 = BONE_HEAD;
            float w0 = 1.0f, w1 = 0.0f;
            if (u < 0.35f) {
                const float wn = smoothstepf(0.08f, 0.35f, u);
                b0 = BONE_HEAD; w0 = 1.0f - wn;
                b1 = BONE_NECK; w1 = wn;
            } else if (u < 0.72f) {
                const float wc = smoothstepf(0.35f, 0.72f, u);
                b0 = BONE_NECK;  w0 = 1.0f - wc;
                b1 = BONE_CHEST; w1 = wc;
            } else {
                b0 = BONE_CHEST; w0 = 1.0f;
            }
            hoseNodes.push_back({pos, 0.0085f * s, 0.0085f * s, b0, w0, b1, w1});
        }
    }
    appendSkinnedTube(verts, inds, hoseNodes, 8, hoseRubber, DIVER_MAT_RUBBER);
}

// ============================================================================
// TWIN SCUBA TANKS, MANIFOLD, WING BCD, TRAPEZIUS-ROUTED HARNESS & INFLATOR HOSE
// ============================================================================

QVector3D buildScubaTanksAndBCD(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                                const DiverProportions& p, const DiverSkeleton& sk) {
    using namespace HumanMeshUtil;

    constexpr HumanBodyStyle kStyle = HumanBodyStyle::WetsuitDraped;
    const bool isFemale = (p.gender == DiverGender::Female);
    const float s       = p.heightScale;
    const QVector3D chestPos = sk.bindPos[BONE_CHEST];

    const QVector3D darkNylon  (0.068f, 0.074f, 0.088f);
    const QVector3D strapDark  (0.088f, 0.095f, 0.112f);
    const QVector3D steelDark  (0.44f,  0.48f,  0.53f);
    const QVector3D steelBright(0.70f,  0.74f,  0.79f);

    const float backZ    = (isFemale ? -0.112f : -0.132f) * s;
    const float tankOffX = (isFemale ?  0.075f :  0.084f) * s;
    const float tankZ    = backZ - 0.112f * s;
    const float tankR    = 0.068f * s;

    // 1. Contoured ergonomic BCD wing bladder + rigid metallic backplate spine
    const QVector3D wingCenter = chestPos + QVector3D(0.0f, -0.125f * s, backZ - 0.036f * s);
    appendEllipsoid(verts, inds, wingCenter,
                    QVector3D((isFemale ? 0.155f : 0.185f) * s, 0.215f * s, 0.038f * s),
                    10, 18, darkNylon, DIVER_MAT_RUBBER, BONE_CHEST);
    appendBoxBone(verts, inds, chestPos + QVector3D(0.0f, -0.105f * s, backZ - 0.062f * s),
                  QVector3D((isFemale ? 0.102f : 0.118f) * s, 0.185f * s, 0.011f * s),
                  steelDark, DIVER_MAT_METAL, BONE_CHEST);

    // 2. Twin metallic scuba tanks with rubber tank boots, dual steel bands & valves
    QVector3D leftValvePos, rightValvePos;
    for (float side : {1.0f, -1.0f}) {
        const float tx = side * tankOffX;
        const QVector3D tBot = chestPos + QVector3D(tx, -0.325f * s, tankZ);
        const QVector3D tTop = chestPos + QVector3D(tx,  0.085f * s, tankZ);

        appendSkinnedLimb(verts, inds, tBot, tTop, tankR, tankR, tankR, tankR,
                          6, 18, p.tankColor, DIVER_MAT_METAL, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);

        appendSkinnedLimb(verts, inds, tBot - QVector3D(0.0f, 0.025f * s, 0.0f),
                          tBot + QVector3D(0.0f, 0.055f * s, 0.0f),
                          tankR * 1.07f, tankR * 1.07f, tankR * 1.05f, tankR * 1.05f,
                          3, 18, darkNylon, DIVER_MAT_RUBBER, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);

        appendSkinnedLimb(verts, inds, tBot + QVector3D(0.0f, 0.305f * s, 0.0f),
                          tBot + QVector3D(0.0f, 0.360f * s, 0.0f),
                          tankR * 1.04f, tankR * 1.04f, tankR * 1.04f, tankR * 1.04f,
                          2, 18, p.accentColor, DIVER_MAT_ACCENT, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);

        for (float bandY : {0.11f, 0.25f}) {
            appendSkinnedLimb(verts, inds, tBot + QVector3D(0.0f, bandY * s, 0.0f),
                              tBot + QVector3D(0.0f, (bandY + 0.024f) * s, 0.0f),
                              tankR * 1.06f, tankR * 1.06f, tankR * 1.06f, tankR * 1.06f,
                              1, 18, steelBright, DIVER_MAT_METAL, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
        }

        const QVector3D valveTop = tTop + QVector3D(0.0f, 0.052f * s, 0.0f);
        appendSkinnedLimb(verts, inds, tTop + QVector3D(0.0f, 0.015f * s, 0.0f), valveTop,
                          0.020f * s, 0.020f * s, 0.018f * s, 0.018f * s,
                          2, 12, steelBright, DIVER_MAT_METAL, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
        appendEllipsoid(verts, inds, valveTop + QVector3D(side * 0.032f * s, 0.0f, 0.0f),
                        QVector3D(0.012f * s, 0.020f * s, 0.020f * s),
                        6, 10, darkNylon, DIVER_MAT_RUBBER, BONE_CHEST);

        if (side > 0.0f) leftValvePos = valveTop;
        else             rightValvePos = valveTop;
    }

    // 3. Manifold crossbar + central isolator knob + 1st-stage DIN regulator block
    appendSkinnedLimb(verts, inds, leftValvePos, rightValvePos,
                      0.011f * s, 0.011f * s, 0.011f * s, 0.011f * s,
                      2, 10, steelBright, DIVER_MAT_METAL, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
    const QVector3D midManifold = 0.5f * (leftValvePos + rightValvePos);
    appendEllipsoid(verts, inds, midManifold + QVector3D(0.0f, 0.018f * s, -0.008f * s),
                    QVector3D(0.018f * s, 0.015f * s, 0.015f * s),
                    6, 10, darkNylon, DIVER_MAT_RUBBER, BONE_CHEST);
    const QVector3D firstStagePos = rightValvePos + QVector3D(0.0f, 0.0f, 0.024f * s);
    appendBoxBone(verts, inds, firstStagePos, QVector3D(0.022f * s, 0.020f * s, 0.020f * s),
                  steelBright, DIVER_MAT_METAL, BONE_CHEST);

    // 4. Symmetric trapezius-routed BCD shoulder straps (strictly medial of the deltoid!)
    struct SurfWP { float y; float ang; float lift; float extraY; };
    const float strapCrestY = isFemale ? 0.550f : 0.558f;
    const std::array<SurfWP, 9> leftStrapCtrl = {{
        {0.430f, -0.34f * kPi, 0.008f, 0.000f}, // Rear backplate anchor
        {0.508f, -0.31f * kPi, 0.009f, 0.000f}, // Upper-back trapezius (medial of deltoid)
        {strapCrestY, 0.00f * kPi, 0.009f, 0.005f}, // Trapezius saddle (between neck & shoulder joint)
        {0.506f,  0.31f * kPi, 0.009f, 0.000f}, // Front collarbone
        {0.435f,  0.31f * kPi, 0.008f, 0.000f}, // Upper chest (D-ring & sternum strap anchor)
        {0.348f, (isFemale ? 0.19f : 0.25f) * kPi, 0.008f, 0.000f}, // Outer bust / outer pectoral
        {0.260f,  0.20f * kPi, 0.008f, 0.000f}, // Lower ribcage
        {0.200f,  0.04f * kPi, 0.008f, 0.000f}, // Flank wrap under arm
        {0.172f, -0.28f * kPi, 0.008f, 0.000f}  // Rear lower backplate anchor
    }};

    auto makeSurfaceRibbonNode = [&](float y, float ang, float lift, float extraY,
                                     float halfW, float halfT) -> RibbonNode {
        const QVector3D surfU = evalTorsoBaseSurface(p, y, ang, kStyle);
        const QVector3D nOut  = evalTorsoOutwardNormal(p, y, ang, kStyle);
        const QVector3D ptU   = surfU + nOut * lift + QVector3D(0.0f, extraY, 0.0f);
        RibbonNode rn;
        rn.pos       = ptU * s;
        rn.nOut      = nOut;
        rn.halfWidth = halfW * s;
        rn.halfThick = halfT * s;
        computeTorsoSkinWeights(p, surfU, rn.b0, rn.w0, rn.b1, rn.w1, rn.b2, rn.w2);
        return rn;
    };

    std::vector<RibbonNode> leftStrapNodes;
    constexpr int STRAP_SUB = 4;
    const int nCtrl = static_cast<int>(leftStrapCtrl.size());
    leftStrapNodes.reserve((nCtrl - 1) * STRAP_SUB + 1);

    for (int seg = 0; seg < nCtrl - 1; ++seg) {
        const auto& c0 = leftStrapCtrl[std::max(0, seg - 1)];
        const auto& c1 = leftStrapCtrl[seg];
        const auto& c2 = leftStrapCtrl[seg + 1];
        const auto& c3 = leftStrapCtrl[std::min(nCtrl - 1, seg + 2)];
        const int steps = (seg == nCtrl - 2) ? (STRAP_SUB + 1) : STRAP_SUB;
        for (int k = 0; k < steps; ++k) {
            const float t  = static_cast<float>(k) / static_cast<float>(STRAP_SUB);
            const float t2 = t * t;
            const float t3 = t2 * t;
            auto cr = [&](float v0, float v1, float v2, float v3) {
                return 0.5f * ((2.0f * v1)
                               + (-v0 + v2) * t
                               + (2.0f * v0 - 5.0f * v1 + 4.0f * v2 - v3) * t2
                               + (-v0 + 3.0f * v1 - 3.0f * v2 + v3) * t3);
            };
            leftStrapNodes.push_back(makeSurfaceRibbonNode(
                cr(c0.y,      c1.y,      c2.y,      c3.y),
                cr(c0.ang,    c1.ang,    c2.ang,    c3.ang),
                cr(c0.lift,   c1.lift,   c2.lift,   c3.lift),
                cr(c0.extraY, c1.extraY, c2.extraY, c3.extraY),
                0.017f, 0.0045f));
        }
    }

    // Exact X-mirror guarantees 100% left-right symmetry
    std::vector<RibbonNode> rightStrapNodes;
    rightStrapNodes.reserve(leftStrapNodes.size());
    for (const auto& ln : leftStrapNodes) {
        RibbonNode rn = ln;
        rn.pos.setX(-ln.pos.x());
        rn.nOut.setX(-ln.nOut.x());
        auto mirrorBone = [](uint8_t b) -> uint8_t {
            if (b == BONE_CLAVICLE_L) return BONE_CLAVICLE_R;
            if (b == BONE_CLAVICLE_R) return BONE_CLAVICLE_L;
            return b;
        };
        rn.b0 = mirrorBone(ln.b0);
        rn.b1 = mirrorBone(ln.b1);
        rn.b2 = mirrorBone(ln.b2);
        rightStrapNodes.push_back(rn);
    }

    appendSurfaceRibbon(verts, inds, leftStrapNodes,  false, strapDark, DIVER_MAT_RUBBER);
    appendSurfaceRibbon(verts, inds, rightStrapNodes, false, strapDark, DIVER_MAT_RUBBER);

    // Symmetric metallic D-rings mounted directly on upper shoulder straps
    {
        const QVector3D surfL = evalTorsoBaseSurface(p, 0.435f, 0.31f * kPi, kStyle);
        const QVector3D nOutL = evalTorsoOutwardNormal(p, 0.435f, 0.31f * kPi, kStyle);
        const QVector3D posL  = (surfL + nOutL * 0.013f) * s;
        uint8_t b0 = 0, b1 = 0, b2 = 0;
        float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
        computeTorsoSkinWeights(p, surfL, b0, w0, b1, w1, b2, w2);
        appendBoxBone(verts, inds, posL, QVector3D(0.014f * s, 0.012f * s, 0.005f * s),
                      steelBright, DIVER_MAT_METAL, b0, w0, b1, w1, b2, w2);

        const QVector3D posR(-posL.x(), posL.y(), posL.z());
        const uint8_t rb2 = (b2 == BONE_CLAVICLE_L) ? BONE_CLAVICLE_R : b2;
        appendBoxBone(verts, inds, posR, QVector3D(0.014f * s, 0.012f * s, 0.005f * s),
                      steelBright, DIVER_MAT_METAL, b0, w0, b1, w1, rb2, w2);
    }

    // Surface-projected upper chest sternum strap & quick-release buckle (sits cleanly above the bust)
    {
        constexpr int STERN_PTS = 11;
        const float yStr = 0.435f;
        std::vector<RibbonNode> sternNodes;
        sternNodes.reserve(STERN_PTS);
        for (int i = 0; i < STERN_PTS; ++i) {
            const float u   = static_cast<float>(i) / static_cast<float>(STERN_PTS - 1);
            const float ang = lerpf(0.31f * kPi, 0.69f * kPi, u);
            sternNodes.push_back(makeSurfaceRibbonNode(yStr, ang, 0.009f, 0.0f, 0.011f, 0.0040f));
        }
        appendSurfaceRibbon(verts, inds, sternNodes, false, strapDark, DIVER_MAT_RUBBER);

        const QVector3D surfMid = evalTorsoBaseSurface(p, yStr, 0.50f * kPi, kStyle);
        const QVector3D nMid    = evalTorsoOutwardNormal(p, yStr, 0.50f * kPi, kStyle);
        uint8_t b0 = 0, b1 = 0, b2 = 0;
        float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
        computeTorsoSkinWeights(p, surfMid, b0, w0, b1, w1, b2, w2);
        appendBoxBone(verts, inds, (surfMid + nMid * 0.013f) * s,
                      QVector3D(0.022f * s, 0.015f * s, 0.007f * s),
                      darkNylon, DIVER_MAT_RUBBER, b0, w0, b1, w1, b2, w2);
    }

    // 5. Left-shoulder corrugated BCD inflator hose routed OVER the trapezius saddle (strictly clear of left deltoid!)
    {
        const float infCrestY = isFemale ? 0.558f : 0.564f;
        const std::array<SurfWP, 6> infCtrl = {{
            {0.445f, -0.34f * kPi, 0.040f, 0.000f}, // Exits upper-left BCD wing
            {0.514f, -0.31f * kPi, 0.024f, 0.006f}, // Back trapezius (well medial of deltoid)
            {infCrestY, 0.00f * kPi, 0.020f, 0.014f}, // High trapezius arch cleanly over left shoulder strap
            {0.508f,  0.32f * kPi, 0.024f, 0.004f}, // Front-left collarbone
            {0.432f,  0.31f * kPi, 0.024f, 0.000f}, // Upper-left chest beside D-ring
            {0.356f,  0.27f * kPi, 0.026f, 0.000f}  // Power-inflator valve end
        }};
        std::vector<TubeNode> infNodes;
        constexpr int INF_SUB = 4;
        const int nInf = static_cast<int>(infCtrl.size());
        infNodes.reserve((nInf - 1) * INF_SUB + 1);

        QVector3D tipSurfU, tipNormal;
        for (int seg = 0; seg < nInf - 1; ++seg) {
            const auto& c0 = infCtrl[std::max(0, seg - 1)];
            const auto& c1 = infCtrl[seg];
            const auto& c2 = infCtrl[seg + 1];
            const auto& c3 = infCtrl[std::min(nInf - 1, seg + 2)];
            const int steps = (seg == nInf - 2) ? (INF_SUB + 1) : INF_SUB;
            for (int k = 0; k < steps; ++k) {
                const float t  = static_cast<float>(k) / static_cast<float>(INF_SUB);
                const float t2 = t * t;
                const float t3 = t2 * t;
                auto cr = [&](float v0, float v1, float v2, float v3) {
                    return 0.5f * ((2.0f * v1)
                                   + (-v0 + v2) * t
                                   + (2.0f * v0 - 5.0f * v1 + 4.0f * v2 - v3) * t2
                                   + (-v0 + 3.0f * v1 - 3.0f * v2 + v3) * t3);
                };
                const float y      = cr(c0.y,      c1.y,      c2.y,      c3.y);
                const float ang    = cr(c0.ang,    c1.ang,    c2.ang,    c3.ang);
                const float lift   = cr(c0.lift,   c1.lift,   c2.lift,   c3.lift);
                const float extraY = cr(c0.extraY, c1.extraY, c2.extraY, c3.extraY);

                const QVector3D surfU = evalTorsoBaseSurface(p, y, ang, kStyle);
                const QVector3D nOut  = evalTorsoOutwardNormal(p, y, ang, kStyle);
                uint8_t b0 = 0, b1 = 0, b2 = 0;
                float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
                computeTorsoSkinWeights(p, surfU, b0, w0, b1, w1, b2, w2);

                const float r = 0.0125f * s;
                const QVector3D ptU = surfU + nOut * lift + QVector3D(0.0f, extraY, 0.0f);
                infNodes.push_back({ptU * s, r, r, b0, w0, b1, w1, b2, w2});
                tipSurfU  = surfU;
                tipNormal = nOut;
            }
        }
        appendSkinnedTube(verts, inds, infNodes, 10, darkNylon, DIVER_MAT_RUBBER);

        // Inflator power-valve nozzle & colored accent button
        const QVector3D tipPos = infNodes.back().pos;
        uint8_t tb0 = 0, tb1 = 0, tb2 = 0;
        float tw0 = 1.0f, tw1 = 0.0f, tw2 = 0.0f;
        computeTorsoSkinWeights(p, tipSurfU, tb0, tw0, tb1, tw1, tb2, tw2);
        appendBoxBone(verts, inds, tipPos + QVector3D(0.0f, -0.018f * s, 0.0f),
                      QVector3D(0.013f * s, 0.022f * s, 0.014f * s),
                      strapDark, DIVER_MAT_RUBBER, tb0, tw0, tb1, tw1, tb2, tw2);
        appendEllipsoid(verts, inds, tipPos + QVector3D(0.0f, -0.015f * s, 0.0f) + tipNormal * (0.014f * s),
                        QVector3D(0.0075f * s, 0.0075f * s, 0.0055f * s),
                        5, 8, p.accentColor, DIVER_MAT_ACCENT, tb0);
    }

    return firstStagePos;
}

// ============================================================================
// SURFACE-PROJECTED SCUBA WEIGHT BELT (6 LEAD BLOCKS & QUICK-RELEASE BUCKLE)
// ============================================================================

void buildWeightBelt(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                     const DiverProportions& p) {
    using namespace HumanMeshUtil;

    constexpr HumanBodyStyle kStyle = HumanBodyStyle::WetsuitDraped;
    const bool isFemale = (p.gender == DiverGender::Female);
    const float s       = p.heightScale;
    const float beltY   = isFemale ? 0.092f : 0.075f;

    const QVector3D beltCol   (0.078f, 0.084f, 0.098f);
    const QVector3D weightCol (0.145f, 0.155f, 0.175f);
    const QVector3D buckleCol (0.72f,  0.76f,  0.82f);

    constexpr int BELT_SEGS = 44;
    std::vector<RibbonNode> bNodes;
    bNodes.reserve(BELT_SEGS);
    for (int i = 0; i < BELT_SEGS; ++i) {
        const float ang = (kTwoPi * static_cast<float>(i)) / static_cast<float>(BELT_SEGS);
        const QVector3D surfU = evalTorsoBaseSurface(p, beltY, ang, kStyle);
        const QVector3D nOut  = evalTorsoOutwardNormal(p, beltY, ang, kStyle);
        RibbonNode rn;
        rn.pos       = (surfU + nOut * 0.0075f) * s;
        rn.nOut      = nOut;
        rn.halfWidth = 0.019f * s;
        rn.halfThick = 0.0055f * s;
        computeTorsoSkinWeights(p, surfU, rn.b0, rn.w0, rn.b1, rn.w1, rn.b2, rn.w2);
        bNodes.push_back(rn);
    }
    appendSurfaceRibbon(verts, inds, bNodes, true, beltCol, DIVER_MAT_RUBBER);

    const float weightAnglesDeg[6] = {52.0f, 8.0f, -42.0f, 128.0f, 172.0f, -138.0f};
    for (float deg : weightAnglesDeg) {
        const float ang = deg * (kPi / 180.0f);
        const QVector3D surfU = evalTorsoBaseSurface(p, beltY, ang, kStyle);
        const QVector3D nOut  = evalTorsoOutwardNormal(p, beltY, ang, kStyle);
        uint8_t b0 = 0, b1 = 0, b2 = 0;
        float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
        computeTorsoSkinWeights(p, surfU, b0, w0, b1, w1, b2, w2);
        appendBoxBone(verts, inds, (surfU + nOut * 0.015f) * s,
                      QVector3D(0.020f * s, 0.023f * s, 0.016f * s),
                      weightCol, DIVER_MAT_RUBBER, b0, w0, b1, w1, b2, w2);
    }

    const QVector3D bSurf = evalTorsoBaseSurface(p, beltY, 0.5f * kPi, kStyle);
    const QVector3D bNorm = evalTorsoOutwardNormal(p, beltY, 0.5f * kPi, kStyle);
    uint8_t b0 = 0, b1 = 0, b2 = 0;
    float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
    computeTorsoSkinWeights(p, bSurf, b0, w0, b1, w1, b2, w2);
    appendBoxBone(verts, inds, (bSurf + bNorm * 0.015f) * s,
                  QVector3D(0.030f * s, 0.024f * s, 0.0085f * s),
                  buckleCol, DIVER_MAT_METAL, b0, w0, b1, w1, b2, w2);
}

// ============================================================================
// WRIST DIVE COMPUTER (LEFT FOREARM)
// ============================================================================

void appendDiveComputer(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                        const DiverProportions& p, const DiverSkeleton& sk) {
    using namespace HumanMeshUtil;

    const bool isFemale = (p.gender == DiverGender::Female);
    const float s = p.heightScale;

    const QVector3D pElbow = sk.bindPos[BONE_FOREARM_L];
    const QVector3D pWrist = sk.bindPos[BONE_HAND_L];
    const QVector3D center = mixVec(pElbow, pWrist, 0.78f);
    const float strapR     = (isFemale ? 0.033f : 0.042f) * s;

    const QVector3D darkRubber(0.075f, 0.082f, 0.095f);
    const QVector3D screenCol (0.06f,  0.26f,  0.34f);

    std::vector<TubeNode> sNodes;
    constexpr int SEGS = 16;
    sNodes.reserve(SEGS + 1);
    for (int i = 0; i <= SEGS; ++i) {
        const float a = (kTwoPi * static_cast<float>(i % SEGS)) / static_cast<float>(SEGS);
        const QVector3D pt = center + QVector3D(std::cos(a) * strapR, 0.0f, std::sin(a) * strapR * 1.08f);
        sNodes.push_back({pt, 0.004f * s, 0.009f * s, BONE_FOREARM_L, 0.75f, BONE_HAND_L, 0.25f});
    }
    appendSkinnedTube(verts, inds, sNodes, 6, darkRubber, DIVER_MAT_RUBBER);

    const QVector3D faceCenter = center + QVector3D(strapR + 0.004f * s, 0.0f, 0.0f);
    appendBoxBone(verts, inds, faceCenter,
                  QVector3D(0.007f * s, 0.022f * s, 0.020f * s),
                  darkRubber, DIVER_MAT_RUBBER, BONE_FOREARM_L, 0.75f, BONE_HAND_L, 0.25f);
    appendBoxBone(verts, inds, faceCenter + QVector3D(0.005f * s, 0.0f, 0.0f),
                  QVector3D(0.003f * s, 0.017f * s, 0.015f * s),
                  screenCol, DIVER_MAT_GLASS, BONE_FOREARM_L, 0.75f, BONE_HAND_L, 0.25f);
}

// ============================================================================
// PROFILED SCUBA FINS (FOOT POCKET, HEEL STRAP, FLEX BLADE & SIDE RAILS)
// ============================================================================

void buildProfiledFin(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                      const DiverProportions& p, const DiverSkeleton& sk, int sideIdx) {
    using namespace HumanMeshUtil;

    const float s = p.heightScale;
    const uint8_t bFoot   = static_cast<uint8_t>((sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R);
    const uint8_t bFinMid = static_cast<uint8_t>((sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R);
    const uint8_t bFinTip = static_cast<uint8_t>((sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R);

    const QVector3D pFoot   = sk.bindPos[bFoot];
    const QVector3D pMid    = sk.bindPos[bFinMid];
    const QVector3D pTip    = sk.bindPos[bFinTip];
    const QVector3D finDir  = (pTip - pMid).normalized();
    const QVector3D pEnd    = pTip + finDir * (0.165f * s);
    const QVector3D rightAx(1.0f, 0.0f, 0.0f);
    const QVector3D thickAx = QVector3D::crossProduct(rightAx, finDir).normalized();

    const QVector3D rubberCol(0.075f, 0.082f, 0.098f);

    appendSkinnedLimb(verts, inds,
                      pFoot + QVector3D(0.0f, 0.020f * s, -0.010f * s),
                      pMid  + finDir * (0.020f * s),
                      0.047f * s, 0.056f * s, 0.068f * s, 0.018f * s,
                      5, 14, rubberCol, DIVER_MAT_RUBBER, bFoot, bFinMid, 0.45f, 0.92f);

    std::vector<TubeNode> heelStrap;
    constexpr int HS_PTS = 11;
    heelStrap.reserve(HS_PTS);
    for (int i = 0; i < HS_PTS; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(HS_PTS - 1);
        const float ang = lerpf(-0.48f * kPi, 0.48f * kPi, u);
        const QVector3D off(std::sin(ang) * 0.052f * s,
                            (0.015f - 0.025f * std::cos(ang)) * s,
                            (-0.065f * std::cos(ang) - 0.005f) * s);
        heelStrap.push_back({pFoot + off, 0.005f * s, 0.011f * s, bFoot, 1.0f, bFoot, 0.0f});
    }
    appendSkinnedTube(verts, inds, heelStrap, 6, rubberCol, DIVER_MAT_RUBBER);
    for (float bs : {1.0f, -1.0f}) {
        appendBoxBone(verts, inds, pFoot + QVector3D(bs * 0.052f * s, 0.005f * s, -0.010f * s),
                      QVector3D(0.007f * s, 0.014f * s, 0.014f * s),
                      p.accentColor, DIVER_MAT_ACCENT, bFoot);
    }

    auto finWeights = [&](float v, uint8_t& b0, float& w0, uint8_t& b1, float& w1) {
        if (v < 0.25f) {
            const float wm = smoothstepf(0.0f, 0.25f, v);
            b0 = bFoot;   w0 = 1.0f - wm;
            b1 = bFinMid; w1 = wm;
        } else if (v < 0.78f) {
            const float wt = smoothstepf(0.25f, 0.78f, v);
            b0 = bFinMid; w0 = 1.0f - wt;
            b1 = bFinTip; w1 = wt;
        } else {
            b0 = bFinTip; w0 = 1.0f;
            b1 = bFinTip; w1 = 0.0f;
        }
    };

    auto bladeCenter = [&](float v) -> QVector3D {
        return mixVec(pMid - finDir * (0.03f * s), pEnd, v);
    };
    auto bladeHalfWidth = [&](float v) -> float {
        return lerpf(0.064f, 0.116f, std::pow(clampf(v, 0.0f, 1.0f), 0.78f)) * s;
    };

    constexpr int B_ROWS = 12;
    constexpr int B_COLS = 10;
    const uint32_t topBase = static_cast<uint32_t>(verts.size());
    const int rowStride = B_COLS + 1;

    for (int face = 0; face < 2; ++face) {
        const float fSign = (face == 0) ? 1.0f : -1.0f;
        for (int r = 0; r <= B_ROWS; ++r) {
            const float v = static_cast<float>(r) / static_cast<float>(B_ROWS);
            const QVector3D cPos = bladeCenter(v);
            const float hw = bladeHalfWidth(v);
            const float halfT = lerpf(0.0085f, 0.0038f, v) * s;
            const QVector3D col = mixVec(p.accentColor, p.accentBright, smoothstepf(0.35f, 1.0f, v));

            uint8_t b0 = bFinMid, b1 = bFinTip;
            float w0 = 1.0f, w1 = 0.0f;
            finWeights(v, b0, w0, b1, w1);

            for (int c = 0; c <= B_COLS; ++c) {
                const float u = (static_cast<float>(c) / static_cast<float>(B_COLS)) * 2.0f - 1.0f;
                const float tipNotch = (1.0f - u * u) * smoothstepf(0.70f, 1.0f, v) * (0.042f * s);
                const float camber   = (1.0f - u * u) * 0.004f * s;
                const QVector3D pt   = cPos + rightAx * (u * hw) - finDir * tipNotch
                                     + thickAx * (fSign * halfT + camber);
                verts.push_back(makeVertex4(pt, thickAx * fSign, col, DIVER_MAT_ACCENT, b0, w0, b1, w1));
            }
        }
    }

    const uint32_t botBase = topBase + static_cast<uint32_t>((B_ROWS + 1) * rowStride);
    for (int r = 0; r < B_ROWS; ++r) {
        for (int c = 0; c < B_COLS; ++c) {
            const uint32_t t00 = topBase + static_cast<uint32_t>(r * rowStride + c);
            const uint32_t t10 = t00 + 1;
            const uint32_t t01 = t00 + rowStride;
            const uint32_t t11 = t01 + 1;
            emitTriCCW(verts, inds, t00, t01, t10);
            emitTriCCW(verts, inds, t10, t01, t11);

            const uint32_t b00 = botBase + static_cast<uint32_t>(r * rowStride + c);
            const uint32_t b10 = b00 + 1;
            const uint32_t b01 = b00 + rowStride;
            const uint32_t b11 = b01 + 1;
            emitTriCCW(verts, inds, b00, b10, b01);
            emitTriCCW(verts, inds, b10, b11, b01);
        }
    }
    for (int c = 0; c < B_COLS; ++c) {
        const uint32_t t0 = topBase + static_cast<uint32_t>(B_ROWS * rowStride + c);
        const uint32_t b0 = botBase + static_cast<uint32_t>(B_ROWS * rowStride + c);
        emitTriCCW(verts, inds, t0, b0, t0 + 1);
        emitTriCCW(verts, inds, t0 + 1, b0, b0 + 1);
    }

    for (float rSide : {1.0f, -1.0f}) {
        std::vector<TubeNode> railNodes;
        railNodes.reserve(B_ROWS + 1);
        for (int r = 0; r <= B_ROWS; ++r) {
            const float v = static_cast<float>(r) / static_cast<float>(B_ROWS);
            const QVector3D cPos = bladeCenter(v);
            const float hw = bladeHalfWidth(v);
            const float rx = lerpf(0.015f, 0.0085f, v) * s;
            const float rz = lerpf(0.014f, 0.0065f, v) * s;

            uint8_t b0 = bFinMid, b1 = bFinTip;
            float w0 = 1.0f, w1 = 0.0f;
            finWeights(v, b0, w0, b1, w1);

            railNodes.push_back({cPos + rightAx * (rSide * hw), rx, rz, b0, w0, b1, w1});
        }
        appendSkinnedTube(verts, inds, railNodes, 8, rubberCol, DIVER_MAT_RUBBER);
    }
}
} // namespace

// ============================================================================
// MAIN SCUBA DIVER MESH GENERATOR (WETSUIT BODY + FULL DIVING EQUIPMENT)
// ============================================================================

DiverMeshData DiverMeshGenerator::generate(DiverGender gender) {
    DiverMeshData mesh;
    mesh.gender   = gender;
    mesh.props    = DiverProportions::forGender(gender);
    mesh.skeleton = DiverSkeleton::build(mesh.props);

    const auto& p  = mesh.props;
    const auto& sk = mesh.skeleton;

    auto& V = mesh.vertices;
    auto& I = mesh.indices;
    V.reserve(24000);
    I.reserve(84000);

    // 1. Base human body draped in elastic neoprene wetsuit (torso, legs, hood, arms & 5-finger hands)
    HumanMeshGenerator::buildBaseBody(V, I, p, sk, HumanBodyStyle::WetsuitDraped);

    // 2. Twin scuba tanks, manifold, wing BCD, trapezius-routed harness & left-shoulder inflator hose
    const QVector3D firstStagePos = buildScubaTanksAndBCD(V, I, p, sk);

    // 3. Surface-projected scuba weight belt with 6 lead blocks & quick-release buckle
    buildWeightBelt(V, I, p);

    // 4. Curved scuba mask clear of forehead, flat 2nd-stage regulator & right-shoulder air hose
    buildMaskAndRegulator(V, I, p, sk, firstStagePos);

    // 5. Left-wrist dive computer
    appendDiveComputer(V, I, p, sk);

    // 6. Profiled hydrodynamic scuba fins with heel straps & raised rubber side rails
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        buildProfiledFin(V, I, p, sk, sideIdx);
    }

    return mesh;
}
