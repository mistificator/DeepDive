#include "WorldGenerator.h"
#include "Noise.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr float PI     = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

// Гарантированный обход против часовой стрелки (CCW) по направлению вершинных нормалей
inline void emitTriCCW(const std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                       uint32_t i0, uint32_t i1, uint32_t i2) {
    const QVector3D& p0 = verts[i0].pos;
    const QVector3D& p1 = verts[i1].pos;
    const QVector3D& p2 = verts[i2].pos;
    QVector3D faceN = QVector3D::crossProduct(p1 - p0, p2 - p0);
    QVector3D avgN  = verts[i0].normal + verts[i1].normal + verts[i2].normal;
    if (QVector3D::dotProduct(faceN, avgN) >= 0.0f) {
        inds.insert(inds.end(), {i0, i1, i2});
    } else {
        inds.insert(inds.end(), {i0, i2, i1});
    }
}

void appendFaunaCone(std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                     const QVector3D& baseCenter, const QVector3D& tipPos,
                     float baseRadius, int sides,
                     const QVector3D& baseCol, const QVector3D& tipCol) {
    QVector3D axis = tipPos - baseCenter;
    float len = axis.length();
    if (len < 1e-4f || sides < 3) return;
    QVector3D dir = axis / len;

    QVector3D u = QVector3D::crossProduct(dir, QVector3D(0.0f, 1.0f, 0.0f));
    if (u.lengthSquared() < 1e-4f) u = QVector3D::crossProduct(dir, QVector3D(1.0f, 0.0f, 0.0f));
    u.normalize();
    QVector3D v = QVector3D::crossProduct(dir, u).normalized();

    uint32_t ringStart = static_cast<uint32_t>(verts.size());
    for (int s = 0; s < sides; ++s) {
        float ang = (TWO_PI * s) / sides;
        QVector3D rad = u * std::cos(ang) + v * std::sin(ang);
        QVector3D n = (rad * len + dir * baseRadius).normalized();
        verts.push_back({baseCenter + rad * baseRadius, n, baseCol});
    }
    uint32_t tipIdx = static_cast<uint32_t>(verts.size());
    verts.push_back({tipPos, dir, tipCol});

    for (int s = 0; s < sides; ++s) {
        int sNext = (s + 1) % sides;
        emitTriCCW(verts, inds, ringStart + s, ringStart + sNext, tipIdx);
    }
}

void appendFaunaSphere(std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                       const QVector3D& center, const QVector3D& radii,
                       int stacks, int slices, const QVector3D& color) {
    if (stacks < 2 || slices < 3) return;
    const uint32_t baseIdx = static_cast<uint32_t>(verts.size());
    const float invRx = 1.0f / std::max(radii.x(), 1e-3f);
    const float invRy = 1.0f / std::max(radii.y(), 1e-3f);
    const float invRz = 1.0f / std::max(radii.z(), 1e-3f);

    for (int st = 0; st <= stacks; ++st) {
        float phi = PI * static_cast<float>(st) / static_cast<float>(stacks);
        float sp = std::sin(phi), cp = std::cos(phi);
        for (int sl = 0; sl <= slices; ++sl) {
            int slWrap = sl % slices;
            float theta = TWO_PI * static_cast<float>(slWrap) / static_cast<float>(slices);
            QVector3D dir(sp * std::cos(theta), cp, sp * std::sin(theta));
            QVector3D p = center + QVector3D(dir.x() * radii.x(), dir.y() * radii.y(), dir.z() * radii.z());
            QVector3D n(dir.x() * invRx, dir.y() * invRy, dir.z() * invRz);
            if (n.lengthSquared() < 1e-6f) n = QVector3D(0.0f, 1.0f, 0.0f);
            n.normalize();
            verts.push_back({p, n, color});
        }
    }
    for (int st = 0; st < stacks; ++st) {
        for (int sl = 0; sl < slices; ++sl) {
            uint32_t i00 = baseIdx + st * (slices + 1) + sl;
            uint32_t i10 = i00 + 1;
            uint32_t i01 = i00 + (slices + 1);
            uint32_t i11 = i01 + 1;
            if (st > 0)          emitTriCCW(verts, inds, i00, i01, i10);
            if (st + 1 < stacks) emitTriCCW(verts, inds, i10, i01, i11);
        }
    }
}

void appendFaunaTube(std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                     const std::vector<QVector3D>& spine, const std::vector<float>& radii,
                     int radialSegs, const QVector3D& colA, const QVector3D& colB,
                     bool verticalColorSplit = false, bool closeTip = false) {
    const int nPts = static_cast<int>(spine.size());
    if (nPts < 2 || static_cast<int>(radii.size()) < nPts || radialSegs < 3) return;
    const uint32_t baseIdx = static_cast<uint32_t>(verts.size());

    QVector3D prevU;
    bool hasPrevFrame = false;

    for (int i = 0; i < nPts; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(nPts - 1);
        QVector3D tang;
        if (i == 0) tang = spine[1] - spine[0];
        else if (i + 1 == nPts) tang = spine[i] - spine[i - 1];
        else tang = spine[i + 1] - spine[i - 1];
        if (tang.lengthSquared() < 1e-8f) tang = QVector3D(0.0f, 0.0f, 1.0f);
        tang.normalize();

        // Параллельный перенос локального базиса вдоль кривой (без перекручивания сечений)
        QVector3D u;
        if (hasPrevFrame) {
            u = prevU - tang * QVector3D::dotProduct(prevU, tang);
        }
        if (!hasPrevFrame || u.lengthSquared() < 1e-4f) {
            u = QVector3D::crossProduct(tang, QVector3D(0.0f, 1.0f, 0.0f));
            if (u.lengthSquared() < 1e-4f) {
                u = QVector3D::crossProduct(tang, QVector3D(1.0f, 0.0f, 0.0f));
            }
        }
        u.normalize();
        prevU = u;
        hasPrevFrame = true;
        QVector3D v = QVector3D::crossProduct(tang, u).normalized();

        float r = radii[i];
        QVector3D lengthCol = ProcMath::mix(colA, colB, t);
        for (int j = 0; j < radialSegs; ++j) {
            float a = (TWO_PI * j) / radialSegs;
            QVector3D n = (u * std::cos(a) + v * std::sin(a)).normalized();
            QVector3D col = verticalColorSplit
                                ? ProcMath::mix(colB, colA, ProcMath::smoothstep(-0.35f, 0.35f, n.y()))
                                : lengthCol;
            verts.push_back({spine[i] + n * r, n, col});
        }
    }

    for (int i = 0; i + 1 < nPts; ++i) {
        uint32_t r0 = baseIdx + i * radialSegs;
        uint32_t r1 = baseIdx + (i + 1) * radialSegs;
        for (int j = 0; j < radialSegs; ++j) {
            int jNext = (j + 1) % radialSegs;
            emitTriCCW(verts, inds, r0 + j, r1 + j, r0 + jNext);
            emitTriCCW(verts, inds, r0 + jNext, r1 + j, r1 + jNext);
        }
    }

    if (closeTip) {
        QVector3D tipDir = (spine.back() - spine[nPts - 2]);
        if (tipDir.lengthSquared() < 1e-8f) tipDir = QVector3D(0.0f, 0.0f, -1.0f);
        tipDir.normalize();
        uint32_t tipIdx = static_cast<uint32_t>(verts.size());
        QVector3D tipCol = verticalColorSplit ? colA : colB;
        verts.push_back({spine.back() + tipDir * (radii.back() * 2.2f), tipDir, tipCol});
        uint32_t lastR = baseIdx + (nPts - 1) * radialSegs;
        for (int j = 0; j < radialSegs; ++j) {
            int jNext = (j + 1) % radialSegs;
            emitTriCCW(verts, inds, lastR + j, tipIdx, lastR + jNext);
        }
    }
}

