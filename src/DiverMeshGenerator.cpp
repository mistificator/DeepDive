#include "DiverModel.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

inline float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

inline float smoothstepf(float edge0, float edge1, float x) {
    const float t = clampf((x - edge0) / std::max(1e-5f, edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline DiverVertex makeVertex(const QVector3D& pos, const QVector3D& norm,
                              const QVector3D& col, float matId,
                              uint8_t b0, float w0,
                              uint8_t b1 = 0, float w1 = 0.0f) {
    DiverVertex v;
    v.pos        = pos;
    v.normal     = norm.lengthSquared() > 1e-8f ? norm.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    v.color      = col;
    v.materialId = matId;
    const float sum = w0 + w1;
    const float inv = (sum > 1e-5f) ? (1.0f / sum) : 1.0f;
    v.boneIds[0]     = b0;
    v.boneIds[1]     = b1;
    v.boneWeights[0] = w0 * inv;
    v.boneWeights[1] = w1 * inv;
    return v;
}

// Appends an ellipsoid rigidly bound to a single bone
void appendEllipsoid(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                     const QVector3D& center, const QVector3D& radii,
                     int stacks, int slices,
                     const QVector3D& col, float matId, uint8_t boneId) {
    const uint32_t base = static_cast<uint32_t>(verts.size());
    for (int i = 0; i <= stacks; ++i) {
        const float phi = -0.5f * kPi + kPi * static_cast<float>(i) / stacks;
        const float cp  = std::cos(phi);
        const float sp  = std::sin(phi);
        for (int j = 0; j <= slices; ++j) {
            const float th = kTwoPi * static_cast<float>(j) / slices;
            const float ct = std::cos(th);
            const float st = std::sin(th);
            const QVector3D unit(cp * ct, sp, cp * st);
            const QVector3D p(center.x() + unit.x() * radii.x(),
                              center.y() + unit.y() * radii.y(),
                              center.z() + unit.z() * radii.z());
            const QVector3D n(unit.x() / std::max(radii.x(), 1e-4f),
                              unit.y() / std::max(radii.y(), 1e-4f),
                              unit.z() / std::max(radii.z(), 1e-4f));
            verts.push_back(makeVertex(p, n, col, matId, boneId, 1.0f));
        }
    }
    const int stride = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const uint32_t i00 = base + i * stride + j;
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = i00 + stride;
            const uint32_t i11 = i01 + 1;
            inds.push_back(i00); inds.push_back(i10); inds.push_back(i01);
            inds.push_back(i10); inds.push_back(i11); inds.push_back(i01);
        }
    }
}

// Appends a tapered capsule between pA and pB with smooth 2-bone skinning blend
void appendSkinnedLimb(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                       const QVector3D& pA, const QVector3D& pB,
                       float rxA, float rzA, float rxB, float rzB,
                       int rings, int segs,
                       const QVector3D& col, float matId,
                       uint8_t boneA, uint8_t boneB,
                       float blendStart = 0.65f, float blendEnd = 1.0f) {
    QVector3D axis = pB - pA;
    const float len = axis.length();
    if (len < 1e-5f) return;
    axis /= len;

    QVector3D ref = (std::abs(axis.x()) < 0.85f) ? QVector3D(1.0f, 0.0f, 0.0f) : QVector3D(0.0f, 0.0f, 1.0f);
    QVector3D sideZ = QVector3D::crossProduct(ref, axis).normalized();
    QVector3D sideX = QVector3D::crossProduct(axis, sideZ).normalized();

    const uint32_t base = static_cast<uint32_t>(verts.size());
    const int totalRings = rings + 2; // +2 end caps
    for (int i = 0; i <= totalRings; ++i) {
        float t = 0.0f;
        float capScale = 1.0f;
        QVector3D capAxisOffset(0.0f, 0.0f, 0.0f);
        if (i == 0) {
            t = 0.0f;
            capScale = 0.01f;
            capAxisOffset = -axis * (0.45f * std::min(rxA, rzA));
        } else if (i == totalRings) {
            t = 1.0f;
            capScale = 0.01f;
            capAxisOffset = axis * (0.45f * std::min(rxB, rzB));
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
            verts.push_back(makeVertex(center + offset, norm, col, matId, boneA, wA, boneB, wB));
        }
    }

    const int stride = segs + 1;
    for (int i = 0; i < totalRings; ++i) {
        for (int j = 0; j < segs; ++j) {
            const uint32_t i00 = base + i * stride + j;
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = i00 + stride;
            const uint32_t i11 = i01 + 1;
            inds.push_back(i00); inds.push_back(i01); inds.push_back(i10);
            inds.push_back(i10); inds.push_back(i01); inds.push_back(i11);
        }
    }
}

// Appends a rounded box rigidly bound to a bone (used for fins, mask, BCD, tanks)
void appendBoxBone(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                   const QVector3D& center, const QVector3D& halfExt,
                   const QVector3D& col, float matId,
                   uint8_t b0, float w0 = 1.0f, uint8_t b1 = 0, float w1 = 0.0f) {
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
        verts.push_back(makeVertex(fc - du - dv, f.n, col, matId, b0, w0, b1, w1));
        verts.push_back(makeVertex(fc + du - dv, f.n, col, matId, b0, w0, b1, w1));
        verts.push_back(makeVertex(fc + du + dv, f.n, col, matId, b0, w0, b1, w1));
        verts.push_back(makeVertex(fc - du + dv, f.n, col, matId, b0, w0, b1, w1));
        inds.push_back(base + 0); inds.push_back(base + 1); inds.push_back(base + 2);
        inds.push_back(base + 0); inds.push_back(base + 2); inds.push_back(base + 3);
    }
}
} // namespace

