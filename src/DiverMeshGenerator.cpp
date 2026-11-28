#include "DiverModel.h"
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

// C1-continuous raised-cosine bell (zero slope at both crest and perimeter — no shelf/implant rim)
inline float smoothBell(float distSq) {
    if (distSq >= 1.0f) return 0.0f;
    const float d = std::sqrt(std::max(0.0f, distSq));
    return 0.5f * (1.0f + std::cos(kPi * d));
}

// Broad rounded dome for sculpted chest contour
inline float roundDome(float distSq) {
    if (distSq >= 1.0f) return 0.0f;
    const float t = 1.0f - distSq;
    return std::pow(t, 0.72f) * smoothstepf(0.0f, 0.45f, t);
}

// Guaranteed outward CCW triangle winding verified against vertex normals
inline void emitTriCCW(const std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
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

inline DiverVertex makeVertex4(const QVector3D& pos, const QVector3D& norm,
                               const QVector3D& col, float matId,
                               uint8_t b0, float w0,
                               uint8_t b1 = 0, float w1 = 0.0f,
                               uint8_t b2 = 0, float w2 = 0.0f,
                               uint8_t b3 = 0, float w3 = 0.0f) {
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

// Appends an ellipsoid rigidly bound to a single bone (CCW outward guaranteed)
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

// Appends a tapered capsule between pA and pB with smooth 2-bone skinning blend (CCW outward)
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

// Appends a flat-capped disc/cylinder aligned along the Z axis (for 2nd-stage regulator housing)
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

struct TubeNode {
    QVector3D pos;
    float     rx;
    float     ry;
    uint8_t   b0;
    float     w0;
    uint8_t   b1;
    float     w1;
};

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
            const QVector3D off = u * (ca * nd.rx) + v * (sa * nd.ry);
            const QVector3D norm = (u * (ca / std::max(nd.rx, 1e-4f)) + v * (sa / std::max(nd.ry, 1e-4f))).normalized();
            verts.push_back(makeVertex4(nd.pos + off, norm, col, matId, nd.b0, nd.w0, nd.b1, nd.w1));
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
        verts.push_back(makeVertex4(fc - du - dv, f.n, col, matId, b0, w0, b1, w1));
        verts.push_back(makeVertex4(fc + du - dv, f.n, col, matId, b0, w0, b1, w1));
        verts.push_back(makeVertex4(fc + du + dv, f.n, col, matId, b0, w0, b1, w1));
        verts.push_back(makeVertex4(fc - du + dv, f.n, col, matId, b0, w0, b1, w1));
        emitTriCCW(verts, inds, base + 0, base + 1, base + 2);
        emitTriCCW(verts, inds, base + 0, base + 2, base + 3);
    }
}

// ============================================================================
// HIGH-RESOLUTION UNIFIED WELDED TORSO + PELVIS + CROTCH + BOTH LEGS MESH
// Natural athletic S-curve: lumbar -> smooth rounded glutes -> upper hamstrings
// ============================================================================