// Коробка с плоскими гранями и корректным CCW-обходом (для лопастей, стабилизаторов, лыж)
void appendFaunaBox(std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                    const QVector3D& center, const QVector3D& size,
                    const QVector3D& right, const QVector3D& up, const QVector3D& forward,
                    const QVector3D& color) {
    QVector3D hx = right * (size.x() * 0.5f);
    QVector3D hy = up * (size.y() * 0.5f);
    QVector3D hz = forward * (size.z() * 0.5f);

    auto addQuad = [&](const QVector3D& p0, const QVector3D& p1, const QVector3D& p2, const QVector3D& p3, const QVector3D& n) {
        uint32_t b = static_cast<uint32_t>(verts.size());
        verts.push_back({p0, n, color});
        verts.push_back({p1, n, color});
        verts.push_back({p2, n, color});
        verts.push_back({p3, n, color});
        emitTriCCW(verts, inds, b, b + 1, b + 2);
        emitTriCCW(verts, inds, b, b + 2, b + 3);
    };

    QVector3D p000 = center - hx - hy - hz;
    QVector3D p100 = center + hx - hy - hz;
    QVector3D p010 = center - hx + hy - hz;
    QVector3D p110 = center + hx + hy - hz;
    QVector3D p001 = center - hx - hy + hz;
    QVector3D p101 = center + hx - hy + hz;
    QVector3D p011 = center - hx + hy + hz;
    QVector3D p111 = center + hx + hy + hz;

    addQuad(p001, p101, p111, p011,  forward);
    addQuad(p100, p000, p010, p110, -forward);
    addQuad(p101, p100, p110, p111,  right);
    addQuad(p000, p001, p011, p010, -right);
    addQuad(p011, p111, p110, p010,  up);
    addQuad(p000, p100, p101, p001, -up);
}

// Усечённый цилиндр между p0 и p1 с опциональными плоскими торцами
void appendFaunaCylinder(std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                         const QVector3D& p0, const QVector3D& p1,
                         float r0, float r1, int sides,
                         const QVector3D& color, bool capStart = true, bool capEnd = true) {
    QVector3D axis = p1 - p0;
    float len = axis.length();
    if (len < 1e-4f || sides < 3) return;
    QVector3D dir = axis / len;

    QVector3D u = QVector3D::crossProduct(dir, QVector3D(0.0f, 1.0f, 0.0f));
    if (u.lengthSquared() < 1e-4f) u = QVector3D::crossProduct(dir, QVector3D(1.0f, 0.0f, 0.0f));
    u.normalize();
    QVector3D v = QVector3D::crossProduct(dir, u).normalized();

    const float slope = (r0 - r1) / len;
    const uint32_t sideBase = static_cast<uint32_t>(verts.size());

    for (int s = 0; s < sides; ++s) {
        float a = (TWO_PI * s) / static_cast<float>(sides);
        QVector3D rad = u * std::cos(a) + v * std::sin(a);
        QVector3D n = (rad + dir * slope).normalized();
        verts.push_back({p0 + rad * r0, n, color});
        verts.push_back({p1 + rad * r1, n, color});
    }
    for (int s = 0; s < sides; ++s) {
        int sNext = (s + 1) % sides;
        uint32_t a0 = sideBase + s * 2;
        uint32_t a1 = a0 + 1;
        uint32_t b0 = sideBase + sNext * 2;
        uint32_t b1 = b0 + 1;
        emitTriCCW(verts, inds, a0, b0, a1);
        emitTriCCW(verts, inds, b0, b1, a1);
    }

    if (capStart && r0 > 1e-4f) {
        uint32_t cIdx = static_cast<uint32_t>(verts.size());
        verts.push_back({p0, -dir, color});
        uint32_t rStart = static_cast<uint32_t>(verts.size());
        for (int s = 0; s < sides; ++s) {
            float a = (TWO_PI * s) / static_cast<float>(sides);
            QVector3D rad = u * std::cos(a) + v * std::sin(a);
            verts.push_back({p0 + rad * r0, -dir, color});
        }
        for (int s = 0; s < sides; ++s) {
            int sNext = (s + 1) % sides;
            emitTriCCW(verts, inds, cIdx, rStart + sNext, rStart + s);
        }
    }

    if (capEnd && r1 > 1e-4f) {
        uint32_t cIdx = static_cast<uint32_t>(verts.size());
        verts.push_back({p1, dir, color});
        uint32_t rStart = static_cast<uint32_t>(verts.size());
        for (int s = 0; s < sides; ++s) {
            float a = (TWO_PI * s) / static_cast<float>(sides);
            QVector3D rad = u * std::cos(a) + v * std::sin(a);
            verts.push_back({p1 + rad * r1, dir, color});
        }
        for (int s = 0; s < sides; ++s) {
            int sNext = (s + 1) % sides;
            emitTriCCW(verts, inds, cIdx, rStart + s, rStart + sNext);
        }
    }
}

// Полое цилиндрическое кольцо вдоль оси Z (кольцевая насадка винта, оправа иллюминатора)
void appendFaunaRingZ(std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds,
                      const QVector3D& center, float innerR, float outerR, float halfLen,
                      int sides, const QVector3D& color) {
    if (sides < 4) return;
    const float z0 = center.z() - halfLen;
    const float z1 = center.z() + halfLen;

    // Внешняя и внутренняя стенки
    for (int wall = 0; wall < 2; ++wall) {
        const bool isOuter = (wall == 0);
        const float r = isOuter ? outerR : innerR;
        const float nSign = isOuter ? 1.0f : -1.0f;
        uint32_t base = static_cast<uint32_t>(verts.size());
        for (int s = 0; s < sides; ++s) {
            float a = (TWO_PI * s) / static_cast<float>(sides);
            float ca = std::cos(a), sa = std::sin(a);
            QVector3D n(ca * nSign, sa * nSign, 0.0f);
            verts.push_back({QVector3D(center.x() + ca * r, center.y() + sa * r, z0), n, color});
            verts.push_back({QVector3D(center.x() + ca * r, center.y() + sa * r, z1), n, color});
        }
        for (int s = 0; s < sides; ++s) {
            int sNext = (s + 1) % sides;
            uint32_t a0 = base + s * 2;
            uint32_t a1 = a0 + 1;
            uint32_t b0 = base + sNext * 2;
            uint32_t b1 = b0 + 1;
            emitTriCCW(verts, inds, a0, b0, a1);
            emitTriCCW(verts, inds, b0, b1, a1);
        }
    }

    // Передний и задний торцы кольца
    for (int cap = 0; cap < 2; ++cap) {
        const bool isFront = (cap == 1);
        const float z = isFront ? z1 : z0;
        const QVector3D n(0.0f, 0.0f, isFront ? 1.0f : -1.0f);
        uint32_t base = static_cast<uint32_t>(verts.size());
        for (int s = 0; s < sides; ++s) {
            float a = (TWO_PI * s) / static_cast<float>(sides);
            float ca = std::cos(a), sa = std::sin(a);
            verts.push_back({QVector3D(center.x() + ca * innerR, center.y() + sa * innerR, z), n, color});
            verts.push_back({QVector3D(center.x() + ca * outerR, center.y() + sa * outerR, z), n, color});
        }
        for (int s = 0; s < sides; ++s) {
            int sNext = (s + 1) % sides;
            uint32_t i0 = base + s * 2;
            uint32_t o0 = i0 + 1;
            uint32_t i1 = base + sNext * 2;
            uint32_t o1 = i1 + 1;
            emitTriCCW(verts, inds, i0, o0, i1);
            emitTriCCW(verts, inds, o0, o1, i1);
        }
    }
}
} // namespace