DiverSkeleton DiverSkeleton::build(const DiverProportions& p) {
    DiverSkeleton sk{};
    const float s = p.heightScale;

    auto setBone = [&](int idx, int parent, const QVector3D& posUnscaled) {
        sk.parents[idx] = parent;
        sk.bindPos[idx] = posUnscaled * s;
    };

    // Core spine & head (Pelvis at origin)
    setBone(BONE_PELVIS,      -1,               QVector3D(0.0f,  0.00f,  0.00f));
    setBone(BONE_SPINE_LOWER, BONE_PELVIS,      QVector3D(0.0f,  0.14f,  0.00f));
    setBone(BONE_SPINE_UPPER, BONE_SPINE_LOWER, QVector3D(0.0f,  0.29f, -0.01f));
    setBone(BONE_CHEST,       BONE_SPINE_UPPER, QVector3D(0.0f,  0.44f,  0.00f));
    setBone(BONE_NECK,        BONE_CHEST,       QVector3D(0.0f,  0.56f,  0.01f));
    setBone(BONE_HEAD,        BONE_NECK,        QVector3D(0.0f,  0.66f,  0.02f));

    // Arms & 5 fingers on each hand
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f; // +1 Left (+X), -1 Right (-X)
        const int clav   = (sideIdx == 0) ? BONE_CLAVICLE_L  : BONE_CLAVICLE_R;
        const int uArm   = (sideIdx == 0) ? BONE_UPPER_ARM_L : BONE_UPPER_ARM_R;
        const int fArm   = (sideIdx == 0) ? BONE_FOREARM_L   : BONE_FOREARM_R;
        const int hand   = (sideIdx == 0) ? BONE_HAND_L      : BONE_HAND_R;
        const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L   : BONE_THUMB_1_R;

        const float sx = side * p.shoulderHalfWidth;
        const float armX = sx + side * 0.025f;

        setBone(clav, BONE_CHEST, QVector3D(side * 0.06f, 0.50f,  0.00f));
        setBone(uArm, clav,       QVector3D(sx,           0.49f, -0.01f));
        setBone(fArm, uArm,       QVector3D(armX,         0.20f, -0.01f));
        setBone(hand, fArm,       QVector3D(armX,        -0.06f,  0.01f));

        // 5 fingers: thumb at front (+Z), index -> pinky lined along +Z -> -Z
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

    // Legs & 2-segment flexible scuba fins
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        const int thigh  = (sideIdx == 0) ? BONE_THIGH_L   : BONE_THIGH_R;
        const int shin   = (sideIdx == 0) ? BONE_SHIN_L    : BONE_SHIN_R;
        const int foot   = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        const float hx = side * p.hipHalfWidth;
        setBone(thigh,  BONE_PELVIS, QVector3D(hx, -0.05f, 0.00f));
        setBone(shin,   thigh,       QVector3D(hx, -0.48f, 0.01f));
        setBone(foot,   shin,        QVector3D(hx, -0.90f, 0.00f));
        setBone(finMid, foot,        QVector3D(hx, -1.16f, 0.06f));
        setBone(finTip, finMid,      QVector3D(hx, -1.42f, 0.10f));
    }

    // Compute local bind offsets and inverse bind matrices
    for (int i = 0; i < DIVER_BONE_COUNT; ++i) {
        const int par = sk.parents[i];
        sk.localBindOffset[i] = (par < 0) ? sk.bindPos[i] : (sk.bindPos[i] - sk.bindPos[par]);
        sk.invBindMatrices[i].setToIdentity();
        sk.invBindMatrices[i].translate(-sk.bindPos[i]);
    }

    sk.regulatorLocalPos = QVector3D(0.0f, -0.045f, 0.135f) * s;
    sk.tankValveLocalPos = QVector3D(0.0f,  0.12f, -0.23f) * s;
    return sk;
}