void buildUnifiedBodyAndLegs(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                             const DiverProportions& p, const DiverSkeleton& sk) {
    const bool isFemale = (p.gender == DiverGender::Female);
    const float s       = p.heightScale;
    const float ySplit  = isFemale ? -0.135f : -0.115f;

    constexpr int TORSO_RINGS = 56;
    constexpr int TORSO_SEGS  = 64; // c=0(+X L), 16(+Z F), 32(-X R), 48(-Z B)
    constexpr int LEG_RINGS   = 28;
    constexpr int LEG_SEGS    = 40; // Outer 32 edges weld 1:1 with half of torso ring; inner 8 form crotch arch

    static constexpr std::array<Knot, 9> kFemaleLegRxOut = {{
        {0.00f, 0.106f}, {0.10f, 0.104f}, {0.25f, 0.092f}, {0.42f, 0.068f},
        {0.50f, 0.060f}, {0.64f, 0.062f}, {0.80f, 0.047f}, {0.93f, 0.036f}, {1.00f, 0.037f}
    }};
    static constexpr std::array<Knot, 9> kFemaleLegRxIn = {{
        {0.00f, 0.092f}, {0.10f, 0.086f}, {0.25f, 0.078f}, {0.42f, 0.060f},
        {0.50f, 0.056f}, {0.64f, 0.058f}, {0.80f, 0.044f}, {0.93f, 0.035f}, {1.00f, 0.036f}
    }};
    static constexpr std::array<Knot, 9> kFemaleLegRzFront = {{
        {0.00f, 0.096f}, {0.10f, 0.100f}, {0.25f, 0.092f}, {0.42f, 0.070f},
        {0.50f, 0.064f}, {0.64f, 0.058f}, {0.80f, 0.046f}, {0.93f, 0.039f}, {1.00f, 0.041f}
    }};
    // Matched glute-to-hamstring back depth to eliminate any step at ySplit
    static constexpr std::array<Knot, 9> kFemaleLegRzBack = {{
        {0.00f, 0.126f}, {0.10f, 0.115f}, {0.24f, 0.098f}, {0.42f, 0.068f},
        {0.50f, 0.060f}, {0.64f, 0.070f}, {0.80f, 0.052f}, {0.93f, 0.042f}, {1.00f, 0.043f}
    }};

    static constexpr std::array<Knot, 9> kMaleLegRxOut = {{
        {0.00f, 0.090f}, {0.10f, 0.095f}, {0.25f, 0.090f}, {0.42f, 0.070f},
        {0.50f, 0.063f}, {0.64f, 0.066f}, {0.80f, 0.050f}, {0.93f, 0.040f}, {1.00f, 0.041f}
    }};
    static constexpr std::array<Knot, 9> kMaleLegRxIn = {{
        {0.00f, 0.082f}, {0.10f, 0.086f}, {0.25f, 0.082f}, {0.42f, 0.066f},
        {0.50f, 0.060f}, {0.64f, 0.064f}, {0.80f, 0.048f}, {0.93f, 0.039f}, {1.00f, 0.040f}
    }};
    static constexpr std::array<Knot, 9> kMaleLegRzFront = {{
        {0.00f, 0.095f}, {0.10f, 0.100f}, {0.25f, 0.095f}, {0.42f, 0.073f},
        {0.50f, 0.066f}, {0.64f, 0.062f}, {0.80f, 0.050f}, {0.93f, 0.044f}, {1.00f, 0.046f}
    }};
    static constexpr std::array<Knot, 9> kMaleLegRzBack = {{
        {0.00f, 0.106f}, {0.10f, 0.102f}, {0.25f, 0.094f}, {0.42f, 0.070f},
        {0.50f, 0.062f}, {0.64f, 0.072f}, {0.80f, 0.054f}, {0.93f, 0.046f}, {1.00f, 0.047f}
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

        float cxAbs = hipXAbs;
        if (y >= -0.48f) {
            cxAbs = lerpf(hipXAbs, kneeXAbs, smoothstepf(ySplit, -0.48f, y));
        } else {
            cxAbs = lerpf(kneeXAbs, ankleXAbs, smoothstepf(-0.48f, -0.90f, y));
        }
        const float cz = -0.012f * (1.0f - smoothstepf(0.0f, 0.24f, tLeg))
                         + 0.010f * std::exp(-std::pow((tLeg - 0.48f) / 0.14f, 2.0f))
                         - 0.012f * std::exp(-std::pow((tLeg - 0.66f) / 0.11f, 2.0f));

        const float rxOut = isFemale ? evalCurve(kFemaleLegRxOut, tLeg)   : evalCurve(kMaleLegRxOut, tLeg);
        const float rxIn  = isFemale ? evalCurve(kFemaleLegRxIn, tLeg)    : evalCurve(kMaleLegRxIn, tLeg);
        const float rzF   = isFemale ? evalCurve(kFemaleLegRzFront, tLeg) : evalCurve(kMaleLegRzFront, tLeg);
        const float rzB   = isFemale ? evalCurve(kFemaleLegRzBack, tLeg)  : evalCurve(kMaleLegRzBack, tLeg);

        const float isOuter = smoothstepf(-0.25f, 0.25f, ca * side);
        const float isFront = smoothstepf(-0.25f, 0.25f, sa);
        const float rx = lerpf(rxIn, rxOut, isOuter);
        const float rz = lerpf(rzB, rzF, isFront);

        const float kneeCap = (sa > 0.35f)
                                  ? (std::exp(-std::pow((tLeg - 0.49f) / 0.055f, 2.0f)) * sa * 0.007f)
                                  : 0.0f;

        return QVector3D(side * cxAbs + ca * rx, y, cz + sa * rz + kneeCap);
    };

    const float zFrontMid = isFemale ?  0.074f :  0.070f;
    const float zBackMid  = isFemale ? -0.104f : -0.088f;

    auto evalSplitTorsoRing = [&](int c) -> QVector3D {
        c = ((c % TORSO_SEGS) + TORSO_SEGS) % TORSO_SEGS;
        int sideIdx = 0;
        int j = 0;
        if (c <= 16) {
            sideIdx = 0; j = c;
        } else if (c < 48) {
            sideIdx = 1; j = c - 12;
        } else {
            sideIdx = 0; j = c - 24;
        }
        QVector3D pt = evalLegPure(sideIdx, 0.0f, j);

        const int dFront = std::abs(c - 16);
        if (dFront <= 4) {
            const float pull = std::pow(1.0f - static_cast<float>(dFront) / 4.0f, 1.55f);
            pt.setX(lerpf(pt.x(), 0.0f, pull));
            pt.setZ(lerpf(pt.z(), zFrontMid, pull * 0.65f));
        }
        const int dBack = std::abs(c - 48);
        if (dBack <= 4) {
            const float pull = std::pow(1.0f - static_cast<float>(dBack) / 4.0f, 1.55f);
            pt.setX(lerpf(pt.x(), 0.0f, pull));
            pt.setZ(lerpf(pt.z(), zBackMid, pull * 0.68f));
        }
        return pt;
    };

    std::array<QVector3D, TORSO_SEGS> splitRingPos{};
    for (int c = 0; c < TORSO_SEGS; ++c) {
        splitRingPos[c] = evalSplitTorsoRing(c);
    }

    static constexpr std::array<Knot, 12> kFemaleRx = {{
        {-0.135f, 0.205f}, {-0.075f, 0.212f}, {-0.015f, 0.202f}, { 0.060f, 0.168f},
        { 0.120f, 0.134f}, { 0.175f, 0.118f}, { 0.265f, 0.140f}, { 0.365f, 0.158f},
        { 0.455f, 0.176f}, { 0.500f, 0.168f}, { 0.545f, 0.096f}, { 0.670f, 0.050f}
    }};
    static constexpr std::array<Knot, 12> kFemaleRzFront = {{
        {-0.135f, 0.094f}, {-0.075f, 0.102f}, {-0.015f, 0.105f}, { 0.060f, 0.102f},
        { 0.120f, 0.093f}, { 0.175f, 0.088f}, { 0.265f, 0.096f}, { 0.365f, 0.104f},
        { 0.455f, 0.098f}, { 0.500f, 0.084f}, { 0.545f, 0.064f}, { 0.670f, 0.048f}
    }};
    static constexpr std::array<Knot, 12> kFemaleRzBack = {{
        {-0.135f, 0.118f}, {-0.075f, 0.120f}, {-0.015f, 0.110f}, { 0.060f, 0.096f},
        { 0.120f, 0.087f}, { 0.175f, 0.084f}, { 0.265f, 0.096f}, { 0.365f, 0.106f},
        { 0.455f, 0.102f}, { 0.500f, 0.086f}, { 0.545f, 0.064f}, { 0.670f, 0.048f}
    }};
    static constexpr std::array<Knot, 8> kFemaleCenterZ = {{
        {-0.135f, -0.010f}, {-0.050f, -0.008f}, {0.175f, 0.014f}, {0.310f, 0.004f},
        { 0.430f, -0.004f}, { 0.520f,  0.006f}, {0.590f, 0.014f}, {0.670f, 0.020f}
    }};

    static constexpr std::array<Knot, 12> kMaleRx = {{
        {-0.115f, 0.176f}, {-0.055f, 0.176f}, { 0.010f, 0.170f}, { 0.075f, 0.162f},
        { 0.155f, 0.152f}, { 0.255f, 0.172f}, { 0.365f, 0.208f}, { 0.455f, 0.232f},
        { 0.505f, 0.224f}, { 0.550f, 0.122f}, { 0.595f, 0.066f}, { 0.670f, 0.060f}
    }};
    static constexpr std::array<Knot, 12> kMaleRzFront = {{
        {-0.115f, 0.094f}, {-0.055f, 0.104f}, { 0.010f, 0.108f}, { 0.075f, 0.106f},
        { 0.155f, 0.106f}, { 0.255f, 0.118f}, { 0.365f, 0.134f}, { 0.455f, 0.126f},
        { 0.505f, 0.100f}, { 0.550f, 0.072f}, { 0.595f, 0.062f}, { 0.670f, 0.058f}
    }};
    static constexpr std::array<Knot, 12> kMaleRzBack = {{
        {-0.115f, 0.102f}, {-0.055f, 0.106f}, { 0.010f, 0.104f}, { 0.075f, 0.100f},
        { 0.155f, 0.100f}, { 0.255f, 0.114f}, { 0.365f, 0.128f}, { 0.455f, 0.122f},
        { 0.505f, 0.098f}, { 0.550f, 0.074f}, { 0.595f, 0.062f}, { 0.670f, 0.058f}
    }};
    static constexpr std::array<Knot, 8> kMaleCenterZ = {{
        {-0.115f, -0.006f}, {-0.025f, -0.004f}, {0.150f, 0.008f}, {0.310f, 0.000f},
        { 0.430f, -0.006f}, { 0.520f,  0.004f}, {0.590f, 0.012f}, {0.670f, 0.018f}
    }};

    // Symmetric C1 pelvis-to-thigh blend (x == 0 midline stays 100% on Pelvis above crotch)
    auto computePelvisThighWeight = [&](float x, float y) -> float {
        const float sideMask  = smoothstepf(0.010f, 0.072f, std::abs(x));
        const float baseRamp  = smoothstepf(0.015f, -0.240f, y);
        const float lowerFull = smoothstepf(-0.155f, -0.250f, y);
        return clampf(baseRamp * lerpf(sideMask, 1.0f, lowerFull), 0.0f, 1.0f);
    };

    auto computeBodyWeights = [&](const QVector3D& ptUnscaled,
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
    };

    auto evalTorsoPos = [&](float y, int c) -> QVector3D {
        const float ang      = (kTwoPi * static_cast<float>(c)) / static_cast<float>(TORSO_SEGS);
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

        // 1. Subtle dorsal spine groove along lower/mid back
        if (sa < -0.35f) {
            const float backCenter = std::exp(-std::pow(x / 0.028f, 2.0f));
            const float spineSpan  = smoothstepf(0.05f, 0.16f, y) * (1.0f - smoothstepf(0.45f, 0.53f, y));
            z += backCenter * spineSpan * smoothstepf(-0.45f, -0.88f, sa) * (isFemale ? 0.013f : 0.010f);
        }

        // 2. Natural athletic glutes: broad C1 raised-cosine bell flowing smoothly into upper hamstrings
        if (sa < -0.02f && y < 0.12f) {
            const float gXCenter = isFemale ?  0.090f :  0.068f;
            const float gXRad    = isFemale ?  0.132f :  0.096f;
            const float gYCenter = isFemale ? -0.076f : -0.054f;
            const float gYRad    = (y > gYCenter) ? (isFemale ? 0.168f : 0.128f)
                                               : (isFemale ? 0.128f : 0.098f);

            const float dx = (std::abs(x) - gXCenter) / gXRad;
            const float dy = (y - gYCenter) / gYRad;
            const float bell = smoothBell(dx * dx + dy * dy) * smoothstepf(-0.04f, -0.58f, sa);

            const float gluteProj = isFemale ? 0.034f : 0.013f;
            z -= bell * gluteProj;
            x += sideSign * bell * (isFemale ? 0.008f : 0.002f);

            const float cleftX = std::exp(-std::pow(x / (isFemale ? 0.028f : 0.020f), 2.0f));
            const float cleftY = smoothBell(std::pow((y - gYCenter) / (isFemale ? 0.118f : 0.085f), 2.0f));
            const float cleft  = cleftX * cleftY * smoothstepf(-0.62f, -0.94f, sa);
            z += cleft * (isFemale ? 0.020f : 0.008f);
        }

        // 3. Natural wetsuit-draped chest anatomy (elastic compression + taut fabric bridge, zero seam)
        if (sa > 0.02f && y > 0.20f && y < 0.52f) {
            if (isFemale && p.breastVolume > 0.05f) {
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

        // 4. Gradual 8 cm morph into the welded split ring (eliminates sharp step at ySplit)
        const float morph = smoothstepf(isFemale ? -0.055f : -0.045f, ySplit, y);
        if (morph > 0.0001f) {
            const QVector3D& sp = splitRingPos[c];
            x = lerpf(x, sp.x(), morph);
            z = lerpf(z, sp.z(), morph);
        }

        return QVector3D(x, y, z);
    };

    const uint32_t bodyVertStart = static_cast<uint32_t>(verts.size());
    std::vector<uint32_t> bodyTris;
    bodyTris.reserve(40000);

    const uint32_t torsoBase = static_cast<uint32_t>(verts.size());
    auto torsoIdx = [&](int r, int c) -> uint32_t {
        return torsoBase + static_cast<uint32_t>(r * TORSO_SEGS + (c % TORSO_SEGS));
    };

    for (int r = 0; r <= TORSO_RINGS; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(TORSO_RINGS);
        const float y = lerpf(0.670f, ySplit, t);

        for (int c = 0; c < TORSO_SEGS; ++c) {
            const QVector3D ptU = (r == TORSO_RINGS) ? splitRingPos[c] : evalTorsoPos(y, c);

            uint8_t b0 = 0, b1 = 0, b2 = 0;
            float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f;
            computeBodyWeights(ptU, b0, w0, b1, w1, b2, w2);

            verts.push_back(makeVertex4(ptU * s, QVector3D(0.0f, 1.0f, 0.0f),
                                        p.accentColor, DIVER_MAT_NEOPRENE, b0, w0, b1, w1, b2, w2));
        }
    }

    const uint32_t neckCapIdx = static_cast<uint32_t>(verts.size());
    verts.push_back(makeVertex4(QVector3D(0.0f, 0.676f, 0.018f) * s, QVector3D(0.0f, 1.0f, 0.0f),
                                p.accentColor, DIVER_MAT_NEOPRENE, BONE_HEAD, 1.0f));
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

    // Left & Right Legs welded 1:1 to torso ring TORSO_RINGS
    std::array<uint32_t, 9> crotchLeft{};
    std::array<uint32_t, 9> crotchRight{};

    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side     = (sideIdx == 0) ? 1.0f : -1.0f;
        const uint8_t bThigh = static_cast<uint8_t>((sideIdx == 0) ? BONE_THIGH_L : BONE_THIGH_R);
        const uint8_t bShin  = static_cast<uint8_t>((sideIdx == 0) ? BONE_SHIN_L  : BONE_SHIN_R);
        const uint8_t bFoot  = static_cast<uint8_t>((sideIdx == 0) ? BONE_FOOT_L  : BONE_FOOT_R);

        std::vector<std::array<uint32_t, LEG_SEGS>> legRing(LEG_RINGS + 1);
        std::array<QVector3D, LEG_SEGS> delta0{};

        for (int j = 0; j < LEG_SEGS; ++j) {
            bool isWelded = false;
            uint32_t weldedIdx = 0;
            int innerK = -1;

            if (sideIdx == 0) {
                if (j <= 16) {
                    isWelded = true; weldedIdx = torsoIdx(TORSO_RINGS, j);
                } else if (j >= 24) {
                    isWelded = true; weldedIdx = torsoIdx(TORSO_RINGS, j + 24);
                } else {
                    innerK = j - 16;
                }
            } else {
                if (j >= 4 && j <= 36) {
                    isWelded = true; weldedIdx = torsoIdx(TORSO_RINGS, j + 12);
                } else {
                    innerK = (4 - j + LEG_SEGS) % LEG_SEGS;
                }
            }

            if (isWelded) {
                legRing[0][j] = weldedIdx;
            } else {
                const float u = static_cast<float>(innerK) / 8.0f;
                const float arch = std::sin(u * kPi);
                const float xC = side * (isFemale ? 0.015f : 0.014f) * arch;
                const float yC = ySplit - 0.016f * arch;
                const float zC = lerpf(zFrontMid, zBackMid, u);
                const QVector3D ptU(xC, yC, zC);

                const float thW = computePelvisThighWeight(xC, yC);
                legRing[0][j] = static_cast<uint32_t>(verts.size());
                verts.push_back(makeVertex4(ptU * s, QVector3D(0.0f, -1.0f, 0.0f),
                                            p.accentColor, DIVER_MAT_NEOPRENE,
                                            BONE_PELVIS, 1.0f - thW, bThigh, thW));
            }

            const QVector3D actualU = verts[legRing[0][j]].pos / s;
            delta0[j] = actualU - evalLegPure(sideIdx, 0.0f, j);
        }

        for (int k = 0; k <= 8; ++k) {
            if (sideIdx == 0) {
                crotchLeft[k] = legRing[0][16 + k];
            } else {
                crotchRight[k] = legRing[0][(4 - k + LEG_SEGS) % LEG_SEGS];
            }
        }

        for (int r = 1; r <= LEG_RINGS; ++r) {
            const float tLeg = static_cast<float>(r) / static_cast<float>(LEG_RINGS);
            const float decay = std::pow(1.0f - smoothstepf(0.0f, 0.22f, tLeg), 1.55f);

            for (int j = 0; j < LEG_SEGS; ++j) {
                const QVector3D ptU = evalLegPure(sideIdx, tLeg, j) + delta0[j] * decay;
                const float y = ptU.y();

                uint8_t b0 = bThigh, b1 = bThigh;
                float w0 = 1.0f, w1 = 0.0f;
                if (y > -0.26f) {
                    const float wt = computePelvisThighWeight(ptU.x(), y);
                    b0 = BONE_PELVIS; w0 = 1.0f - wt;
                    b1 = bThigh;      w1 = wt;
                } else if (y > -0.56f) {
                    const float ws = smoothstepf(-0.40f, -0.56f, y);
                    b0 = bThigh; w0 = 1.0f - ws;
                    b1 = bShin;  w1 = ws;
                } else {
                    const float wf = smoothstepf(-0.83f, -0.92f, y);
                    b0 = bShin; w0 = 1.0f - wf;
                    b1 = bFoot; w1 = wf;
                }

                legRing[r][j] = static_cast<uint32_t>(verts.size());
                verts.push_back(makeVertex4(ptU * s, QVector3D(side, 0.0f, 0.0f),
                                            p.accentColor, DIVER_MAT_NEOPRENE, b0, w0, b1, w1));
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
                                    p.accentColor, DIVER_MAT_NEOPRENE, bFoot, 1.0f));
        for (int j = 0; j < LEG_SEGS; ++j) {
            const int jNext = (j + 1) % LEG_SEGS;
            bodyTris.insert(bodyTris.end(), {botCapIdx, legRing[LEG_RINGS][j], legRing[LEG_RINGS][jNext]});
        }
    }

    bodyTris.insert(bodyTris.end(), {crotchLeft[0], crotchRight[1], crotchLeft[1]});
    for (int k = 1; k <= 6; ++k) {
        bodyTris.insert(bodyTris.end(), {crotchLeft[k], crotchRight[k], crotchLeft[k + 1]});
        bodyTris.insert(bodyTris.end(), {crotchRight[k], crotchRight[k + 1], crotchLeft[k + 1]});
    }
    bodyTris.insert(bodyTris.end(), {crotchLeft[7], crotchRight[7], crotchLeft[8]});

    // --- Volume-preserving Taubin smoothing across the hip/glute/upper-thigh junction ---
    // Erases any C0 groove or diagonal kink at ySplit without shrinking glute/thigh volume!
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
    std::vector<QVector3D> curPos(bodyCount);
    std::vector<QVector3D> tmpPos(bodyCount);

    for (size_t li = 0; li < bodyCount; ++li) {
        curPos[li] = verts[bodyVertStart + li].pos;
        const QVector3D ptU = curPos[li] / s;
        float w = smoothBell(std::pow((ptU.y() - ySplit) / 0.145f, 2.0f));
        if (w > 1e-4f) {
            // Preserve subtle vertical gluteal cleft & clean inner crotch arch
            if (std::abs(ptU.x()) < 0.026f && ptU.z() < -0.05f) {
                w *= lerpf(0.35f, 1.0f, smoothstepf(0.0f, 0.026f, std::abs(ptU.x())));
            }
            if (std::abs(ptU.x()) < 0.020f && ptU.y() <= ySplit + 0.005f) {
                w *= 0.25f;
            }
        }
        smoothW[li] = w;
    }

    constexpr int TAUBIN_ITERS = 8;
    constexpr float kLambda =  0.45f;
    constexpr float kMu     = -0.46f;

    for (int iter = 0; iter < TAUBIN_ITERS; ++iter) {
        // Shrink pass (+lambda)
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
        }
        // Inflate pass (-mu) to preserve exact anatomical volume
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
        }
    }

    for (size_t li = 0; li < bodyCount; ++li) {
        if (smoothW[li] > 1e-4f) {
            verts[bodyVertStart + li].pos = curPos[li];
            const QVector3D ptU = curPos[li] / s;
            if (ptU.y() <= 0.0f && ptU.y() > -0.26f) {
                const float wt = computePelvisThighWeight(ptU.x(), ptU.y());
                auto& v = verts[bodyVertStart + li];
                v.boneIds[0]     = BONE_PELVIS;
                v.boneWeights[0] = 1.0f - wt;
                v.boneIds[1]     = (ptU.x() >= 0.0f) ? BONE_THIGH_L : BONE_THIGH_R;
                v.boneWeights[1] = wt;
                v.boneIds[2]     = 0; v.boneWeights[2] = 0.0f;
                v.boneIds[3]     = 0; v.boneWeights[3] = 0.0f;
            }
        }
    }

    // Recompute globally smooth area-weighted vertex normals across the faired mesh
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
                      const DiverProportions& p, const DiverSkeleton& sk, int sideIdx) {
    const bool isFemale = (p.gender == DiverGender::Female);
    const float side = (sideIdx == 0) ? 1.0f : -1.0f;
    const float s = p.heightScale;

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
            verts.push_back(makeVertex4(gridPos[idx], n, p.accentColor, DIVER_MAT_NEOPRENE, b0, w0, b1, w1));
        }
    }

    const uint32_t topIdx = static_cast<uint32_t>(verts.size());
    verts.push_back(makeVertex4(topCap, QVector3D(0.0f, 1.0f, 0.0f),
                                p.accentColor, DIVER_MAT_NEOPRENE, bClav, 1.0f));
    const uint32_t botIdx = static_cast<uint32_t>(verts.size());
    verts.push_back(makeVertex4(botCap, QVector3D(0.0f, -1.0f, 0.0f),
                                p.accentColor, DIVER_MAT_NEOPRENE, bHand, 1.0f));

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