// ============================================================================
// ЖЁЛТЫЙ ИССЛЕДОВАТЕЛЬСКИЙ БАТИСКАФ (F2: LOD0 + LOD1)
// Контракты с FaunaVert/FaunaFrag:
//  - Вращающийся винт: localPos.z < -1.52 и length(localPos.xy) < 0.35
//  - Эмаль корпуса: r > 0.42; стекло: r < 0.25 && (b - r) > 0.14; сталь: остальное; фары: maxC > 1.65
// ============================================================================

void WorldGenerator::generateBathyscapheMeshes(WorldData& data) {
    auto buildBathyscaphe = [](std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds, bool highLod) {
        const QVector3D yellowMain(0.96f, 0.78f, 0.10f);
        const QVector3D yellowWarm(0.92f, 0.70f, 0.07f);
        const QVector3D stripeAccent(0.86f, 0.22f, 0.08f);
        const QVector3D steelDark(0.16f, 0.19f, 0.23f);
        const QVector3D steelMid(0.32f, 0.36f, 0.40f);
        const QVector3D glassDome(0.07f, 0.22f, 0.39f);
        const QVector3D lensGlow(2.25f, 2.02f, 1.48f);

        const int hullRings = highLod ? 18 : 9;
        const int hullSegs  = highLod ? 22 : 10;

        // 1. Обтекаемый жёлтый прочный корпус от z = +1.18 (воротник иллюминатора) до z = -1.48 (кормовой конус)
        {
            const uint32_t bodyBase = static_cast<uint32_t>(verts.size());
            std::vector<QVector3D> gridPos((hullRings + 1) * hullSegs);
            std::vector<QVector3D> gridCol((hullRings + 1) * hullSegs);

            for (int r = 0; r <= hullRings; ++r) {
                float t = static_cast<float>(r) / static_cast<float>(hullRings);
                float z = 1.16f - t * 2.64f; // +1.16 .. -1.48 (строго > -1.52)

                float rx, ry;
                if (t < 0.35f) {
                    // Расширение от кольца иллюминатора к миделю
                    float u = t / 0.35f;
                    float s = std::sin(u * PI * 0.5f);
                    rx = 0.50f + 0.26f * std::pow(s, 0.78f);
                    ry = 0.46f + 0.22f * std::pow(s, 0.78f);
                } else {
                    // Обтекаемое сужение кормы к гребному валу
                    float u = (t - 0.35f) / 0.65f;
                    float taper = std::pow(1.0f - u, 1.22f);
                    rx = 0.15f + 0.61f * taper;
                    ry = 0.15f + 0.53f * taper;
                }

                for (int j = 0; j < hullSegs; ++j) {
                    float a = (TWO_PI * j) / static_cast<float>(hullSegs);
                    float ca = std::cos(a), sa = std::sin(a);
                    gridPos[r * hullSegs + j] = QVector3D(ca * rx, sa * ry, z);

                    // Фирменная контрастная ватерлиния-полоса вдоль борта и тёмный киль снизу
                    QVector3D col = ProcMath::mix(yellowWarm, yellowMain, sa * 0.5f + 0.5f);
                    if (std::abs(sa) < 0.12f && t > 0.08f && t < 0.86f) {
                        col = stripeAccent;
                    } else if (sa < -0.74f && t > 0.12f && t < 0.84f) {
                        col = steelDark;
                    }
                    gridCol[r * hullSegs + j] = col;
                }
            }

            const QVector3D frontCap(0.0f, 0.0f, 1.18f);
            const QVector3D sternCap(0.0f, 0.0f, -1.50f);

            for (int r = 0; r <= hullRings; ++r) {
                for (int j = 0; j < hullSegs; ++j) {
                    const QVector3D& pPrev = (r > 0) ? gridPos[(r - 1) * hullSegs + j] : frontCap;
                    const QVector3D& pNext = (r < hullRings) ? gridPos[(r + 1) * hullSegs + j] : sternCap;
                    int jPrev = (j - 1 + hullSegs) % hullSegs;
                    int jNext = (j + 1) % hullSegs;
                    QVector3D n = QVector3D::crossProduct(pNext - pPrev,
                                                          gridPos[r * hullSegs + jNext] - gridPos[r * hullSegs + jPrev]);
                    if (n.lengthSquared() < 1e-6f) n = QVector3D(0.0f, 1.0f, 0.0f);
                    n.normalize();
                    verts.push_back({gridPos[r * hullSegs + j], n, gridCol[r * hullSegs + j]});
                }
            }

            uint32_t frontIdx = static_cast<uint32_t>(verts.size());
            verts.push_back({frontCap, QVector3D(0.0f, 0.0f, 1.0f), steelDark});
            uint32_t sternIdx = static_cast<uint32_t>(verts.size());
            verts.push_back({sternCap, QVector3D(0.0f, 0.0f, -1.0f), steelDark});

            for (int j = 0; j < hullSegs; ++j) {
                int jNext = (j + 1) % hullSegs;
                emitTriCCW(verts, inds, frontIdx, bodyBase + j, bodyBase + jNext);
                uint32_t lastR = bodyBase + hullRings * hullSegs;
                emitTriCCW(verts, inds, sternIdx, lastR + jNext, lastR + j);
            }
            for (int r = 0; r < hullRings; ++r) {
                uint32_t r0 = bodyBase + r * hullSegs;
                uint32_t r1 = bodyBase + (r + 1) * hullSegs;
                for (int j = 0; j < hullSegs; ++j) {
                    int jNext = (j + 1) % hullSegs;
                    emitTriCCW(verts, inds, r0 + j, r1 + j, r0 + jNext);
                    emitTriCCW(verts, inds, r0 + jNext, r1 + j, r1 + jNext);
                }
            }
        }

        // 2. Передний панорамный акриловый иллюминатор + стальная болтовая оправа
        appendFaunaSphere(verts, inds,
                          QVector3D(0.0f, 0.01f, 1.05f),
                          QVector3D(0.47f, 0.43f, 0.56f),
                          highLod ? 12 : 6, highLod ? 18 : 10, glassDome);
        appendFaunaRingZ(verts, inds,
                         QVector3D(0.0f, 0.01f, 1.11f),
                         0.44f, 0.53f, 0.065f,
                         highLod ? 20 : 10, steelDark);

        // 3. Рубка (ограждение люка) + люк + передний купол + перископная антенна
        appendFaunaCylinder(verts, inds,
                            QVector3D(0.0f, 0.52f, 0.14f),
                            QVector3D(0.0f, 1.08f, 0.12f),
                            0.40f, 0.32f, highLod ? 16 : 8, yellowMain, false, true);
        // Обтекатель позади рубки
        appendFaunaBox(verts, inds,
                       QVector3D(0.0f, 0.72f, -0.18f),
                       QVector3D(0.24f, 0.48f, 0.52f),
                       QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), yellowWarm);
        // Верхний стальной входной люк и штурвал
        appendFaunaCylinder(verts, inds,
                            QVector3D(0.0f, 1.08f, 0.12f),
                            QVector3D(0.0f, 1.18f, 0.12f),
                            0.27f, 0.25f, highLod ? 14 : 8, steelDark, false, true);
        appendFaunaCylinder(verts, inds,
                            QVector3D(0.0f, 1.18f, 0.12f),
                            QVector3D(0.0f, 1.24f, 0.12f),
                            0.12f, 0.12f, highLod ? 10 : 6, steelMid, false, true);
        // Стеклянный смотровой иллюминатор на рубке
        appendFaunaSphere(verts, inds,
                          QVector3D(0.0f, 0.88f, 0.42f),
                          QVector3D(0.15f, 0.12f, 0.11f),
                          highLod ? 7 : 4, highLod ? 10 : 6, glassDome);
        // Перископ / радиомачта
        appendFaunaCylinder(verts, inds,
                            QVector3D(0.0f, 1.05f, -0.18f),
                            QVector3D(0.0f, 1.56f, -0.22f),
                            0.045f, 0.032f, highLod ? 8 : 5, steelMid, false, true);
        appendFaunaBox(verts, inds,
                       QVector3D(0.0f, 1.54f, -0.14f),
                       QVector3D(0.075f, 0.075f, 0.16f),
                       QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), steelDark);

        // 4. Боковые балластные гондолы (левый/правый поплавки) и боковые иллюминаторы
        for (float s : {-1.0f, 1.0f}) {
            const float px = s * 0.78f;
            appendFaunaCylinder(verts, inds,
                                QVector3D(px, -0.18f, -0.82f),
                                QVector3D(px, -0.18f,  0.46f),
                                0.19f, 0.21f, highLod ? 12 : 6, yellowWarm, true, true);
            appendFaunaSphere(verts, inds, QVector3D(px, -0.18f,  0.46f), QVector3D(0.21f, 0.21f, 0.24f),
                              highLod ? 6 : 4, highLod ? 10 : 6, steelDark);
            appendFaunaSphere(verts, inds, QVector3D(px, -0.18f, -0.82f), QVector3D(0.19f, 0.19f, 0.22f),
                              highLod ? 6 : 4, highLod ? 10 : 6, steelDark);
            // Кронштейны гондол к корпусу
            appendFaunaBox(verts, inds, QVector3D(s * 0.58f, -0.16f,  0.22f), QVector3D(0.32f, 0.11f, 0.18f),
                           QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), steelDark);
            appendFaunaBox(verts, inds, QVector3D(s * 0.56f, -0.16f, -0.58f), QVector3D(0.36f, 0.11f, 0.18f),
                           QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), steelDark);

            if (highLod) {
                // Боковые круглые иллюминаторы в корпусе
                appendFaunaSphere(verts, inds, QVector3D(s * 0.72f, 0.12f, 0.30f),
                                  QVector3D(0.08f, 0.15f, 0.15f), 6, 10, glassDome);
                appendFaunaCylinder(verts, inds,
                                    QVector3D(s * 0.67f, 0.12f, 0.30f),
                                    QVector3D(s * 0.74f, 0.12f, 0.30f),
                                    0.18f, 0.17f, 12, steelDark, false, false);
            }
        }

        // 5. Нижние посадочные лыжи со стойками и защитным бампером под иллюминатором
        for (float s : {-1.0f, 1.0f}) {
            const float sx = s * 0.54f;
            // Основная полозья-лыжа
            appendFaunaBox(verts, inds, QVector3D(sx, -0.78f, -0.08f), QVector3D(0.11f, 0.08f, 1.88f),
                           QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), steelDark);
            // Загнутый носок лыжи
            QVector3D noseFwd = QVector3D(0.0f, 0.42f, 0.91f).normalized();
            QVector3D noseUp  = QVector3D::crossProduct(noseFwd, QVector3D(1, 0, 0)).normalized();
            appendFaunaBox(verts, inds, QVector3D(sx, -0.70f, 0.98f), QVector3D(0.11f, 0.08f, 0.36f),
                           QVector3D(1, 0, 0), noseUp, noseFwd, steelDark);
            // Передняя и задняя опоры лыж
            appendFaunaCylinder(verts, inds, QVector3D(sx, -0.74f,  0.52f), QVector3D(s * 0.42f, -0.44f,  0.42f),
                                0.042f, 0.042f, highLod ? 8 : 5, steelMid, false, false);
            appendFaunaCylinder(verts, inds, QVector3D(sx, -0.74f, -0.66f), QVector3D(s * 0.38f, -0.36f, -0.56f),
                                0.042f, 0.042f, highLod ? 8 : 5, steelMid, false, false);
        }
        // Поперечная рама-бампер под носовым стеклом
        appendFaunaCylinder(verts, inds, QVector3D(-0.54f, -0.62f, 1.12f), QVector3D(0.54f, -0.62f, 1.12f),
                            0.036f, 0.036f, highLod ? 8 : 5, steelMid, true, true);

        // 6. Пара носовых прожекторов по бокам иллюминатора
        for (float s : {-1.0f, 1.0f}) {
            const QVector3D podBase(s * 0.57f, 0.14f, 0.96f);
            const QVector3D podFront(s * 0.59f, 0.11f, 1.24f);
            appendFaunaCylinder(verts, inds, podBase, podFront, 0.085f, 0.115f,
                                highLod ? 12 : 6, steelDark, true, false);
            // Светящаяся линза фары (maxC > 1.65 -> автоматически гаснет при выключении фар)
            appendFaunaSphere(verts, inds, podFront + QVector3D(0.0f, -0.005f, 0.01f),
                              QVector3D(0.095f, 0.095f, 0.045f),
                              highLod ? 6 : 4, highLod ? 10 : 6, lensGlow);
            // Кронштейн фары к корпусу
            appendFaunaCylinder(verts, inds, QVector3D(s * 0.44f, 0.10f, 0.88f), podBase,
                                0.035f, 0.035f, 6, steelMid, false, false);
        }

        // 7. Хвостовые стабилизаторы и рули (z = -0.92 .. -1.44, строго перед зоной вращения винта)
        for (float s : {-1.0f, 1.0f}) {
            appendFaunaBox(verts, inds, QVector3D(s * 0.62f, 0.0f, -1.14f), QVector3D(0.76f, 0.065f, 0.42f),
                           QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), yellowMain);
        }
        appendFaunaBox(verts, inds, QVector3D(0.0f,  0.46f, -1.16f), QVector3D(0.07f, 0.62f, 0.44f),
                       QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), yellowWarm);
        appendFaunaBox(verts, inds, QVector3D(0.0f, -0.40f, -1.16f), QVector3D(0.07f, 0.50f, 0.40f),
                       QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1), steelDark);

        // 8. Неподвижная кольцевая насадка Корта (innerR = 0.365 > 0.35 -> НЕ вращается в шейдере)
        appendFaunaRingZ(verts, inds, QVector3D(0.0f, 0.0f, -1.66f),
                         0.365f, 0.430f, 0.12f, highLod ? 18 : 10, steelDark);
        for (int k = 0; k < 4; ++k) {
            float a = (TWO_PI * k) / 4.0f;
            float ca = std::cos(a), sa = std::sin(a);
            appendFaunaCylinder(verts, inds,
                                QVector3D(ca * 0.14f, sa * 0.14f, -1.45f),
                                QVector3D(ca * 0.395f, sa * 0.395f, -1.62f),
                                0.028f, 0.024f, 6, steelMid, false, false);
        }

        // 9. Вращающийся 4-лопастной гребной винт (СТРОГО внутри z < -1.52 и length(xy) < 0.35)
        appendFaunaCylinder(verts, inds,
                            QVector3D(0.0f, 0.0f, -1.56f),
                            QVector3D(0.0f, 0.0f, -1.78f),
                            0.085f, 0.055f, highLod ? 10 : 6, steelMid, true, true);
        for (int b = 0; b < 4; ++b) {
            float a = (TWO_PI * b) / 4.0f + 0.35f;
            QVector3D rad(std::cos(a), std::sin(a), 0.0f);
            QVector3D tan(-std::sin(a), std::cos(a), 0.0f);
            QVector3D bladeChord = (tan * 0.85f + QVector3D(0.0f, 0.0f, 0.52f)).normalized();
            QVector3D bladeNormal = QVector3D::crossProduct(rad, bladeChord).normalized();
            QVector3D bladeCenter = rad * 0.185f + QVector3D(0.0f, 0.0f, -1.67f);
            appendFaunaBox(verts, inds, bladeCenter, QVector3D(0.24f, 0.022f, 0.105f),
                           rad, bladeNormal, bladeChord, steelMid);
        }
    };

    buildBathyscaphe(data.bathyscapheLod0Verts, data.bathyscapheLod0Inds, true);
    buildBathyscaphe(data.bathyscapheLod1Verts, data.bathyscapheLod1Inds, false);
}