DiverMeshData DiverMeshGenerator::generate(DiverGender gender) {
    DiverMeshData mesh;
    mesh.gender   = gender;
    mesh.props    = DiverProportions::forGender(gender);
    mesh.skeleton = DiverSkeleton::build(mesh.props);

    const auto& p  = mesh.props;
    const auto& sk = mesh.skeleton;
    const float s  = p.heightScale;

    auto& V = mesh.vertices;
    auto& I = mesh.indices;
    V.reserve(6000);
    I.reserve(18000);

    // --- 1. Stage 1 Articulated Torso (shows clear Male/Female silhouette immediately) ---
    appendSkinnedLimb(V, I, sk.bindPos[BONE_PELVIS] + QVector3D(0, -0.06f * s, 0),
                      sk.bindPos[BONE_SPINE_LOWER],
                      p.pelvisRadiusX * s, p.pelvisRadiusZ * s,
                      p.waistRadiusX * s,  p.waistRadiusZ * s,
                      6, 16, p.suitBaseColor, DIVER_MAT_NEOPRENE, BONE_PELVIS, BONE_SPINE_LOWER, 0.25f, 0.90f);

    appendSkinnedLimb(V, I, sk.bindPos[BONE_SPINE_LOWER], sk.bindPos[BONE_SPINE_UPPER],
                      p.waistRadiusX * s, p.waistRadiusZ * s,
                      (p.waistRadiusX * 0.35f + p.chestRadiusX * 0.65f) * s,
                      (p.waistRadiusZ * 0.35f + p.chestRadiusZ * 0.65f) * s,
                      6, 16, p.suitPanelColor, DIVER_MAT_NEOPRENE, BONE_SPINE_LOWER, BONE_SPINE_UPPER, 0.25f, 0.90f);

    appendSkinnedLimb(V, I, sk.bindPos[BONE_SPINE_UPPER], sk.bindPos[BONE_CHEST] + QVector3D(0, 0.08f * s, 0),
                      (p.waistRadiusX * 0.35f + p.chestRadiusX * 0.65f) * s,
                      (p.waistRadiusZ * 0.35f + p.chestRadiusZ * 0.65f) * s,
                      p.chestRadiusX * s, p.chestRadiusZ * s,
                      6, 16, p.suitBaseColor, DIVER_MAT_NEOPRENE, BONE_SPINE_UPPER, BONE_CHEST, 0.20f, 0.85f);

    // Side accent stripes along torso
    for (float side : {1.0f, -1.0f}) {
        appendSkinnedLimb(V, I,
                          sk.bindPos[BONE_PELVIS] + QVector3D(side * p.pelvisRadiusX * 0.90f * s, 0.0f, 0.0f),
                          sk.bindPos[BONE_CHEST]  + QVector3D(side * p.chestRadiusX * 0.90f * s,  0.02f * s, 0.0f),
                          0.026f * s, 0.042f * s, 0.028f * s, 0.046f * s,
                          6, 10, p.accentColor, DIVER_MAT_ACCENT, BONE_SPINE_LOWER, BONE_CHEST, 0.35f, 0.75f);
    }

    // Glutes (more voluminous & sculpted on female)
    for (float side : {1.0f, -1.0f}) {
        const float gx = side * (p.gluteWidth * 0.48f) * s;
        const float gy = -0.025f * s;
        const float gz = -(p.pelvisRadiusZ * 0.62f + p.gluteDepth * 0.55f) * s;
        const QVector3D gRad(p.gluteWidth * 0.56f * s,
                             (p.gender == DiverGender::Female ? 0.118f : 0.095f) * s,
                             (0.068f + p.gluteDepth * 0.65f) * s);
        appendEllipsoid(V, I, sk.bindPos[BONE_PELVIS] + QVector3D(gx, gy, gz),
                        gRad, 8, 12, p.suitBaseColor, DIVER_MAT_NEOPRENE, BONE_PELVIS);
    }

    // Female bust (Stage 1 placeholder volume; seamlessly lofted in Stage 2)
    if (p.breastVolume > 0.05f) {
        for (float side : {1.0f, -1.0f}) {
            const QVector3D bCenter = sk.bindPos[BONE_CHEST]
                                      + QVector3D(side * 0.072f * s, -0.055f * s, (p.chestRadiusZ * 0.72f + 0.045f) * s);
            const QVector3D bRad(0.072f * s, 0.068f * s, 0.072f * s);
            appendEllipsoid(V, I, bCenter, bRad, 8, 12, p.suitBaseColor, DIVER_MAT_NEOPRENE, BONE_CHEST);
        }
    }

    // --- 2. Neck, Head, Diving Mask & Regulator ---
    appendSkinnedLimb(V, I, sk.bindPos[BONE_CHEST] + QVector3D(0, 0.06f * s, 0),
                      sk.bindPos[BONE_HEAD],
                      0.062f * s, 0.060f * s, 0.056f * s, 0.056f * s,
                      4, 12, p.suitBaseColor, DIVER_MAT_NEOPRENE, BONE_NECK, BONE_HEAD, 0.35f, 0.85f);

    const QVector3D headC = sk.bindPos[BONE_HEAD] + QVector3D(0.0f, 0.04f * s, 0.0f);
    appendEllipsoid(V, I, headC, QVector3D(p.headRadius * 0.94f, p.headRadius * 1.14f, p.headRadius * 1.04f) * s,
                    10, 16, p.suitBaseColor, DIVER_MAT_NEOPRENE, BONE_HEAD);

    // Colored mask rim + glossy glass visor + regulator mouthpiece
    const QVector3D maskC = sk.bindPos[BONE_HEAD] + QVector3D(0.0f, 0.045f * s, p.headRadius * 0.92f * s);
    appendBoxBone(V, I, maskC, QVector3D(0.088f, 0.044f, 0.022f) * s, p.accentColor, DIVER_MAT_ACCENT, BONE_HEAD);
    appendBoxBone(V, I, maskC + QVector3D(0.0f, 0.0f, 0.014f * s),
                  QVector3D(0.076f, 0.034f, 0.012f) * s, QVector3D(0.08f, 0.22f, 0.30f), DIVER_MAT_GLASS, BONE_HEAD);
    appendEllipsoid(V, I, sk.bindPos[BONE_HEAD] + sk.regulatorLocalPos,
                    QVector3D(0.032f, 0.026f, 0.028f) * s, 6, 10, QVector3D(0.12f, 0.13f, 0.15f), DIVER_MAT_RUBBER, BONE_HEAD);

    // --- 3. Twin Scuba Tanks & BCD Harness (rigidly bound to BONE_CHEST) ---
    appendBoxBone(V, I, sk.bindPos[BONE_CHEST] + QVector3D(0.0f, -0.06f * s, -(p.chestRadiusZ + 0.03f) * s),
                  QVector3D(p.chestRadiusX * 0.74f, 0.19f, 0.032f) * s, p.bcdColor, DIVER_MAT_RUBBER, BONE_CHEST);
    for (float side : {1.0f, -1.0f}) {
        const QVector3D tBot = sk.bindPos[BONE_CHEST] + QVector3D(side * 0.082f * s, -0.34f * s, -(p.chestRadiusZ + 0.115f) * s);
        const QVector3D tTop = sk.bindPos[BONE_CHEST] + QVector3D(side * 0.082f * s,  0.10f * s, -(p.chestRadiusZ + 0.115f) * s);
        appendSkinnedLimb(V, I, tBot, tTop, 0.072f * s, 0.072f * s, 0.072f * s, 0.072f * s,
                          6, 14, p.tankColor, DIVER_MAT_METAL, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
        // Colored tank band & metallic valve
        appendSkinnedLimb(V, I, tBot + QVector3D(0, 0.32f * s, 0), tBot + QVector3D(0, 0.38f * s, 0),
                          0.076f * s, 0.076f * s, 0.076f * s, 0.076f * s,
                          2, 14, p.accentColor, DIVER_MAT_ACCENT, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
        appendEllipsoid(V, I, tTop + QVector3D(0, 0.045f * s, 0),
                        QVector3D(0.022f, 0.032f, 0.022f) * s, 5, 8, QVector3D(0.42f, 0.46f, 0.50f), DIVER_MAT_METAL, BONE_CHEST);
    }

    // --- 4. Arms, Hands & 5 Articulated Fingers ---
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        const int uArm   = (sideIdx == 0) ? BONE_UPPER_ARM_L : BONE_UPPER_ARM_R;
        const int fArm   = (sideIdx == 0) ? BONE_FOREARM_L   : BONE_FOREARM_R;
        const int hand   = (sideIdx == 0) ? BONE_HAND_L      : BONE_HAND_R;
        const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L   : BONE_THUMB_1_R;

        // Shoulder cap (accent panel)
        appendEllipsoid(V, I, sk.bindPos[uArm],
                        QVector3D(p.upperArmRadius * 1.18f, p.upperArmRadius * 1.12f, p.upperArmRadius * 1.15f) * s,
                        6, 10, p.accentColor, DIVER_MAT_ACCENT, static_cast<uint8_t>(uArm));

        appendSkinnedLimb(V, I, sk.bindPos[uArm], sk.bindPos[fArm],
                          p.upperArmRadius * s, p.upperArmRadius * s,
                          p.forearmRadius * 1.06f * s, p.forearmRadius * 1.06f * s,
                          6, 12, p.suitBaseColor, DIVER_MAT_NEOPRENE,
                          static_cast<uint8_t>(uArm), static_cast<uint8_t>(fArm), 0.70f, 1.0f);

        appendSkinnedLimb(V, I, sk.bindPos[fArm], sk.bindPos[hand],
                          p.forearmRadius * s, p.forearmRadius * s,
                          p.forearmRadius * 0.76f * s, p.forearmRadius * 0.72f * s,
                          6, 12, p.suitPanelColor, DIVER_MAT_NEOPRENE,
                          static_cast<uint8_t>(fArm), static_cast<uint8_t>(hand), 0.72f, 1.0f);

        // Palm in diving glove
        const QVector3D palmC = sk.bindPos[hand] + QVector3D(0.0f, -0.044f * s, 0.0f);
        appendBoxBone(V, I, palmC, QVector3D(0.018f, 0.044f, 0.042f) * s,
                      p.suitBaseColor, DIVER_MAT_NEOPRENE, static_cast<uint8_t>(hand));

        // 5 fingers (3 phalanges each)
        const float tipLens[5] = {0.018f, 0.018f, 0.019f, 0.018f, 0.016f};
        const float fRads[5]   = {0.0105f, 0.0088f, 0.0092f, 0.0086f, 0.0076f};
        for (int f = 0; f < 5; ++f) {
            const int b0 = thumb1 + f * 3;
            const QVector3D j0 = sk.bindPos[b0 + 0];
            const QVector3D j1 = sk.bindPos[b0 + 1];
            const QVector3D j2 = sk.bindPos[b0 + 2];
            const QVector3D dir = (j2 - j1).normalized();
            const QVector3D tip = j2 + dir * (tipLens[f] * s);
            const float r = fRads[f] * s;

            appendSkinnedLimb(V, I, j0, j1, r, r, r * 0.92f, r * 0.92f, 2, 7,
                              p.suitBaseColor, DIVER_MAT_NEOPRENE,
                              static_cast<uint8_t>(b0), static_cast<uint8_t>(b0 + 1), 0.72f, 1.0f);
            appendSkinnedLimb(V, I, j1, j2, r * 0.92f, r * 0.92f, r * 0.82f, r * 0.82f, 2, 7,
                              p.suitBaseColor, DIVER_MAT_NEOPRENE,
                              static_cast<uint8_t>(b0 + 1), static_cast<uint8_t>(b0 + 2), 0.72f, 1.0f);
            appendSkinnedLimb(V, I, j2, tip, r * 0.82f, r * 0.82f, r * 0.58f, r * 0.58f, 2, 7,
                              p.accentColor, DIVER_MAT_ACCENT,
                              static_cast<uint8_t>(b0 + 2), static_cast<uint8_t>(b0 + 2), 1.0f, 1.0f);
        }
        (void)side;
    }

    // --- 5. Legs & Flexible Diving Fins ---
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const int thigh  = (sideIdx == 0) ? BONE_THIGH_L   : BONE_THIGH_R;
        const int shin   = (sideIdx == 0) ? BONE_SHIN_L    : BONE_SHIN_R;
        const int foot   = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        appendSkinnedLimb(V, I, sk.bindPos[thigh], sk.bindPos[shin],
                          p.thighRadius * s, p.thighRadius * 1.04f * s,
                          p.calfRadius * 1.10f * s, p.calfRadius * 1.12f * s,
                          8, 14, p.suitBaseColor, DIVER_MAT_NEOPRENE,
                          static_cast<uint8_t>(thigh), static_cast<uint8_t>(shin), 0.72f, 1.0f);

        appendSkinnedLimb(V, I, sk.bindPos[shin], sk.bindPos[foot],
                          p.calfRadius * 1.08f * s, p.calfRadius * 1.12f * s,
                          0.040f * s, 0.044f * s,
                          8, 14, p.suitPanelColor, DIVER_MAT_NEOPRENE,
                          static_cast<uint8_t>(shin), static_cast<uint8_t>(foot), 0.74f, 1.0f);

        // Foot bootie
        appendSkinnedLimb(V, I, sk.bindPos[foot], sk.bindPos[finMid],
                          0.045f * s, 0.052f * s, 0.068f * s, 0.018f * s,
                          4, 10, p.bcdColor, DIVER_MAT_RUBBER,
                          static_cast<uint8_t>(foot), static_cast<uint8_t>(finMid), 0.45f, 0.95f);

        // Flexible fin blade (colored accent + flexible tip)
        appendSkinnedLimb(V, I, sk.bindPos[finMid], sk.bindPos[finTip],
                          0.078f * s, 0.014f * s, 0.112f * s, 0.008f * s,
                          5, 10, p.accentColor, DIVER_MAT_RUBBER,
                          static_cast<uint8_t>(finMid), static_cast<uint8_t>(finTip), 0.20f, 0.90f);

        const QVector3D finEnd = sk.bindPos[finTip] + (sk.bindPos[finTip] - sk.bindPos[finMid]) * 0.55f;
        appendSkinnedLimb(V, I, sk.bindPos[finTip], finEnd,
                          0.112f * s, 0.008f * s, 0.118f * s, 0.005f * s,
                          3, 10, p.accentBright, DIVER_MAT_RUBBER,
                          static_cast<uint8_t>(finTip), static_cast<uint8_t>(finTip), 1.0f, 1.0f);
    }

    return mesh;
}