// ============================================================================
// HEAD, CURVED SCUBA MASK (WITH SKIRT, NOSE POCKET & STRAP), FLAT REGULATOR & HOSE
// ============================================================================

void buildHeadMaskAndRegulator(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                               const DiverProportions& p, const DiverSkeleton& sk,
                               const QVector3D& rightTankValvePos) {
    const float s  = p.heightScale;
    const float rH = p.headRadius;
    const QVector3D headOrigin = sk.bindPos[BONE_HEAD];

    const QVector3D darkSilicone(0.075f, 0.082f, 0.098f);
    const QVector3D regHousing  (0.115f, 0.125f, 0.145f);
    const QVector3D hoseRubber  (0.085f, 0.092f, 0.108f);
    const QVector3D visorGlass  (0.07f,  0.22f,  0.32f);

    const QVector3D headC = headOrigin + QVector3D(0.0f, 0.052f * s, 0.004f * s);
    appendEllipsoid(verts, inds, headC,
                    QVector3D(rH * 0.90f, rH * 1.14f, rH * 1.05f) * s,
                    14, 24, p.accentColor, DIVER_MAT_NEOPRENE, BONE_HEAD);

    constexpr int M_COLS = 14;
    const float eyeY = 0.056f;
    auto buildCurvedMaskBand = [&](float halfW, float halfH, float zBack, float zFront,
                                   float curveDrop, const QVector3D& col, float matId) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        for (int i = 0; i <= M_COLS; ++i) {
            const float u = (static_cast<float>(i) / static_cast<float>(M_COLS)) * 2.0f - 1.0f;
            const float u2 = u * u;
            const float x  = u * halfW;
            const float zCurve = -curveDrop * u2;
            const float hTaper = halfH * (1.0f - 0.16f * u2);
            const float noseNotch = 0.008f * std::exp(-u2 / 0.09f);

            const float yTop = eyeY + hTaper;
            const float yBot = eyeY - hTaper + noseNotch;

            const QVector3D pTB(x, yTop, zBack  + zCurve);
            const QVector3D pTF(x, yTop, zFront + zCurve);
            const QVector3D pBF(x, yBot, zFront + zCurve);
            const QVector3D pBB(x, yBot, zBack  + zCurve);

            const QVector3D nSide(u * 0.42f, 0.0f, 1.0f);
            verts.push_back(makeVertex4(headOrigin + pTB * s, QVector3D(u * 0.35f,  0.85f, -0.25f), col, matId, BONE_HEAD, 1.0f));
            verts.push_back(makeVertex4(headOrigin + pTF * s, (nSide + QVector3D(0.0f,  0.30f, 0.0f)), col, matId, BONE_HEAD, 1.0f));
            verts.push_back(makeVertex4(headOrigin + pBF * s, (nSide + QVector3D(0.0f, -0.30f, 0.0f)), col, matId, BONE_HEAD, 1.0f));
            verts.push_back(makeVertex4(headOrigin + pBB * s, QVector3D(u * 0.35f, -0.85f, -0.25f), col, matId, BONE_HEAD, 1.0f));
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

    buildCurvedMaskBand(rH * 0.84f, 0.044f, rH * 0.64f, rH * 0.96f, 0.032f, darkSilicone, DIVER_MAT_RUBBER);
    buildCurvedMaskBand(rH * 0.78f, 0.039f, rH * 0.92f, rH * 1.03f, 0.026f, p.accentColor, DIVER_MAT_ACCENT);
    buildCurvedMaskBand(rH * 0.69f, 0.031f, rH * 0.96f, rH * 1.055f, 0.022f, visorGlass, DIVER_MAT_GLASS);

    appendEllipsoid(verts, inds,
                    headOrigin + QVector3D(0.0f, 0.026f, rH * 0.96f) * s,
                    QVector3D(0.017f, 0.019f, 0.022f) * s,
                    7, 12, darkSilicone, DIVER_MAT_RUBBER, BONE_HEAD);

    std::vector<TubeNode> strapNodes;
    constexpr int STRAP_PTS = 18;
    strapNodes.reserve(STRAP_PTS);
    for (int i = 0; i < STRAP_PTS; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(STRAP_PTS - 1);
        const float ang = lerpf(0.28f * kPi, 1.72f * kPi, u);
        const float x = std::sin(ang) * (rH * 0.925f);
        const float z = std::cos(ang) * (rH * 1.055f) + 0.004f;
        const float y = 0.052f - 0.008f * (1.0f - std::abs(std::sin(ang)));
        strapNodes.push_back({headOrigin + QVector3D(x, y, z) * s,
                              0.006f * s, 0.014f * s, BONE_HEAD, 1.0f, BONE_HEAD, 0.0f});
    }
    appendSkinnedTube(verts, inds, strapNodes, 8, darkSilicone, DIVER_MAT_RUBBER);

    const QVector3D regPos      = headOrigin + sk.regulatorLocalPos;
    const QVector3D mouthAnchor = headOrigin + QVector3D(0.0f, -0.016f, rH * 0.68f) * s;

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

    const QVector3D hoseExit = regPos + QVector3D(-0.026f * s, 0.0f, -0.002f * s);
    const QVector3D chestPos = sk.bindPos[BONE_CHEST];
    const float shX = -(p.shoulderHalfWidth * 0.62f) * s;

    const std::array<QVector3D, 7> ctrl = {{
        hoseExit,
        headOrigin + QVector3D(-rH * 0.84f, -0.028f, rH * 0.52f) * s,
        headOrigin + QVector3D(-rH * 1.04f, -0.056f, -0.005f) * s,
        QVector3D(shX, chestPos.y() + 0.132f * s, -0.048f * s),
        QVector3D(shX * 0.96f, chestPos.y() + 0.128f * s, rightTankValvePos.z() + 0.055f * s),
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
} // namespace

// ============================================================================
// 54-BONE SKELETON BUILDER (SHARED BY ANIMATOR & MESH GENERATOR)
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

    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        const int thigh  = (sideIdx == 0) ? BONE_THIGH_L   : BONE_THIGH_R;
        const int shin   = (sideIdx == 0) ? BONE_SHIN_L    : BONE_SHIN_R;
        const int foot   = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        const float hipX   = side * (isFemale ? 0.100f : 0.089f);
        const float kneeX  = side * (isFemale ? 0.084f : 0.086f);
        const float ankleX = side * (isFemale ? 0.080f : 0.085f);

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

    sk.regulatorLocalPos = QVector3D(0.0f, -0.016f, p.headRadius * 1.07f) * s;
    sk.tankValveLocalPos = QVector3D(0.0f,  0.12f, -0.23f) * s;
    return sk;
}

// ============================================================================
// MAIN PROCEDURAL DIVER GENERATOR
// ============================================================================

DiverMeshData DiverMeshGenerator::generate(DiverGender gender) {
    DiverMeshData mesh;
    mesh.gender   = gender;
    mesh.props    = DiverProportions::forGender(gender);
    mesh.skeleton = DiverSkeleton::build(mesh.props);

    const auto& p  = mesh.props;
    const auto& sk = mesh.skeleton;
    const bool isFemale = (gender == DiverGender::Female);
    const float s  = p.heightScale;

    auto& V = mesh.vertices;
    auto& I = mesh.indices;
    V.reserve(16000);
    I.reserve(56000);

    // 1. High-resolution unified seamless torso + pelvis + glutes + crotch + both legs
    buildUnifiedBodyAndLegs(V, I, p, sk);

    // 2. Twin scuba tanks & BCD backplate (rigidly bound to BONE_CHEST)
    const float backZ = (isFemale ? -0.112f : -0.132f) * s;
    const float tankOffX = (isFemale ? 0.076f : 0.084f) * s;
    const float tankZ    = backZ - 0.105f * s;
    QVector3D rightTankValvePos = sk.bindPos[BONE_CHEST] + QVector3D(-tankOffX, 0.130f * s, tankZ);

    appendBoxBone(V, I, sk.bindPos[BONE_CHEST] + QVector3D(0.0f, -0.07f * s, backZ - 0.022f * s),
                  QVector3D(p.chestRadiusX * 0.70f, 0.18f, 0.028f) * s, p.bcdColor, DIVER_MAT_RUBBER, BONE_CHEST);
    for (float side : {1.0f, -1.0f}) {
        const float tx = side * tankOffX;
        const QVector3D tBot = sk.bindPos[BONE_CHEST] + QVector3D(tx, -0.34f * s, tankZ);
        const QVector3D tTop = sk.bindPos[BONE_CHEST] + QVector3D(tx,  0.09f * s, tankZ);
        appendSkinnedLimb(V, I, tBot, tTop, 0.068f * s, 0.068f * s, 0.068f * s, 0.068f * s,
                          6, 16, p.tankColor, DIVER_MAT_METAL, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
        appendSkinnedLimb(V, I, tBot + QVector3D(0, 0.31f * s, 0), tBot + QVector3D(0, 0.37f * s, 0),
                          0.072f * s, 0.072f * s, 0.072f * s, 0.072f * s,
                          2, 16, p.accentColor, DIVER_MAT_ACCENT, BONE_CHEST, BONE_CHEST, 1.0f, 1.0f);
        const QVector3D valvePos = tTop + QVector3D(0, 0.042f * s, 0);
        if (side < 0.0f) rightTankValvePos = valvePos;
        appendEllipsoid(V, I, valvePos,
                        QVector3D(0.021f, 0.030f, 0.021f) * s, 6, 10, QVector3D(0.42f, 0.46f, 0.50f), DIVER_MAT_METAL, BONE_CHEST);
    }

    // 3. Head, curved scuba mask with nose pocket & strap, flat 2nd-stage regulator & flexible air hose
    buildHeadMaskAndRegulator(V, I, p, sk, rightTankValvePos);

    // 4. Organic arms + sculpted rounded glove palms + 5 articulated fingers per hand
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f;
        appendOrganicArm(V, I, p, sk, sideIdx);

        const int hand   = (sideIdx == 0) ? BONE_HAND_L    : BONE_HAND_R;
        const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L : BONE_THUMB_1_R;

        const QVector3D palmC = sk.bindPos[hand] + QVector3D(0.0f, -0.046f * s, 0.002f * s);
        const QVector3D palmR = isFemale
                                    ? QVector3D(0.015f, 0.047f, 0.039f) * s
                                    : QVector3D(0.018f, 0.050f, 0.043f) * s;
        appendEllipsoid(V, I, palmC, palmR, 8, 14, p.accentColor, DIVER_MAT_NEOPRENE, static_cast<uint8_t>(hand));
        appendEllipsoid(V, I, sk.bindPos[hand] + QVector3D(-side * 0.006f * s, -0.032f * s, 0.028f * s),
                        QVector3D(0.014f, 0.022f, 0.017f) * s, 6, 10, p.accentColor, DIVER_MAT_NEOPRENE, static_cast<uint8_t>(hand));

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

            appendSkinnedLimb(V, I, j0, j1, r, r, r * 0.92f, r * 0.92f, 2, 7,
                              p.accentColor, DIVER_MAT_NEOPRENE,
                              static_cast<uint8_t>(b0), static_cast<uint8_t>(b0 + 1), 0.72f, 1.0f);
            appendSkinnedLimb(V, I, j1, j2, r * 0.92f, r * 0.92f, r * 0.82f, r * 0.82f, 2, 7,
                              p.accentColor, DIVER_MAT_NEOPRENE,
                              static_cast<uint8_t>(b0 + 1), static_cast<uint8_t>(b0 + 2), 0.72f, 1.0f);
            appendSkinnedLimb(V, I, j2, tip, r * 0.82f, r * 0.82f, r * 0.58f, r * 0.58f, 2, 7,
                              p.accentColor, DIVER_MAT_ACCENT,
                              static_cast<uint8_t>(b0 + 2), static_cast<uint8_t>(b0 + 2), 1.0f, 1.0f);
        }
    }

    // 5. Flexible scuba fins (feet + blades attached to unified leg ankles)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const int foot   = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        appendSkinnedLimb(V, I, sk.bindPos[foot], sk.bindPos[finMid],
                          0.044f * s, 0.050f * s, 0.068f * s, 0.017f * s,
                          4, 12, p.bcdColor, DIVER_MAT_RUBBER,
                          static_cast<uint8_t>(foot), static_cast<uint8_t>(finMid), 0.45f, 0.95f);

        appendSkinnedLimb(V, I, sk.bindPos[finMid], sk.bindPos[finTip],
                          0.078f * s, 0.013f * s, 0.112f * s, 0.008f * s,
                          5, 12, p.accentColor, DIVER_MAT_RUBBER,
                          static_cast<uint8_t>(finMid), static_cast<uint8_t>(finTip), 0.20f, 0.90f);

        const QVector3D finEnd = sk.bindPos[finTip] + (sk.bindPos[finTip] - sk.bindPos[finMid]) * 0.55f;
        appendSkinnedLimb(V, I, sk.bindPos[finTip], finEnd,
                          0.112f * s, 0.008f * s, 0.118f * s, 0.005f * s,
                          3, 12, p.accentBright, DIVER_MAT_RUBBER,
                          static_cast<uint8_t>(finTip), static_cast<uint8_t>(finTip), 1.0f, 1.0f);
    }

    return mesh;
}