// ============================================================================
// ПРИБРЕЖНЫЙ КРАБ (F3: LOD0 + LOD1)
// Контракты с FaunaVert:
//  - Панцирь: abs(x) <= 0.42 (жёсткий)
//  - 8 ходильных ног: abs(x) > 0.42 и z < 0.24 (анимация бокового бега по phase)
//  - 2 клешни: z > 0.28 (мягкое покачивание, не трясутся от шага)
//  - Опора кончиков лап: y = 0.0
// ============================================================================

void WorldGenerator::generateCrabMeshes(WorldData& data) {
    auto buildCrab = [](std::vector<FaunaVertex>& verts, std::vector<uint32_t>& inds, bool highLod) {
        const QVector3D shellTop(0.95f, 0.86f, 0.78f);
        const QVector3D shellRim(0.84f, 0.70f, 0.62f);
        const QVector3D shellBelly(0.98f, 0.94f, 0.86f);
        const QVector3D legCol(0.90f, 0.78f, 0.68f);
        const QVector3D legTipCol(0.55f, 0.42f, 0.36f);
        const QVector3D clawTop(0.98f, 0.82f, 0.72f);
        const QVector3D clawTip(0.98f, 0.95f, 0.88f);
        const QVector3D eyeCol(0.03f, 0.03f, 0.04f);

        // 1. Характерный шестиугольно-овальный уплощённый панцирь (abs(x) <= 0.42, z in [-0.34, +0.30])
        {
            const int stacks = highLod ? 8 : 5;
            const int slices = highLod ? 14 : 8;
            const uint32_t baseIdx = static_cast<uint32_t>(verts.size());

            std::vector<QVector3D> pts((stacks + 1) * (slices + 1));
            std::vector<QVector3D> cols((stacks + 1) * (slices + 1));

            for (int st = 0; st <= stacks; ++st) {
                float phi = PI * static_cast<float>(st) / static_cast<float>(stacks);
                float sp = std::sin(phi), cp = std::cos(phi);
                for (int sl = 0; sl <= slices; ++sl) {
                    int slWrap = sl % slices;
                    float th = TWO_PI * static_cast<float>(slWrap) / static_cast<float>(slices);
                    float ct = std::cos(th), stn = std::sin(th);

                    float frontWide = 1.0f + 0.09f * stn;
                    float hexPinch  = 1.0f + 0.06f * std::cos(4.0f * th);
                    float rx = 0.39f * frontWide * hexPinch;
                    float rz = 0.30f;
                    float ry = (cp >= 0.0f) ? 0.135f : 0.085f;

                    float x = sp * ct * rx;
                    float z = sp * stn * rz - 0.02f;
                    float y = 0.23f + cp * ry + 0.015f * sp * std::cos(2.0f * th);
                    pts[st * (slices + 1) + sl] = QVector3D(x, y, z);

                    QVector3D col = (cp >= 0.0f)
                                        ? ProcMath::mix(shellRim, shellTop, ProcMath::smoothstep(0.05f, 0.70f, cp))
                                        : shellBelly;
                    cols[st * (slices + 1) + sl] = col;
                }
            }

            std::vector<QVector3D> accumN(pts.size(), QVector3D(0.0f, 0.0f, 0.0f));
            const int stride = slices + 1;
            for (int st = 0; st < stacks; ++st) {
                for (int sl = 0; sl < slices; ++sl) {
                    int i00 = st * stride + sl;
                    int i10 = i00 + 1;
                    int i01 = i00 + stride;
                    int i11 = i01 + 1;
                    if (st > 0) {
                        QVector3D fn = QVector3D::crossProduct(pts[i01] - pts[i00], pts[i10] - pts[i00]);
                        accumN[i00] += fn; accumN[i01] += fn; accumN[i10] += fn;
                    }
                    if (st + 1 < stacks) {
                        QVector3D fn = QVector3D::crossProduct(pts[i01] - pts[i10], pts[i11] - pts[i10]);
                        accumN[i10] += fn; accumN[i01] += fn; accumN[i11] += fn;
                    }
                }
            }
            for (int st = 1; st < stacks; ++st) {
                QVector3D m = accumN[st * stride] + accumN[st * stride + slices];
                accumN[st * stride] = accumN[st * stride + slices] = m;
            }

            for (size_t i = 0; i < pts.size(); ++i) {
                QVector3D n = (accumN[i].lengthSquared() > 1e-6f) ? accumN[i].normalized() : QVector3D(0.0f, 1.0f, 0.0f);
                verts.push_back({pts[i], n, cols[i]});
            }
            for (int st = 0; st < stacks; ++st) {
                for (int sl = 0; sl < slices; ++sl) {
                    uint32_t i00 = baseIdx + st * stride + sl;
                    uint32_t i10 = i00 + 1;
                    uint32_t i01 = i00 + stride;
                    uint32_t i11 = i01 + 1;
                    if (st > 0)          emitTriCCW(verts, inds, i00, i01, i10);
                    if (st + 1 < stacks) emitTriCCW(verts, inds, i10, i01, i11);
                }
            }
        }

        // 2. Глазные стебельки и блестящие тёмные глазки спереди панциря
        for (float s : {-1.0f, 1.0f}) {
            QVector3D stalkBase(s * 0.11f, 0.30f, 0.24f);
            QVector3D stalkTop (s * 0.14f, 0.40f, 0.30f);
            appendFaunaCylinder(verts, inds, stalkBase, stalkTop, 0.022f, 0.018f,
                                highLod ? 6 : 4, shellRim, false, true);
            appendFaunaSphere(verts, inds, stalkTop + QVector3D(0.0f, 0.015f, 0.012f),
                              QVector3D(0.032f, 0.032f, 0.032f),
                              highLod ? 5 : 3, highLod ? 7 : 5, eyeCol);
        }

        // 3. Восемь суставчатых ходильных ног (4 пары, строго z <= 0.20 < 0.24, кончики лап на y = 0.0)
        const float zRoots[4] = { 0.13f,  0.01f, -0.11f, -0.22f };
        const float zSweep[4] = { 0.07f,  0.01f, -0.06f, -0.14f };
        const float reach[4]  = { 0.94f,  1.02f,  0.98f,  0.86f };
        const float kneeH[4]  = { 0.31f,  0.34f,  0.32f,  0.28f };
        const int legRadSegs  = highLod ? 6 : 4;

        for (int p = 0; p < 4; ++p) {
            for (float s : {-1.0f, 1.0f}) {
                const float z0 = zRoots[p];
                const float zs = zSweep[p];
                const float rx = reach[p];
                std::vector<QVector3D> legSpine = {
                    QVector3D(s * 0.34f,        0.20f,    z0),
                    QVector3D(s * (rx * 0.64f), kneeH[p], z0 + zs * 0.45f),
                    QVector3D(s * (rx * 0.86f), 0.16f,    z0 + zs * 0.82f),
                    QVector3D(s * rx,           0.012f,   z0 + zs)
                };
                std::vector<float> legRadii = {0.044f, 0.038f, 0.028f, 0.013f};
                appendFaunaTube(verts, inds, legSpine, legRadii, legRadSegs, legCol, legTipCol, false, true);
            }
        }

        // 4. Пара массивных передних клешней (z = 0.24 .. 0.74 -> мягкий idle-кач, не дрожат от шага)
        for (float s : {-1.0f, 1.0f}) {
            std::vector<QVector3D> armSpine = {
                QVector3D(s * 0.24f, 0.20f, 0.23f),
                QVector3D(s * 0.44f, 0.22f, 0.40f),
                QVector3D(s * 0.38f, 0.25f, 0.54f)
            };
            std::vector<float> armRadii = {0.056f, 0.064f, 0.072f};
            appendFaunaTube(verts, inds, armSpine, armRadii, highLod ? 7 : 5, shellRim, clawTop, false, false);

            const QVector3D palmPos(s * 0.32f, 0.26f, 0.60f);
            appendFaunaSphere(verts, inds, palmPos,
                              QVector3D(0.115f, 0.088f, 0.145f),
                              highLod ? 6 : 4, highLod ? 9 : 6, clawTop);

            appendFaunaCone(verts, inds,
                            palmPos + QVector3D(-s * 0.03f, 0.032f, 0.07f),
                            QVector3D(s * 0.11f, 0.29f, 0.74f),
                            0.046f, highLod ? 6 : 4, clawTop, clawTip);
            appendFaunaCone(verts, inds,
                            palmPos + QVector3D(-s * 0.03f, -0.030f, 0.07f),
                            QVector3D(s * 0.13f, 0.205f, 0.72f),
                            0.042f, highLod ? 6 : 4, clawTop, clawTip);
        }
    };

    buildCrab(data.crabLod0Verts, data.crabLod0Inds, true);
    buildCrab(data.crabLod1Verts, data.crabLod1Inds, false);
}

// ============================================================================
// ЗАСЕЛЕНИЕ ФАУНОЙ (РЫБЫ, СКАТЫ-МАНТЫ, ГЛУБОКОВОДНЫЕ УДИЛЬЩИКИ, ПАРЯЩИЕ ЧАЙКИ)
// ============================================================================

void WorldGenerator::generateFaunaAgents(WorldData& data, uint32_t seed) {
    const QVector3D schoolTints[] = {
        {1.12f, 0.96f, 0.80f},
        {0.56f, 1.14f, 1.24f},
        {1.24f, 0.56f, 0.74f},
        {0.76f, 1.18f, 0.66f},
        {1.20f, 0.92f, 0.36f}
    };

    // 1. Стаи рифовых рыб
    constexpr int SCHOOL_COUNT    = 34;
    constexpr int FISH_PER_SCHOOL = 26;
    data.fishAgents.clear();
    data.fishAgents.reserve(SCHOOL_COUNT * FISH_PER_SCHOOL);

    for (int sc = 0; sc < SCHOOL_COUNT; ++sc) {
        float sx, sz;
        if (sc < 4) {
            float a = sc * 1.57f + 0.35f;
            sx = std::cos(a) * 28.0f;
            sz = 10.0f + std::sin(a) * 28.0f;
        } else {
            float a = ProcMath::hash3(sc, 1, 2, seed + 811u) * TWO_PI;
            float r = 55.0f + ProcMath::hash3(sc, 3, 4, seed + 811u) * 390.0f;
            sx = std::cos(a) * r;
            sz = std::sin(a) * r;
        }
        float floorY = data.collision.sampleHeight(sx, sz);
        float safeFloor = std::max(floorY, -24.0f);
        float baseY = ProcMath::clamp(safeFloor + 7.0f + ProcMath::hash3(sc, 5, 6, seed) * 10.5f, -18.0f, 16.5f);
        QVector3D schoolCenter(sx, baseY, sz);
        data.collision.resolveSphereCollision(schoolCenter, nullptr, 4.0f, 3.0f, 4.0f);
        sx = schoolCenter.x();
        sz = schoolCenter.z();
        baseY = schoolCenter.y();
        QVector3D tint = schoolTints[sc % 5];

        for (int f = 0; f < FISH_PER_SCHOOL; ++f) {
            float h1 = ProcMath::hash3(sc, f, 1, seed + 823u);
            float h2 = ProcMath::hash3(sc, f, 2, seed + 823u);
            float h3 = ProcMath::hash3(sc, f, 3, seed + 823u);

            float ang = h1 * TWO_PI;
            float rad = 2.8f + h2 * 13.5f;
            QVector3D pos(sx + std::cos(ang) * rad, baseY + (h3 - 0.5f) * 6.0f, sz + std::sin(ang) * rad);

            data.collision.resolveSphereCollision(pos, nullptr, 1.2f, 1.5f, 3.0f);

            FaunaAgent agent;
            agent.pos = pos;
            agent.homeCenter = schoolCenter;
            agent.homeRadius = 22.0f + h2 * 16.0f;
            agent.preferredDepth = ProcMath::clamp(std::max(baseY, data.collision.sampleHeight(pos.x(), pos.z()) + 3.5f),
                                                   -18.0f, 16.5f);
            agent.cruiseSpeed = 4.2f + h3 * 2.6f;
            agent.scale = 0.52f + h1 * 0.56f;
            agent.boundingRadius = 0.85f * agent.scale;
            agent.phase = h1 * 12.0f;
            agent.type = FAUNA_TYPE_FISH;
            agent.tint = tint;
            agent.vel = QVector3D(-std::sin(ang), 0.0f, std::cos(ang)) * agent.cruiseSpeed;
            agent.yaw = std::atan2(agent.vel.x(), agent.vel.z());
            data.fishAgents.push_back(agent);
        }
    }

    // 2. Парящие скаты-манты
    constexpr int MANTA_COUNT = 32;
    data.mantaAgents.clear();
    data.mantaAgents.reserve(MANTA_COUNT);

    for (int m = 0; m < MANTA_COUNT; ++m) {
        float h1 = ProcMath::hash3(m, 1, 7, seed + 907u);
        float h2 = ProcMath::hash3(m, 2, 8, seed + 907u);
        float h3 = ProcMath::hash3(m, 3, 9, seed + 907u);

        float a = (TWO_PI * m) / static_cast<float>(MANTA_COUNT) + h1 * 0.35f;
        float dist = (m < 4) ? (30.0f + m * 14.0f) : (70.0f + h2 * 375.0f);
        float mx = std::cos(a) * dist;
        float mz = std::sin(a) * dist;
        float floorY = data.collision.sampleHeight(mx, mz);
        float my = ProcMath::clamp(std::max(floorY + 10.0f, -2.0f + h3 * 16.0f), -10.0f, 20.5f);

        QVector3D pos(mx, my, mz);
        data.collision.resolveSphereCollision(pos, nullptr, 3.6f, 2.5f, 4.0f);

        FaunaAgent manta;
        manta.pos = pos;
        manta.homeCenter = pos;
        manta.homeRadius = 55.0f + h1 * 50.0f;
        manta.preferredDepth = pos.y();
        manta.cruiseSpeed = 4.6f + h2 * 2.2f;
        manta.scale = 1.15f + h3 * 0.78f;
        manta.boundingRadius = 2.6f * manta.scale;
        manta.phase = h1 * 10.0f;
        manta.type = FAUNA_TYPE_MANTA;
        manta.vel = QVector3D(-std::sin(a), 0.0f, std::cos(a)) * manta.cruiseSpeed;
        manta.yaw = std::atan2(manta.vel.x(), manta.vel.z());
        data.mantaAgents.push_back(manta);
    }

    // 3. Глубоководные удильщики в абиссальных ямах
    const auto& pits = ProcMath::getAbyssalPits(seed);
    const int pitCount = std::min<int>(ProcMath::ABYSSAL_PIT_COUNT, static_cast<int>(pits.size()));
    data.anglerAgents.clear();
    data.anglerAgents.reserve(pitCount);

    for (int i = 0; i < pitCount; ++i) {
        const auto& pit = pits[i];
        float h1 = ProcMath::hash3(i, 11, 21, seed + 3313u);
        float h2 = ProcMath::hash3(i, 12, 22, seed + 3313u);

        float ang = h1 * TWO_PI;
        float ax = pit.x + std::cos(ang) * 6.0f;
        float az = pit.z + std::sin(ang) * 6.0f;
        float bottomY = data.collision.sampleHeight(ax, az);
        float ay = bottomY + 5.2f;

        QVector3D pos(ax, ay, az);
        data.collision.resolveSphereCollision(pos, nullptr, 3.0f, 2.6f, 6.0f);

        FaunaAgent angler;
        angler.pos = pos;
        angler.homeCenter = QVector3D(pit.x, std::max(bottomY + 5.5f, pos.y()), pit.z);
        angler.homeRadius = pit.radius * 0.34f;
        angler.preferredDepth = pos.y();
        angler.cruiseSpeed = 1.65f + h2 * 0.55f;
        angler.scale = 2.05f + h1 * 0.45f;
        angler.boundingRadius = 1.35f * angler.scale;
        angler.phase = h1 * 10.0f;
        angler.type = FAUNA_TYPE_ANGLER;
        angler.tint = QVector3D(1.0f, 1.0f, 1.0f);
        angler.vel = QVector3D(-std::sin(ang), 0.0f, std::cos(ang)) * angler.cruiseSpeed;
        angler.yaw = std::atan2(angler.vel.x(), angler.vel.z());
        data.anglerAgents.push_back(angler);
    }

    // 4. Парящие в вышине чайки (часть — над центральной лагуной, остальные — вокруг кекуров и скал)
    constexpr int SEAGULL_COUNT = 34;
    data.seagullAgents.clear();
    data.seagullAgents.reserve(SEAGULL_COUNT);
    const auto& spires = ProcMath::getCentralSpires(seed);

    for (int g = 0; g < SEAGULL_COUNT; ++g) {
        float h1 = ProcMath::hash3(g, 1, 13, seed + 4457u);
        float h2 = ProcMath::hash3(g, 2, 17, seed + 4457u);
        float h3 = ProcMath::hash3(g, 3, 19, seed + 4457u);
        float h4 = ProcMath::hash3(g, 4, 23, seed + 4457u);

        float homeX = 0.0f, homeZ = 0.0f, orbitR = 55.0f;
        float baseAlt = ProcMath::WATER_SURFACE_Y + 18.0f + h3 * 34.0f;

        if (g < 10) {
            // Ближняя стая над центром лагуны — сразу видна при выныривании
            float ang = (TWO_PI * static_cast<float>(g)) / 10.0f + h1 * 0.45f;
            float rCenter = 24.0f + h2 * 85.0f;
            homeX = std::cos(ang) * rCenter;
            homeZ = 10.0f + std::sin(ang) * rCenter;
            orbitR = 42.0f + h4 * 48.0f;
            baseAlt = ProcMath::WATER_SURFACE_Y + 16.0f + h3 * 22.0f;
        } else if (g < 24 && !spires.empty()) {
            // Чайки, парящие в восходящих потоках у высоких скальных кекуров
            const auto& sp = spires[(g - 10) % spires.size()];
            homeX = sp.x;
            homeZ = sp.z;
            orbitR = sp.radius + 26.0f + h4 * 42.0f;
            baseAlt = ProcMath::WATER_SURFACE_Y + 24.0f + h3 * 30.0f;
        } else {
            // Дальние чайки по всей акватории кальдеры
            float ang = h1 * TWO_PI;
            float rCenter = 150.0f + h2 * 260.0f;
            homeX = std::cos(ang) * rCenter;
            homeZ = std::sin(ang) * rCenter;
            orbitR = 65.0f + h4 * 75.0f;
            baseAlt = ProcMath::WATER_SURFACE_Y + 22.0f + h3 * 36.0f;
        }

        float startAng = h2 * TWO_PI;
        float gx = homeX + std::cos(startAng) * (orbitR * 0.78f);
        float gz = homeZ + std::sin(startAng) * (orbitR * 0.78f);
        float groundY = data.collision.sampleHeight(gx, gz);
        float gy = std::max(baseAlt, groundY + 10.0f);

        float dirSign = (g % 2 == 0) ? 1.0f : -1.0f;
        QVector3D tangent(-std::sin(startAng) * dirSign, 0.0f, std::cos(startAng) * dirSign);

        FaunaAgent gull;
        gull.pos = QVector3D(gx, gy, gz);
        gull.homeCenter = QVector3D(homeX, baseAlt, homeZ);
        gull.homeRadius = orbitR;
        gull.preferredDepth = gy; // для чаек хранит целевую высоту парения
        gull.cruiseSpeed = 8.5f + h4 * 4.2f;
        gull.scale = 0.88f + h1 * 0.44f;
        gull.boundingRadius = 1.65f * gull.scale;
        gull.phase = h3 * 16.0f + static_cast<float>(g) * 0.73f;
        gull.type = FAUNA_TYPE_SEAGULL;
        gull.tint = QVector3D(0.96f + h2 * 0.08f, 0.96f + h3 * 0.07f, 0.95f + h4 * 0.08f);
        gull.vel = tangent * gull.cruiseSpeed;
        gull.yaw = std::atan2(gull.vel.x(), gull.vel.z());
        data.seagullAgents.push_back(gull);
    }
}

// ============================================================================
// КОЛОНИИ КРАБОВ НА ПОЛОГИХ ПРИБРЕЖНЫХ СКАЛАХ У ВОДЫ (F3)
// ============================================================================

void WorldGenerator::generateCrabAgents(WorldData& data, uint32_t seed) {
    constexpr int MAX_CRABS = 76;
    constexpr float MIN_Y = ProcMath::WATER_SURFACE_Y - 1.15f;
    constexpr float MAX_Y = ProcMath::WATER_SURFACE_Y + 3.85f;

    data.crabAgents.clear();
    data.crabAgents.reserve(MAX_CRABS);

    const QVector3D crabTints[] = {
        {0.92f, 0.28f, 0.14f}, // ярко-терракотовый
        {0.96f, 0.42f, 0.14f}, // оранжево-коралловый
        {0.78f, 0.22f, 0.16f}, // тёмно-багровый скальный
        {0.88f, 0.50f, 0.24f}, // песочно-янтарный
        {0.84f, 0.30f, 0.20f}  // кирпично-красный
    };

    auto isRockSpotClear = [&](float x, float y, float z, float radius) -> bool {
        if (x * x + z * z > (ProcMath::PLAYABLE_HARD_RADIUS - 8.0f) * (ProcMath::PLAYABLE_HARD_RADIUS - 8.0f)) {
            return false;
        }
        int cx = std::clamp(static_cast<int>(std::floor((x + data.collision.worldHalfSize) / data.collision.chunkSize)),
                            0, data.collision.chunksPerSide - 1);
        int cz = std::clamp(static_cast<int>(std::floor((z + data.collision.worldHalfSize) / data.collision.chunkSize)),
                            0, data.collision.chunksPerSide - 1);
        const int cellIdx = cz * data.collision.chunksPerSide + cx;
        const QVector3D p(x, y + 0.25f, z);
        if (!data.collision.cellSpheres.empty()) {
            for (uint32_t id : data.collision.cellSpheres[cellIdx]) {
                const auto& s = data.collision.spheres[id];
                float rSum = s.radius + radius;
                if ((p - s.center).lengthSquared() < rSum * rSum) return false;
            }
        }
        return true;
    };

    auto isGoodCrabLedge = [&](float wx, float wz, float& outY, QVector3D& outN) -> bool {
        outY = data.collision.sampleHeight(wx, wz);
        if (outY < MIN_Y || outY > MAX_Y) return false;
        outN = data.collision.sampleNormal(wx, wz);
        if (outN.y() < 0.70f) return false;

        // 4-точечная проверка устойчивости полки, чтобы краб не висел на острой кромке
        constexpr float PROBE = 0.85f;
        const float offs[4][2] = {{PROBE, 0.0f}, {-PROBE, 0.0f}, {0.0f, PROBE}, {0.0f, -PROBE}};
        for (const auto& o : offs) {
            float nh = data.collision.sampleHeight(wx + o[0], wz + o[1]);
            if (std::abs(nh - outY) > 0.82f) return false;
            if (data.collision.sampleNormal(wx + o[0], wz + o[1]).y() < 0.56f) return false;
        }
        return isRockSpotClear(wx, outY, wz, 0.65f);
    };

    std::vector<QVector3D> colonyCenters;
    colonyCenters.reserve(40);

    auto trySpawnColony = [&](float lx, float lz, int colonySeedIdx) {
        if (static_cast<int>(data.crabAgents.size()) >= MAX_CRABS) return;

        float ly = 0.0f;
        QVector3D ln;
        if (!isGoodCrabLedge(lx, lz, ly, ln)) return;

        for (const auto& prev : colonyCenters) {
            float dx = lx - prev.x(), dz = lz - prev.z();
            if (dx * dx + dz * dz < 11.0f * 11.0f) return;
        }

        colonyCenters.emplace_back(lx, ly, lz);
        const int members = 1 + static_cast<int>(ProcMath::hash3(colonySeedIdx, 3, 19, seed + 6101u) * 2.95f);

        for (int m = 0; m < members && static_cast<int>(data.crabAgents.size()) < MAX_CRABS; ++m) {
            float cx = lx, cz = lz, cy = ly;
            QVector3D cn = ln;

            if (m > 0) {
                bool foundMember = false;
                for (int att = 0; att < 10; ++att) {
                    float a = ProcMath::hash3(colonySeedIdx, m * 11 + att, 1, seed + 6131u) * TWO_PI;
                    float d = 1.15f + ProcMath::hash3(colonySeedIdx, m * 11 + att, 2, seed + 6131u) * 2.45f;
                    float tx = lx + std::cos(a) * d;
                    float tz = lz + std::sin(a) * d;
                    float ty = 0.0f;
                    QVector3D tn;
                    if (!isGoodCrabLedge(tx, tz, ty, tn)) continue;

                    bool overlap = false;
                    for (const auto& existing : data.crabAgents) {
                        float ex = tx - existing.pos.x(), ez = tz - existing.pos.z();
                        if (ex * ex + ez * ez < 1.05f * 1.05f) {
                            overlap = true;
                            break;
                        }
                    }
                    if (!overlap) {
                        cx = tx; cz = tz; cy = ty; cn = tn;
                        foundMember = true;
                        break;
                    }
                }
                if (!foundMember) continue;
            }

            float h1 = ProcMath::hash3(colonySeedIdx, m, 5, seed + 6173u);
            float h2 = ProcMath::hash3(colonySeedIdx, m, 6, seed + 6173u);
            float h3 = ProcMath::hash3(colonySeedIdx, m, 7, seed + 6173u);

            // Поворачиваем краба преимущественно лицом к воде (вниз по уклону скалы)
            float waterYaw = (cn.x() * cn.x() + cn.z() * cn.z() > 1e-4f)
                                 ? std::atan2(cn.x(), cn.z())
                                 : (h1 * TWO_PI);
            float yaw = waterYaw + (h2 - 0.5f) * 1.6f;

            // Начальный наклон панциря по нормали скалы
            QVector3D fwd(std::sin(yaw), 0.0f, std::cos(yaw));
            QVector3D rgt(std::cos(yaw), 0.0f, -std::sin(yaw));
            float initPitch = ProcMath::clamp(-std::asin(ProcMath::clamp(QVector3D::dotProduct(fwd, cn), -0.7f, 0.7f)), -0.55f, 0.55f);
            float initBank  = ProcMath::clamp(std::asin(ProcMath::clamp(QVector3D::dotProduct(rgt, cn), -0.7f, 0.7f)), -0.55f, 0.55f);

            FaunaAgent crab;
            crab.pos = QVector3D(cx, cy + 0.02f, cz);
            crab.vel = QVector3D(0.0f, 0.0f, 0.0f);
            crab.homeCenter = QVector3D(lx, ly, lz);
            crab.homeRadius = 3.2f + h3 * 2.8f;
            crab.preferredDepth = cy;
            crab.cruiseSpeed = 1.65f + h1 * 1.15f;
            crab.scale = 0.42f + h2 * 0.24f;
            crab.boundingRadius = 1.05f * crab.scale;
            crab.phase = h3 * TWO_PI;
            crab.yaw = yaw;
            crab.pitch = initPitch;
            crab.bank = initBank;
            crab.type = FAUNA_TYPE_CRAB; // дробная часть 0 = стоит на месте на 0-м кадре
            crab.tint = crabTints[static_cast<int>(h1 * 4.99f) % 5] * (0.90f + h3 * 0.18f);

            data.crabAgents.push_back(crab);
        }
    };

    // Проход 1 (приоритетный): пологие прибойные уступы вокруг 22 центральных кекуров-скал
    const auto& spires = ProcMath::getCentralSpires(seed);
    int colonySeq = 0;
    for (size_t si = 0; si < spires.size() && static_cast<int>(data.crabAgents.size()) < MAX_CRABS; ++si) {
        const auto& sp = spires[si];
        const float maxScanR = sp.radius * 2.35f + 16.0f;
        for (int aIdx = 0; aIdx < 24 && static_cast<int>(data.crabAgents.size()) < MAX_CRABS; ++aIdx) {
            float ang = (TWO_PI * static_cast<float>(aIdx)) / 24.0f
                        + ProcMath::hash3(static_cast<int>(si), aIdx, 1, seed + 6203u) * 0.22f;
            float ca = std::cos(ang), sa = std::sin(ang);
            for (float r = 2.0f; r <= maxScanR; r += 2.2f) {
                float wx = sp.x + ca * r;
                float wz = sp.z + sa * r;
                float h = data.collision.sampleHeight(wx, wz);
                if (h >= MIN_Y && h <= MAX_Y) {
                    trySpawnColony(wx, wz, colonySeq++);
                    break;
                }
            }
        }
    }

    // Проход 2: пологие прибрежные полки вдоль внутреннего края кальдеры и мелких островков
    constexpr int RIM_ANGLES = 72;
    for (int aIdx = 0; aIdx < RIM_ANGLES && static_cast<int>(data.crabAgents.size()) < MAX_CRABS; ++aIdx) {
        float ang = (TWO_PI * static_cast<float>(aIdx)) / static_cast<float>(RIM_ANGLES)
        + ProcMath::hash3(aIdx, 9, 3, seed + 6269u) * 0.08f;
        float ca = std::cos(ang), sa = std::sin(ang);
        for (float r = 340.0f; r <= 620.0f; r += 4.5f) {
            float wx = ca * r;
            float wz = sa * r;
            float h = data.collision.sampleHeight(wx, wz);
            if (h >= MIN_Y && h <= MAX_Y) {
                trySpawnColony(wx, wz, colonySeq++);
                break;
            }
        }
    }
}
