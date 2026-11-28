#include "WorldGenerator.h"
#include "Noise.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr float PI     = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

inline int worldToChunkCoord(float v, float halfSize, float chunkSize, int chunksPerSide) {
    int c = static_cast<int>(std::floor((v + halfSize) / chunkSize));
    return std::clamp(c, 0, chunksPerSide - 1);
}

inline float distanceToObbSurface(const QVector3D& p, const OBBCollider& obb) {
    QVector3D d = p - obb.center;
    float dx = QVector3D::dotProduct(d, obb.axisX);
    float dy = QVector3D::dotProduct(d, obb.axisY);
    float dz = QVector3D::dotProduct(d, obb.axisZ);

    float cx = ProcMath::clamp(dx, -obb.halfExtents.x(), obb.halfExtents.x());
    float cy = ProcMath::clamp(dy, -obb.halfExtents.y(), obb.halfExtents.y());
    float cz = ProcMath::clamp(dz, -obb.halfExtents.z(), obb.halfExtents.z());

    QVector3D closest = obb.center + obb.axisX * cx + obb.axisY * cy + obb.axisZ * cz;
    return (p - closest).length();
}

// Ориентированный базис на поверхности дна: right × up == forward (правосторонний)
inline void makeSurfaceBasis(const QVector3D& surfNormal, float yaw,
                             QVector3D& outRight, QVector3D& outUp, QVector3D& outForward) {
    outUp = (surfNormal.lengthSquared() > 1e-6f) ? surfNormal.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    QVector3D hFwd(std::sin(yaw), 0.0f, std::cos(yaw));
    outRight = QVector3D::crossProduct(outUp, hFwd);
    if (outRight.lengthSquared() < 1e-5f) {
        outRight = QVector3D::crossProduct(outUp, QVector3D(1.0f, 0.0f, 0.0f));
    }
    outRight.normalize();
    outForward = QVector3D::crossProduct(outRight, outUp).normalized();
}

// Деревянная балка между двумя точками p0 -> p1 (для затонувших кораблей и сундуков)
void appendTimberSegment(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                         const QVector3D& p0, const QVector3D& p1,
                         float widthA, float widthB,
                         const QVector3D& refAxis,
                         const QVector3D& color, float matType = ENV_MAT_SHIPWOOD) {
    QVector3D axis = p1 - p0;
    float len = axis.length();
    if (len < 1e-4f) return;
    QVector3D dir = axis / len;

    QVector3D side1 = QVector3D::crossProduct(dir, refAxis);
    if (side1.lengthSquared() < 1e-4f) {
        side1 = QVector3D::crossProduct(dir, QVector3D(0.0f, 1.0f, 0.0f));
        if (side1.lengthSquared() < 1e-4f) {
            side1 = QVector3D::crossProduct(dir, QVector3D(1.0f, 0.0f, 0.0f));
        }
    }
    side1.normalize();
    QVector3D side2 = QVector3D::crossProduct(dir, side1).normalized();

    QVector3D h1 = side1 * (widthA * 0.5f);
    QVector3D h2 = side2 * (widthB * 0.5f);

    QVector3D c0 = p0 - h1 - h2;
    QVector3D c1 = p0 + h1 - h2;
    QVector3D c2 = p0 + h1 + h2;
    QVector3D c3 = p0 - h1 + h2;
    QVector3D c4 = p1 - h1 - h2;
    QVector3D c5 = p1 + h1 - h2;
    QVector3D c6 = p1 + h1 + h2;
    QVector3D c7 = p1 - h1 + h2;

    auto addQuad = [&](const QVector3D& a, const QVector3D& b, const QVector3D& c, const QVector3D& d, const QVector3D& n) {
        uint32_t base = static_cast<uint32_t>(verts.size());
        verts.push_back({a, n, color, QVector2D(matType, 0.0f)});
        verts.push_back({b, n, color, QVector2D(matType, 0.0f)});
        verts.push_back({c, n, color, QVector2D(matType, 0.0f)});
        verts.push_back({d, n, color, QVector2D(matType, 0.0f)});
        inds.insert(inds.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };

    addQuad(c0, c1, c5, c4, -side2);
    addQuad(c2, c3, c7, c6,  side2);
    addQuad(c1, c2, c6, c5,  side1);
    addQuad(c3, c0, c4, c7, -side1);
    addQuad(c3, c2, c1, c0, -dir);
    addQuad(c4, c5, c6, c7,  dir);
}

// Обшивочная доска (4 вершины с толщиной и гарантированным внешним CCW-обходом)
void appendPlankStrip(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                      const QVector3D& a0, const QVector3D& a1,
                      const QVector3D& b0, const QVector3D& b1,
                      const QVector3D& outNormal, float thickness,
                      const QVector3D& color, float matType = ENV_MAT_SHIPWOOD) {
    QVector3D n = (outNormal.lengthSquared() > 1e-6f) ? outNormal.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    QVector3D off = n * thickness;

    auto addQuad = [&](const QVector3D& p0, const QVector3D& p1, const QVector3D& p2, const QVector3D& p3,
                       const QVector3D& qn, const QVector3D& col) {
        QVector3D faceN = QVector3D::crossProduct(p1 - p0, p2 - p0)
        + QVector3D::crossProduct(p2 - p0, p3 - p0);
        const bool flip = QVector3D::dotProduct(faceN, qn) < 0.0f;

        uint32_t base = static_cast<uint32_t>(verts.size());
        verts.push_back({p0, qn, col, QVector2D(matType, 0.0f)});
        verts.push_back({p1, qn, col, QVector2D(matType, 0.0f)});
        verts.push_back({p2, qn, col, QVector2D(matType, 0.0f)});
        verts.push_back({p3, qn, col, QVector2D(matType, 0.0f)});
        if (!flip) {
            inds.insert(inds.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        } else {
            inds.insert(inds.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        }
    };

    addQuad(a0 + off, b0 + off, b1 + off, a1 + off,  n, color);
    addQuad(b0, a0, a1, b1, -n, color * 0.78f);

    QVector3D upEdge = QVector3D::crossProduct(b1 - a1, n);
    QVector3D edgeDir = (a1 - a0) + (b1 - b0);
    if (upEdge.lengthSquared() < 1e-6f) {
        upEdge = (edgeDir.lengthSquared() > 1e-6f) ? edgeDir.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    } else {
        upEdge.normalize();
        if (QVector3D::dotProduct(upEdge, edgeDir) < 0.0f) {
            upEdge = -upEdge;
        }
    }
    addQuad(a1, b1, b1 + off, a1 + off,  upEdge, color * 0.85f);
    addQuad(b0, a0, a0 + off, b0 + off, -upEdge, color * 0.85f);
}

// Вспомогательная коробка в локальном ортонормированном базисе (CCW наружу)
void appendLocalBox(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                    const QVector3D& center, const QVector3D& size,
                    const QVector3D& right, const QVector3D& up, const QVector3D& forward,
                    const QVector3D& color, float matType) {
    QVector3D hx = right * (size.x() * 0.5f);
    QVector3D hy = up * (size.y() * 0.5f);
    QVector3D hz = forward * (size.z() * 0.5f);

    auto addQuad = [&](const QVector3D& p0, const QVector3D& p1, const QVector3D& p2, const QVector3D& p3, const QVector3D& n) {
        QVector3D faceN = QVector3D::crossProduct(p1 - p0, p2 - p0)
        + QVector3D::crossProduct(p2 - p0, p3 - p0);
        const bool flip = QVector3D::dotProduct(faceN, n) < 0.0f;
        uint32_t b = static_cast<uint32_t>(verts.size());
        verts.push_back({p0, n, color, QVector2D(matType, 0.0f)});
        verts.push_back({p1, n, color, QVector2D(matType, 0.0f)});
        verts.push_back({p2, n, color, QVector2D(matType, 0.0f)});
        verts.push_back({p3, n, color, QVector2D(matType, 0.0f)});
        if (!flip) {
            inds.insert(inds.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
        } else {
            inds.insert(inds.end(), {b, b + 2, b + 1, b, b + 3, b + 2});
        }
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

// ============================================================================
// ПРОЦЕДУРНЫЕ СУНДУКИ С СОКРОВИЩАМИ И РОССЫПИ ЗОЛОТЫХ МОНЕТ (F1)
// ============================================================================

// Отдельная объёмная золотая монета-дублон (шестигранный диск с гуртом)
void appendCoinDisc(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                    const QVector3D& center, const QVector3D& axisRight,
                    const QVector3D& axisUp, const QVector3D& axisFwd,
                    float radius, float thickness, const QVector3D& color) {
    constexpr int SIDES = 6;
    const float halfT = thickness * 0.5f;
    QVector3D topPts[SIDES];
    QVector3D botPts[SIDES];
    QVector3D radialN[SIDES];

    for (int i = 0; i < SIDES; ++i) {
        float a = (TWO_PI * static_cast<float>(i)) / static_cast<float>(SIDES);
        QVector3D dir = axisRight * std::cos(a) + axisFwd * std::sin(a);
        radialN[i] = dir.normalized();
        topPts[i] = center + dir * radius + axisUp * halfT;
        botPts[i] = center + dir * radius - axisUp * halfT;
    }

    auto emitTri = [&](const QVector3D& p0, const QVector3D& p1, const QVector3D& p2,
                       const QVector3D& n, const QVector3D& col) {
        QVector3D fn = QVector3D::crossProduct(p1 - p0, p2 - p0);
        uint32_t b = static_cast<uint32_t>(verts.size());
        if (QVector3D::dotProduct(fn, n) >= 0.0f) {
            verts.push_back({p0, n, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({p1, n, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({p2, n, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
        } else {
            verts.push_back({p0, n, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({p2, n, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({p1, n, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
        }
        inds.insert(inds.end(), {b, b + 1, b + 2});
    };

    QVector3D topCenter = center + axisUp * (halfT * 1.15f);
    QVector3D botCenter = center - axisUp * halfT;
    QVector3D rimCol = color * 0.86f;

    for (int i = 0; i < SIDES; ++i) {
        int next = (i + 1) % SIDES;
        emitTri(topCenter, topPts[i], topPts[next], axisUp, color);
        emitTri(botCenter, botPts[next], botPts[i], -axisUp, rimCol);

        QVector3D sideN = (radialN[i] + radialN[next]).normalized();
        emitTri(botPts[i], topPts[i], topPts[next], sideN, rimCol);
        emitTri(botPts[i], topPts[next], botPts[next], sideN, rimCol);
    }
}

// Бугристая россыпь/куча золотых монет внутри сундука или у пролома
void appendCoinMound(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                     const QVector3D& origin, const QVector3D& right,
                     const QVector3D& up, const QVector3D& fwd,
                     float halfW, float halfD, float peakH,
                     uint32_t moundSeed) {
    constexpr int NX = 6;
    constexpr int NZ = 5;
    QVector3D grid[(NX + 1) * (NZ + 1)];

    for (int iz = 0; iz <= NZ; ++iz) {
        float vz = (static_cast<float>(iz) / static_cast<float>(NZ)) * 2.0f - 1.0f;
        for (int ix = 0; ix <= NX; ++ix) {
            float vx = (static_cast<float>(ix) / static_cast<float>(NX)) * 2.0f - 1.0f;
            float r2 = vx * vx * 0.85f + vz * vz * 0.92f;
            float dome = std::max(0.0f, 1.0f - r2 * 0.88f);
            float jitter = (ProcMath::hash3(ix, iz, 7, moundSeed) - 0.45f) * 0.14f * peakH;
            float h = peakH * std::pow(dome, 0.72f) + jitter * dome;
            if (ix == 0 || ix == NX || iz == 0 || iz == NZ) h = 0.0f;
            grid[iz * (NX + 1) + ix] = origin + right * (vx * halfW) + fwd * (vz * halfD) + up * std::max(0.0f, h);
        }
    }

    auto emitFacet = [&](const QVector3D& a, const QVector3D& b, const QVector3D& c, uint32_t fid) {
        QVector3D fn = QVector3D::crossProduct(b - a, c - a);
        if (fn.lengthSquared() < 1e-8f) return;
        fn.normalize();
        const bool flip = QVector3D::dotProduct(fn, up) < 0.0f;
        if (flip) fn = -fn;

        float shade = 0.86f + ProcMath::hash3(static_cast<int>(fid), 3, 11, moundSeed) * 0.24f;
        QVector3D col(1.00f * shade, 0.79f * shade, 0.22f * shade);
        uint32_t base = static_cast<uint32_t>(verts.size());
        if (!flip) {
            verts.push_back({a, fn, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({b, fn, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({c, fn, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
        } else {
            verts.push_back({a, fn, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({c, fn, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
            verts.push_back({b, fn, col, QVector2D(ENV_MAT_GOLD, 0.0f)});
        }
        inds.insert(inds.end(), {base, base + 1, base + 2});
    };

    uint32_t fid = 0;
    for (int iz = 0; iz < NZ; ++iz) {
        for (int ix = 0; ix < NX; ++ix) {
            const QVector3D& p00 = grid[ iz      * (NX + 1) + ix];
            const QVector3D& p10 = grid[ iz      * (NX + 1) + ix + 1];
            const QVector3D& p01 = grid[(iz + 1) * (NX + 1) + ix];
            const QVector3D& p11 = grid[(iz + 1) * (NX + 1) + ix + 1];
            emitFacet(p00, p01, p11, fid++);
            emitFacet(p00, p11, p10, fid++);
        }
    }
}

// Полуцилиндрическая (арочная) крышка сундука в заданном базисе:
// hingeOrigin — центр задней петли, крышка простирается от z = 0 до z = +lidDepth, y >= 0
void appendArchedChestLid(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                          const QVector3D& hingeOrigin,
                          const QVector3D& rAxis, const QVector3D& uAxis, const QVector3D& fAxis,
                          float width, float lidDepth, float archHeight,
                          const QVector3D& woodDark, const QVector3D& woodLight,
                          const QVector3D& ironCol, bool brokenLid) {
    constexpr int STAVES = 6;
    const float halfW = width * 0.5f;
    const float halfD = lidDepth * 0.5f;

    auto lidPoint = [&](float lx, float angle) -> QVector3D {
        // angle: 0 (задняя кромка z=0) .. PI (передняя кромка z=lidDepth)
        float lz = halfD * (1.0f - std::cos(angle));
        float ly = archHeight * std::sin(angle);
        return hingeOrigin + rAxis * lx + uAxis * ly + fAxis * lz;
    };

    // Деревянные доски арочной крышки
    for (int i = 0; i < STAVES; ++i) {
        if (brokenLid && i == 4) continue; // выбитая доска в разбитой крышке
        float a0 = (PI * static_cast<float>(i)) / static_cast<float>(STAVES);
        float a1 = (PI * static_cast<float>(i + 1)) / static_cast<float>(STAVES);
        float aMid = 0.5f * (a0 + a1);
        float xMin = -halfW;
        float xMax = (brokenLid && i == 3) ? (halfW * 0.25f) : halfW;

        QVector3D outN = (uAxis * std::sin(aMid) - fAxis * std::cos(aMid)).normalized();
        QVector3D col = (i % 2 == 0) ? woodDark : woodLight;
        appendPlankStrip(verts, inds,
                         lidPoint(xMin, a0), lidPoint(xMin, a1),
                         lidPoint(xMax, a0), lidPoint(xMax, a1),
                         outN, 0.055f, col, ENV_MAT_SHIPWOOD);
    }

    // Кованые железные обручи крышки (по краям и в центре)
    const float bandXs[3] = {-halfW + 0.07f, 0.0f, halfW - 0.07f};
    for (int b = 0; b < 3; ++b) {
        if (brokenLid && b == 2) continue;
        float bx = bandXs[b];
        for (int i = 0; i < STAVES; ++i) {
            float a0 = (PI * static_cast<float>(i)) / static_cast<float>(STAVES);
            float a1 = (PI * static_cast<float>(i + 1)) / static_cast<float>(STAVES);
            float aMid = 0.5f * (a0 + a1);
            QVector3D outN = (uAxis * std::sin(aMid) - fAxis * std::cos(aMid)).normalized();
            QVector3D pA0 = lidPoint(bx - 0.045f, a0) + outN * 0.052f;
            QVector3D pA1 = lidPoint(bx - 0.045f, a1) + outN * 0.052f;
            QVector3D pB0 = lidPoint(bx + 0.045f, a0) + outN * 0.052f;
            QVector3D pB1 = lidPoint(bx + 0.045f, a1) + outN * 0.052f;
            appendPlankStrip(verts, inds, pA0, pA1, pB0, pB1, outN, 0.024f, ironCol, ENV_MAT_IRON);
        }
    }

    // Полукруглые торцевые заглушки крышки (левый и правый)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        if (brokenLid && sideIdx == 1) continue;
        float sx = (sideIdx == 0) ? (-halfW + 0.025f) : (halfW - 0.025f);
        QVector3D sideN = (sideIdx == 0) ? -rAxis : rAxis;
        QVector3D baseCenter = hingeOrigin + rAxis * sx + fAxis * halfD;
        for (int i = 0; i < STAVES; ++i) {
            float a0 = (PI * static_cast<float>(i)) / static_cast<float>(STAVES);
            float a1 = (PI * static_cast<float>(i + 1)) / static_cast<float>(STAVES);
            QVector3D p1 = lidPoint(sx, a0);
            QVector3D p2 = lidPoint(sx, a1);
            // Наружная и внутренняя сторона торца
            for (float dirSign : {1.0f, -1.0f}) {
                QVector3D n = sideN * dirSign;
                QVector3D off = sideN * (dirSign > 0.0f ? 0.024f : -0.024f);
                QVector3D a = baseCenter + off;
                QVector3D b = p1 + off;
                QVector3D c = p2 + off;
                QVector3D fn = QVector3D::crossProduct(b - a, c - a);
                uint32_t base = static_cast<uint32_t>(verts.size());
                QVector3D col = (dirSign > 0.0f) ? woodLight : (woodDark * 0.80f);
                if (QVector3D::dotProduct(fn, n) >= 0.0f) {
                    verts.push_back({a, n, col, QVector2D(ENV_MAT_SHIPWOOD, 0.0f)});
                    verts.push_back({b, n, col, QVector2D(ENV_MAT_SHIPWOOD, 0.0f)});
                    verts.push_back({c, n, col, QVector2D(ENV_MAT_SHIPWOOD, 0.0f)});
                } else {
                    verts.push_back({a, n, col, QVector2D(ENV_MAT_SHIPWOOD, 0.0f)});
                    verts.push_back({c, n, col, QVector2D(ENV_MAT_SHIPWOOD, 0.0f)});
                    verts.push_back({b, n, col, QVector2D(ENV_MAT_SHIPWOOD, 0.0f)});
                }
                inds.insert(inds.end(), {base, base + 1, base + 2});
            }
        }
    }
}

// Сборка одного сундука (раскрытого или разбитого) + россыпи монет и обломков по рельефу дна
void appendTreasureChest(WorldData& data,
                         const QVector3D& groundPos, const QVector3D& groundNormal,
                         float yaw, bool isSmashed, uint32_t chestSeed) {
    auto& verts = data.propVertices;
    auto& inds  = data.propIndices;

    QVector3D cRight, cUp, cFwd;
    makeSurfaceBasis(groundNormal, yaw, cRight, cUp, cFwd);

    const float hScale = 0.90f + ProcMath::hash3(static_cast<int>(chestSeed), 1, 3, chestSeed) * 0.28f;
    const float W = 1.48f * hScale; // ширина (по X)
    const float D = 0.94f * hScale; // глубина (по Z)
    const float H = 0.72f * hScale; // высота короба (по Y)
    const float T = 0.065f * hScale;
    const float halfW = W * 0.5f;
    const float halfD = D * 0.5f;

    // Небольшое погружение дна сундука в песок для плотной посадки
    QVector3D baseOrigin = groundPos - cUp * (0.08f * hScale);

    auto toWorld = [&](float lx, float ly, float lz) -> QVector3D {
        return baseOrigin + cRight * lx + cUp * ly + cFwd * lz;
    };

    const QVector3D woodDark(0.24f, 0.14f, 0.08f);
    const QVector3D woodLight(0.35f, 0.22f, 0.13f);
    const QVector3D ironCol(0.18f, 0.20f, 0.23f);
    const QVector3D goldWarm(1.00f, 0.80f, 0.23f);

    // 1. Днище сундука
    appendLocalBox(verts, inds, toWorld(0.0f, T * 0.5f, 0.0f),
                   QVector3D(W, T, D), cRight, cUp, cFwd, woodDark, ENV_MAT_SHIPWOOD);

    // 2. Задняя стенка (целая у обоих вариантов)
    appendLocalBox(verts, inds, toWorld(0.0f, H * 0.5f, -halfD + T * 0.5f),
                   QVector3D(W, H, T), cRight, cUp, cFwd, woodDark, ENV_MAT_SHIPWOOD);

    // 3. Левая стенка
    appendLocalBox(verts, inds, toWorld(-halfW + T * 0.5f, H * 0.5f, 0.0f),
                   QVector3D(T, H, D - T * 2.0f), cRight, cUp, cFwd, woodLight, ENV_MAT_SHIPWOOD);

    // 4. Правая и передняя стенки (у разбитого сундука проломлены)
    if (!isSmashed) {
        appendLocalBox(verts, inds, toWorld(halfW - T * 0.5f, H * 0.5f, 0.0f),
                       QVector3D(T, H, D - T * 2.0f), cRight, cUp, cFwd, woodLight, ENV_MAT_SHIPWOOD);
        appendLocalBox(verts, inds, toWorld(0.0f, H * 0.5f, halfD - T * 0.5f),
                       QVector3D(W, H, T), cRight, cUp, cFwd, woodDark, ENV_MAT_SHIPWOOD);
    } else {
        // У разбитого сундука правая стенка обломана наискось, а передняя выбита почти полностью
        appendLocalBox(verts, inds, toWorld(halfW - T * 0.5f, H * 0.36f, -halfD * 0.30f),
                       QVector3D(T, H * 0.72f, D * 0.54f), cRight, cUp, cFwd, woodLight, ENV_MAT_SHIPWOOD);
        // Левый обломок передней стенки
        appendLocalBox(verts, inds, toWorld(-halfW * 0.62f, H * 0.34f, halfD - T * 0.5f),
                       QVector3D(W * 0.36f, H * 0.68f, T), cRight, cUp, cFwd, woodDark, ENV_MAT_SHIPWOOD);
        // Низкий порожек спереди, через который высыпались монеты
        appendLocalBox(verts, inds, toWorld(halfW * 0.16f, H * 0.13f, halfD - T * 0.5f),
                       QVector3D(W * 0.64f, H * 0.24f, T), cRight, cUp, cFwd, woodDark * 0.90f, ENV_MAT_SHIPWOOD);
    }

    // 5. Кованые железные обвязки, угловые стойки и замочная накладка
    const float bandY[2] = {H * 0.22f, H * 0.80f};
    for (int b = 0; b < 2; ++b) {
        // Задняя полоса
        appendLocalBox(verts, inds, toWorld(0.0f, bandY[b], -halfD - 0.012f),
                       QVector3D(W + 0.04f, 0.075f * hScale, 0.028f), cRight, cUp, cFwd, ironCol, ENV_MAT_IRON);
        // Левая полоса
        appendLocalBox(verts, inds, toWorld(-halfW - 0.012f, bandY[b], 0.0f),
                       QVector3D(0.028f, 0.075f * hScale, D + 0.04f), cRight, cUp, cFwd, ironCol, ENV_MAT_IRON);

        if (!isSmashed) {
            appendLocalBox(verts, inds, toWorld(halfW + 0.012f, bandY[b], 0.0f),
                           QVector3D(0.028f, 0.075f * hScale, D + 0.04f), cRight, cUp, cFwd, ironCol, ENV_MAT_IRON);
            appendLocalBox(verts, inds, toWorld(0.0f, bandY[b], halfD + 0.012f),
                           QVector3D(W + 0.04f, 0.075f * hScale, 0.028f), cRight, cUp, cFwd, ironCol, ENV_MAT_IRON);
        } else if (b == 0) {
            // Погнутая оторванная полоса на правом обломке
            QVector3D p0 = toWorld(halfW + 0.01f, bandY[0], -halfD);
            QVector3D p1 = toWorld(halfW + 0.24f, bandY[0] * 0.55f, halfD * 0.55f);
            appendTimberSegment(verts, inds, p0, p1, 0.03f, 0.07f * hScale, cUp, ironCol, ENV_MAT_IRON);
        }
    }

    // Угловые вертикальные накладки
    const float corners[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}};
    for (int c = 0; c < 4; ++c) {
        if (isSmashed && c == 3) continue;
        float cx = corners[c][0] * halfW;
        float cz = corners[c][1] * halfD;
        float ch = (isSmashed && c >= 1) ? (H * 0.68f) : H;
        appendLocalBox(verts, inds, toWorld(cx, ch * 0.5f, cz),
                       QVector3D(0.09f * hScale, ch + 0.02f, 0.09f * hScale),
                       cRight, cUp, cFwd, ironCol, ENV_MAT_IRON);
    }

    if (!isSmashed) {
        // Замочная скважина / накладка спереди
        appendLocalBox(verts, inds, toWorld(0.0f, H * 0.74f, halfD + 0.028f),
                       QVector3D(0.24f * hScale, 0.26f * hScale, 0.05f * hScale),
                       cRight, cUp, cFwd, ironCol * 1.15f, ENV_MAT_IRON);
    }

    // 6. Крышка сундука
    const float archH = 0.34f * hScale;
    if (!isSmashed) {
        // Откинута назад на 102..126 градусов вокруг задней петли
        float openAng = (102.0f + ProcMath::hash3(static_cast<int>(chestSeed), 5, 9, chestSeed) * 24.0f) * (PI / 180.0f);
        float ca = std::cos(openAng);
        float sa = std::sin(openAng);
        QVector3D lidFwd = (cFwd * ca + cUp * sa).normalized();
        QVector3D lidUp  = (cUp * ca - cFwd * sa).normalized();
        QVector3D hingeOrigin = toWorld(0.0f, H, -halfD + T * 0.3f);
        appendArchedChestLid(verts, inds, hingeOrigin, cRight, lidUp, lidFwd,
                             W + 0.02f, D, archH, woodDark, woodLight, ironCol, false);
    } else {
        // Оторванная крышка валяется рядом на песке (перевёрнутая или на боку)
        float lidAng = yaw + 1.15f + (ProcMath::hash3(static_cast<int>(chestSeed), 8, 13, chestSeed) - 0.5f) * 1.2f;
        float lidDist = 1.35f + ProcMath::hash3(static_cast<int>(chestSeed), 9, 14, chestSeed) * 0.95f;
        float lx = groundPos.x() + std::sin(lidAng) * lidDist;
        float lz = groundPos.z() + std::cos(lidAng) * lidDist;
        float ly = data.collision.sampleHeight(lx, lz);
        QVector3D lNorm = data.collision.sampleNormal(lx, lz);
        QVector3D lR, lU, lF;
        makeSurfaceBasis(lNorm, lidAng + 0.8f, lR, lU, lF);

        // Кладём крышку дугой вниз или слегка наклонённой на песке
        bool upsideDown = ProcMath::hash3(static_cast<int>(chestSeed), 10, 15, chestSeed) > 0.40f;
        QVector3D lidOrigin(lx, ly + (upsideDown ? (archH * 0.88f) : 0.02f), lz);
        if (upsideDown) {
            lU = -lU;
            lR = -lR; // сохраняем правосторонность
        }
        appendArchedChestLid(verts, inds, lidOrigin - lF * (D * 0.5f), lR, lU, lF,
                             W, D, archH, woodDark, woodLight, ironCol, true);

        // Разбросанные щепки и сломанные доски перед проломом
        for (int p = 0; p < 5; ++p) {
            float hp1 = ProcMath::hash3(static_cast<int>(chestSeed), p, 21, chestSeed);
            float hp2 = ProcMath::hash3(static_cast<int>(chestSeed), p, 22, chestSeed);
            float hp3 = ProcMath::hash3(static_cast<int>(chestSeed), p, 23, chestSeed);
            float spreadA = (hp1 - 0.35f) * 1.65f;
            float distP = 0.85f + hp2 * 1.85f;
            QVector3D dirW = (cFwd * std::cos(spreadA) + cRight * std::sin(spreadA)).normalized();
            float px = groundPos.x() + dirW.x() * distP;
            float pz = groundPos.z() + dirW.z() * distP;
            float py = data.collision.sampleHeight(px, pz);
            QVector3D pN = data.collision.sampleNormal(px, pz);
            QVector3D pR, pU, pF;
            makeSurfaceBasis(pN, yaw + hp3 * TWO_PI, pR, pU, pF);
            float pLen = (0.48f + hp3 * 0.55f) * hScale;
            float pWid = (0.14f + hp1 * 0.10f) * hScale;
            appendLocalBox(verts, inds, QVector3D(px, py, pz) + pU * 0.035f,
                           QVector3D(pWid, 0.048f, pLen), pR, pU, pF,
                           (p % 2 == 0) ? woodLight : woodDark, ENV_MAT_SHIPWOOD);
        }
    }

    // 7. Горка золотых монет внутри сундука (и вытекающий язык золота у разбитого)
    const float moundBaseY = isSmashed ? (T + 0.04f) : (H * 0.54f);
    const float moundPeak  = isSmashed ? (0.38f * hScale) : (0.34f * hScale);
    appendCoinMound(verts, inds, toWorld(0.0f, moundBaseY, 0.0f),
                    cRight, cUp, cFwd, halfW - T * 0.8f, halfD - T * 0.8f, moundPeak, chestSeed + 31u);

    if (isSmashed) {
        // Дополнительная кучка высыпавшегося золота прямо на грунте перед проломом
        QVector3D spillPos = groundPos + cFwd * (halfD + 0.36f * hScale) + cRight * (0.14f * hScale);
        spillPos.setY(data.collision.sampleHeight(spillPos.x(), spillPos.z()) - 0.02f);
        QVector3D spN = data.collision.sampleNormal(spillPos.x(), spillPos.z());
        QVector3D spR, spU, spF;
        makeSurfaceBasis(spN, yaw + 0.25f, spR, spU, spF);
        appendCoinMound(verts, inds, spillPos, spR, spU, spF,
                        0.68f * hScale, 0.62f * hScale, 0.24f * hScale, chestSeed + 67u);
    }

    // 8. Несколько крупных блестящих дублонов поверх горки внутри сундука
    for (int c = 0; c < 9; ++c) {
        float h1 = ProcMath::hash3(static_cast<int>(chestSeed), c, 41, chestSeed);
        float h2 = ProcMath::hash3(static_cast<int>(chestSeed), c, 42, chestSeed);
        float h3 = ProcMath::hash3(static_cast<int>(chestSeed), c, 43, chestSeed);
        float lx = (h1 - 0.5f) * (W - 0.28f);
        float lz = (h2 - 0.5f) * (D - 0.24f);
        float rNorm = std::sqrt((lx * lx) / std::max(halfW * halfW, 0.05f) + (lz * lz) / std::max(halfD * halfD, 0.05f));
        float ly = moundBaseY + moundPeak * std::max(0.15f, 1.0f - rNorm * 0.72f) + 0.015f;

        QVector3D coinUp = (cUp + cRight * ((h3 - 0.5f) * 0.55f) + cFwd * ((h1 - 0.5f) * 0.55f)).normalized();
        QVector3D coinR, coinU, coinF;
        makeSurfaceBasis(coinUp, h2 * TWO_PI, coinR, coinU, coinF);
        float coinRVal = (0.068f + h3 * 0.028f) * hScale;
        QVector3D col = goldWarm * (0.90f + h1 * 0.16f);
        appendCoinDisc(verts, inds, toWorld(lx, ly, lz), coinR, coinU, coinF, coinRVal, 0.022f, col);
    }

    // 9. Россыпь отдельных золотых монет по реальному рельефу дна вокруг сундука
    const int coinCount = isSmashed ? 34 : 20;
    for (int c = 0; c < coinCount; ++c) {
        float h1 = ProcMath::hash3(static_cast<int>(chestSeed), c, 71, chestSeed);
        float h2 = ProcMath::hash3(static_cast<int>(chestSeed), c, 72, chestSeed);
        float h3 = ProcMath::hash3(static_cast<int>(chestSeed), c, 73, chestSeed);

        // Веер россыпи преимущественно перед передним проломом / фасадом сундука
        float fanHalf = isSmashed ? 1.55f : 1.15f;
        float relAng = (h1 * 2.0f - 1.0f) * fanHalf + (isSmashed ? 0.18f : 0.0f);
        float minD = halfD + 0.18f * hScale;
        float maxD = (isSmashed ? 3.15f : 2.10f) * hScale;
        float dist = minD + std::pow(h2, 0.85f) * (maxD - minD);

        QVector3D dirW = (cFwd * std::cos(relAng) + cRight * std::sin(relAng)).normalized();
        float cx = groundPos.x() + dirW.x() * dist;
        float cz = groundPos.z() + dirW.z() * dist;
        float cy = data.collision.sampleHeight(cx, cz);
        QVector3D sNorm = data.collision.sampleNormal(cx, cz);

        // Лёгкий индивидуальный наклон каждой монеты, чтобы они вспыхивали под разными углами
        QVector3D tiltedN = (sNorm + cRight * ((h3 - 0.5f) * 0.24f) + cFwd * ((h1 - 0.5f) * 0.24f)).normalized();
        QVector3D mR, mU, mF;
        makeSurfaceBasis(tiltedN, h3 * TWO_PI, mR, mU, mF);

        float coinRad = (0.064f + h3 * 0.032f) * hScale;
        float coinThk = 0.022f;
        QVector3D coinPos(cx, cy + coinThk * 0.58f, cz);
        QVector3D coinCol = goldWarm * (0.86f + h2 * 0.20f);
        appendCoinDisc(verts, inds, coinPos, mR, mU, mF, coinRad, coinThk, coinCol);
    }
}
} // namespace

// ============================================================================
// ЗАТОНУВШИЕ КОРАБЛИ (5 типов, 14 судов + сундуки с золотыми монетами)
// ============================================================================

void WorldGenerator::appendBox(std::vector<EnvVertex>& verts, std::vector<uint32_t>& inds,
                               const QVector3D& center, const QVector3D& size,
                               const QVector3D& right, const QVector3D& up, const QVector3D& forward,
                               const QVector3D& color, float matType) {
    appendLocalBox(verts, inds, center, size, right, up, forward, color, matType);
}

void WorldGenerator::generateShipwrecks(WorldData& data, uint32_t seed) {
    constexpr int NUM_SHIPS = 14;
    const auto& pits = ProcMath::getAbyssalPits(seed);

    struct HullParams {
        float length;
        float halfBeam;
        float depth;
        float bowSharpness;
        float sternWidthFactor;
        float poopRise;
        float forecastleRise;
        float tumblehome;
        int   ribCount;
        int   mastCount;
        bool  hasBowsprit;
        bool  hasSternGallery;
        QVector3D woodDark;
        QVector3D woodLight;
        QVector3D woodTrim;
    };

    auto buildShipSection = [&](const QVector3D& origin,
                                const QVector3D& rAxis, const QVector3D& uAxis, const QVector3D& fAxis,
                                const HullParams& hp, float uMin, float uMax,
                                bool buildBow, bool buildStern, bool brokenFront, bool brokenBack,
                                uint32_t shipSeed) {
        auto toWorld = [&](float lx, float ly, float lz) -> QVector3D {
            return origin + rAxis * lx + uAxis * ly + fAxis * lz;
        };

        auto beamAt = [&](float u) -> float {
            if (u >= 0.0f) {
                float bowShape = 1.0f - std::pow(u, hp.bowSharpness);
                return hp.halfBeam * std::max(0.03f, bowShape);
            } else {
                float k = -u;
                float sternShape = 1.0f - (1.0f - hp.sternWidthFactor) * std::pow(k, 1.85f);
                return hp.halfBeam * sternShape;
            }
        };

        auto sheerHeightAt = [&](float u) -> float {
            float sternLift = ProcMath::smoothstep(-0.25f, -1.0f, u) * hp.poopRise;
            float bowLift   = ProcMath::smoothstep(0.30f,   1.0f, u) * hp.forecastleRise;
            float curveDip  = 0.14f * hp.depth * (u * u);
            return hp.depth + curveDip + sternLift + bowLift;
        };

        auto ribPointLocal = [&](float u, float s, float side) -> QVector3D {
            float z = u * (hp.length * 0.5f);
            float hb = beamAt(u);
            float hTop = sheerHeightAt(u);

            float keelRise = (u < -0.55f) ? (std::pow((-u - 0.55f) / 0.45f, 1.8f) * hp.depth * 0.28f)
                             : (u >  0.65f) ? (std::pow((u - 0.65f) / 0.35f, 1.9f) * hp.depth * 0.22f)
                                           : 0.0f;

            float flare = std::sin(s * PI * 0.68f);
            float tumble = 1.0f - hp.tumblehome * std::pow(std::max(0.0f, s - 0.62f) / 0.38f, 1.7f);
            float x = side * hb * flare * tumble;
            float y = keelRise + (hTop - keelRise) * std::pow(s, 1.28f);
            return QVector3D(x, y, z);
        };

        float zStart = uMin * (hp.length * 0.5f);
        float zEnd   = uMax * (hp.length * 0.5f);
        appendTimberSegment(data.propVertices, data.propIndices,
                            toWorld(0.0f, 0.0f, zStart), toWorld(0.0f, 0.0f, zEnd),
                            0.58f, 0.72f, uAxis, hp.woodDark);
        appendTimberSegment(data.propVertices, data.propIndices,
                            toWorld(0.0f, 0.52f, zStart + 0.4f), toWorld(0.0f, 0.52f, zEnd - 0.4f),
                            0.42f, 0.36f, uAxis, hp.woodLight * 0.85f);

        constexpr int RIB_SEGS = 5;
        int secRibs = std::max(5, static_cast<int>(std::round(hp.ribCount * (uMax - uMin) * 0.5f)));

        std::vector<float> ribU(secRibs);
        for (int r = 0; r < secRibs; ++r) {
            float fr = static_cast<float>(r) / static_cast<float>(secRibs - 1);
            ribU[r] = ProcMath::mix(uMin + 0.03f, uMax - 0.03f, fr);
        }

        float breachU1 = -0.35f + ProcMath::hash3(static_cast<int>(shipSeed), 1, 9, seed) * 0.75f;
        float breachSide1 = (ProcMath::hash3(static_cast<int>(shipSeed), 2, 9, seed) > 0.5f) ? 1.0f : -1.0f;
        float breachU2 = -0.60f + ProcMath::hash3(static_cast<int>(shipSeed), 3, 9, seed) * 1.10f;

        for (int r = 0; r < secRibs; ++r) {
            float u = ribU[r];
            for (float side : {-1.0f, 1.0f}) {
                float hRot = ProcMath::hash3(static_cast<int>(shipSeed), r, (side > 0 ? 1 : 2), seed + 91u);
                int maxSeg = RIB_SEGS;
                if (std::abs(u - breachU1) < 0.22f && side == breachSide1 && hRot < 0.62f) {
                    maxSeg = 2 + (r % 2);
                } else if (brokenFront && r == secRibs - 1 && hRot < 0.55f) {
                    maxSeg = 3;
                } else if (brokenBack && r == 0 && hRot < 0.55f) {
                    maxSeg = 3;
                }

                for (int sg = 0; sg < maxSeg; ++sg) {
                    float s0 = static_cast<float>(sg) / RIB_SEGS;
                    float s1 = static_cast<float>(sg + 1) / RIB_SEGS;
                    QVector3D l0 = ribPointLocal(u, s0, side);
                    QVector3D l1 = ribPointLocal(u, s1, side);
                    appendTimberSegment(data.propVertices, data.propIndices,
                                        toWorld(l0.x(), l0.y(), l0.z()),
                                        toWorld(l1.x(), l1.y(), l1.z()),
                                        0.30f, 0.34f, fAxis, hp.woodLight);
                }

                if (r + 1 < secRibs) {
                    float uNext = ribU[r + 1];
                    float uMid = 0.5f * (u + uNext);
                    for (int sg = 0; sg < RIB_SEGS; ++sg) {
                        float ph = ProcMath::hash3(static_cast<int>(shipSeed), r * 7 + sg, (side > 0 ? 5 : 6), seed + 173u);
                        bool inBreach1 = (std::abs(uMid - breachU1) < 0.28f && side == breachSide1 && sg >= 1);
                        bool inBreach2 = (std::abs(uMid - breachU2) < 0.20f && side == -breachSide1 && sg >= 2);
                        bool weatheredGap = (sg >= 3 && ph < 0.34f) || (sg == 2 && ph < 0.24f) || (sg <= 1 && ph < 0.14f);
                        if (inBreach1 || inBreach2 || weatheredGap) continue;

                        float s0 = static_cast<float>(sg) / RIB_SEGS;
                        float s1 = static_cast<float>(sg + 1) / RIB_SEGS;

                        QVector3D la0 = ribPointLocal(u,     s0, side);
                        QVector3D la1 = ribPointLocal(u,     s1, side);
                        QVector3D lb0 = ribPointLocal(uNext, s0, side);
                        QVector3D lb1 = ribPointLocal(uNext, s1, side);

                        QVector3D wa0 = toWorld(la0.x(), la0.y(), la0.z());
                        QVector3D wa1 = toWorld(la1.x(), la1.y(), la1.z());
                        QVector3D wb0 = toWorld(lb0.x(), lb0.y(), lb0.z());
                        QVector3D wb1 = toWorld(lb1.x(), lb1.y(), lb1.z());

                        QVector3D edgeZ = wb0 - wa0;
                        QVector3D edgeS = wa1 - wa0;
                        QVector3D outN = QVector3D::crossProduct(edgeS, edgeZ) * side;
                        if (outN.lengthSquared() < 1e-4f) outN = rAxis * side;
                        QVector3D plankCol = (sg % 2 == 0) ? hp.woodDark : (hp.woodLight * 0.88f);
                        appendPlankStrip(data.propVertices, data.propIndices, wa0, wa1, wb0, wb1, outN, 0.16f, plankCol);
                    }
                }
            }

            float deckS = 0.78f;
            QVector3D pL = ribPointLocal(u, deckS, -1.0f);
            QVector3D pR = ribPointLocal(u, deckS,  1.0f);
            float beamHash = ProcMath::hash3(static_cast<int>(shipSeed), r, 33, seed + 251u);
            if (beamHash > 0.22f) {
                appendTimberSegment(data.propVertices, data.propIndices,
                                    toWorld(pL.x(), pL.y(), pL.z()),
                                    toWorld(pR.x(), pR.y(), pR.z()),
                                    0.28f, 0.30f, uAxis, hp.woodDark);
            }

            if (r + 1 < secRibs) {
                float uNext = ribU[r + 1];
                bool isCargoHatch = (u > -0.22f && u < 0.28f && beamHash < 0.72f);
                if (!isCargoHatch && beamHash > 0.35f) {
                    QVector3D qL0 = ribPointLocal(u,     deckS, -0.88f);
                    QVector3D qR0 = ribPointLocal(u,     deckS,  0.88f);
                    QVector3D qL1 = ribPointLocal(uNext, deckS, -0.88f);
                    QVector3D qR1 = ribPointLocal(uNext, deckS,  0.88f);
                    appendPlankStrip(data.propVertices, data.propIndices,
                                     toWorld(qL0.x(), qL0.y(), qL0.z()),
                                     toWorld(qR0.x(), qR0.y(), qR0.z()),
                                     toWorld(qL1.x(), qL1.y(), qL1.z()),
                                     toWorld(qR1.x(), qR1.y(), qR1.z()),
                                     uAxis, 0.14f, hp.woodLight * 0.82f);
                }
            }
        }

        for (int r = 0; r + 1 < secRibs; ++r) {
            for (float side : {-1.0f, 1.0f}) {
                float gh = ProcMath::hash3(static_cast<int>(shipSeed), r, (side > 0 ? 71 : 72), seed);
                if (std::abs(ribU[r] - breachU1) < 0.24f && side == breachSide1) continue;
                if (gh < 0.18f) continue;
                QVector3D g0 = ribPointLocal(ribU[r],     1.0f, side);
                QVector3D g1 = ribPointLocal(ribU[r + 1], 1.0f, side);
                appendTimberSegment(data.propVertices, data.propIndices,
                                    toWorld(g0.x(), g0.y(), g0.z()),
                                    toWorld(g1.x(), g1.y(), g1.z()),
                                    0.32f, 0.26f, uAxis, hp.woodTrim);
            }
        }

        if (buildBow) {
            float zBowBase = hp.length * 0.46f;
            float bowH = sheerHeightAt(1.0f);
            QVector3D stemPts[5] = {
                toWorld(0.0f, 0.0f,          zBowBase),
                toWorld(0.0f, bowH * 0.28f,  zBowBase + hp.length * 0.055f),
                toWorld(0.0f, bowH * 0.62f,  zBowBase + hp.length * 0.105f),
                toWorld(0.0f, bowH * 0.94f,  zBowBase + hp.length * 0.135f),
                toWorld(0.0f, bowH * 1.12f,  zBowBase + hp.length * 0.165f)
            };
            for (int k = 0; k < 4; ++k) {
                appendTimberSegment(data.propVertices, data.propIndices,
                                    stemPts[k], stemPts[k + 1], 0.48f, 0.56f, rAxis, hp.woodDark);
            }

            float uLast = ribU.back();
            for (float side : {-1.0f, 1.0f}) {
                for (int sg = 1; sg <= 4; ++sg) {
                    float s = static_cast<float>(sg) / 4.5f;
                    QVector3D rPt = ribPointLocal(uLast, s, side);
                    appendTimberSegment(data.propVertices, data.propIndices,
                                        toWorld(rPt.x(), rPt.y(), rPt.z()),
                                        stemPts[std::min(4, sg)],
                                        0.22f, 0.24f, uAxis, hp.woodLight * 0.92f);
                }
            }

            if (hp.hasBowsprit) {
                float bowspritLen = hp.length * (0.28f + 0.08f * ProcMath::hash3(static_cast<int>(shipSeed), 41, 1, seed));
                QVector3D bsRoot = toWorld(0.0f, bowH * 0.86f, zBowBase - 1.2f);
                QVector3D bsTip  = toWorld(0.0f, bowH * 0.86f + bowspritLen * 0.36f, zBowBase + bowspritLen);
                appendTimberSegment(data.propVertices, data.propIndices, bsRoot, bsTip, 0.38f, 0.38f, rAxis, hp.woodTrim);
                QVector3D yardCenter = ProcMath::mix(bsRoot, bsTip, 0.58f);
                appendTimberSegment(data.propVertices, data.propIndices,
                                    yardCenter - rAxis * (hp.halfBeam * 0.95f),
                                    yardCenter + rAxis * (hp.halfBeam * 0.95f),
                                    0.20f, 0.20f, uAxis, hp.woodLight);
            }
        }

        if (buildStern) {
            float zStern = -hp.length * 0.5f;
            float sternH = sheerHeightAt(-1.0f);
            float sternW = beamAt(-1.0f);

            QVector3D spBot = toWorld(0.0f, 0.0f, zStern + 0.4f);
            QVector3D spTop = toWorld(0.0f, sternH * 0.98f, zStern - 1.1f);
            appendTimberSegment(data.propVertices, data.propIndices, spBot, spTop, 0.48f, 0.56f, rAxis, hp.woodDark);

            float rudderAng = (ProcMath::hash3(static_cast<int>(shipSeed), 51, 2, seed) - 0.5f) * 0.9f;
            QVector3D rudDir = (-fAxis * std::cos(rudderAng) + rAxis * std::sin(rudderAng)).normalized();
            QVector3D rMid = ProcMath::mix(spBot, spTop, 0.36f) + rudDir * 0.95f;
            appendBox(data.propVertices, data.propIndices, rMid,
                      QVector3D(0.24f, sternH * 0.58f, 1.85f),
                      QVector3D::crossProduct(uAxis, rudDir).normalized(), uAxis, rudDir, hp.woodTrim, ENV_MAT_SHIPWOOD);

            QVector3D tBotL = toWorld(-sternW * 0.72f, hp.depth * 0.28f, zStern + 0.2f);
            QVector3D tBotR = toWorld( sternW * 0.72f, hp.depth * 0.28f, zStern + 0.2f);
            QVector3D tMidL = toWorld(-sternW * 0.96f, sternH * 0.64f,   zStern - 0.65f);
            QVector3D tMidR = toWorld( sternW * 0.96f, sternH * 0.64f,   zStern - 0.65f);
            QVector3D tTopL = toWorld(-sternW * 0.80f, sternH * 1.04f,   zStern - 1.35f);
            QVector3D tTopR = toWorld( sternW * 0.80f, sternH * 1.04f,   zStern - 1.35f);

            appendPlankStrip(data.propVertices, data.propIndices, tBotL, tMidL, tBotR, tMidR, -fAxis, 0.20f, hp.woodDark);

            appendTimberSegment(data.propVertices, data.propIndices, tMidL, tTopL, 0.34f, 0.34f, fAxis, hp.woodTrim);
            appendTimberSegment(data.propVertices, data.propIndices, tMidR, tTopR, 0.34f, 0.34f, fAxis, hp.woodTrim);
            appendTimberSegment(data.propVertices, data.propIndices, tTopL, tTopR, 0.38f, 0.34f, uAxis, hp.woodTrim);
            appendTimberSegment(data.propVertices, data.propIndices, tMidL, tMidR, 0.34f, 0.32f, uAxis, hp.woodTrim);

            if (hp.hasSternGallery) {
                int mullions = 5;
                for (int m = 1; m < mullions; ++m) {
                    float fm = static_cast<float>(m) / static_cast<float>(mullions);
                    QVector3D wmBot = ProcMath::mix(tMidL, tMidR, fm);
                    QVector3D wmTop = ProcMath::mix(tTopL, tTopR, fm);
                    appendTimberSegment(data.propVertices, data.propIndices, wmBot, wmTop, 0.18f, 0.22f, fAxis, hp.woodTrim);
                }
                appendTimberSegment(data.propVertices, data.propIndices,
                                    ProcMath::mix(tMidL, tTopL, 0.55f),
                                    ProcMath::mix(tMidR, tTopR, 0.55f),
                                    0.16f, 0.20f, uAxis, hp.woodLight);

                float poopFrontU = std::min(uMax - 0.1f, -0.45f);
                if (poopFrontU > uMin + 0.08f) {
                    QVector3D pfL = ribPointLocal(poopFrontU, 0.96f, -0.92f);
                    QVector3D pfR = ribPointLocal(poopFrontU, 0.96f,  0.92f);
                    appendPlankStrip(data.propVertices, data.propIndices,
                                     tTopL - uAxis * 0.55f, tTopR - uAxis * 0.55f,
                                     toWorld(pfL.x(), pfL.y(), pfL.z()),
                                     toWorld(pfR.x(), pfR.y(), pfR.z()),
                                     uAxis, 0.16f, hp.woodLight * 0.85f);
                }
            } else {
                appendPlankStrip(data.propVertices, data.propIndices, tMidL, tTopL, tMidR, tTopR, -fAxis, 0.18f, hp.woodLight * 0.82f);
            }
        }

        auto addSplinters = [&](float uEdge, float dirSign) {
            for (int k = 0; k < 6; ++k) {
                float side = (k % 2 == 0) ? -1.0f : 1.0f;
                float s = 0.20f + 0.14f * k;
                QVector3D p0 = ribPointLocal(uEdge, s, side);
                float spLen = 1.2f + ProcMath::hash3(static_cast<int>(shipSeed), k, 88, seed) * 2.4f;
                QVector3D w0 = toWorld(p0.x(), p0.y(), p0.z());
                QVector3D w1 = w0 + fAxis * (dirSign * spLen) + uAxis * ((k % 3 - 1) * 0.35f);
                appendTimberSegment(data.propVertices, data.propIndices, w0, w1, 0.24f, 0.14f, rAxis, hp.woodLight * 0.85f);
            }
        };
        if (brokenFront) addSplinters(uMax,  1.0f);
        if (brokenBack)  addSplinters(uMin, -1.0f);

        const float mastUs[3] = {0.34f, -0.02f, -0.44f};
        for (int m = 0; m < hp.mastCount; ++m) {
            float mu = mastUs[m];
            if (mu < uMin + 0.08f || mu > uMax - 0.08f) continue;

            float mhHash = ProcMath::hash3(static_cast<int>(shipSeed), m, 61, seed);
            bool snapped = (mhHash > 0.48f);
            float fullH = (m == 1) ? (hp.length * 0.62f) : (hp.length * 0.48f);
            float mastH = snapped ? (fullH * (0.34f + mhHash * 0.28f)) : fullH;

            QVector3D mBase = toWorld(0.0f, 0.55f, mu * hp.length * 0.5f);
            float lean = (mhHash - 0.5f) * 0.14f;
            QVector3D mTop = mBase + (uAxis + fAxis * lean + rAxis * (lean * 0.6f)).normalized() * mastH;
            appendTimberSegment(data.propVertices, data.propIndices, mBase, mTop, 0.52f, 0.52f, rAxis, hp.woodDark);

            if (!snapped) {
                QVector3D yardPos = ProcMath::mix(mBase, mTop, 0.64f);
                float yardW = hp.halfBeam * 2.5f;
                float yTilt = (ProcMath::hash3(static_cast<int>(shipSeed), m, 62, seed) - 0.5f) * 0.42f;
                QVector3D yDir = (rAxis * std::cos(yTilt) + uAxis * std::sin(yTilt)).normalized();
                appendTimberSegment(data.propVertices, data.propIndices,
                                    yardPos - yDir * (yardW * 0.5f),
                                    yardPos + yDir * (yardW * 0.5f),
                                    0.26f, 0.26f, fAxis, hp.woodLight);

                QVector3D topYard = ProcMath::mix(mBase, mTop, 0.85f);
                appendTimberSegment(data.propVertices, data.propIndices,
                                    topYard - yDir * (yardW * 0.34f),
                                    topYard + yDir * (yardW * 0.34f),
                                    0.20f, 0.20f, fAxis, hp.woodLight);

                appendBox(data.propVertices, data.propIndices,
                          ProcMath::mix(mBase, mTop, 0.72f),
                          QVector3D(1.65f, 0.32f, 1.45f), rAxis, uAxis, fAxis, hp.woodTrim, ENV_MAT_SHIPWOOD);
            }
        }
    };

    for (int s = 0; s < NUM_SHIPS; ++s) {
        int shipType = s % 5;

        float wx = 0.0f, wz = 0.0f, wy = 0.0f;
        bool placed = false;
        int chosenCx = 0, chosenCz = 0;

        for (int attempt = 0; attempt < 12; ++attempt) {
            if (s == 0 && attempt == 0) {
                wx = 32.0f;
                wz = -34.0f;
            } else if (s == 1 && attempt == 0) {
                shipType = 2;
                wx = -58.0f;
                wz = -24.0f;
            } else {
                float ang = (TWO_PI * s) / static_cast<float>(NUM_SHIPS)
                + ProcMath::hash3(s, attempt, 2, seed + 109u) * 0.65f + attempt * 0.25f;
                float dist = 115.0f + ProcMath::hash3(s, attempt, 4, seed + 109u) * 320.0f;
                wx = std::cos(ang) * dist;
                wz = std::sin(ang) * dist;
            }

            if (ProcMath::sampleBasinWallFactor(wx, wz, seed) > 0.28f) continue;

            bool inPit = false;
            for (const auto& pit : pits) {
                float dx = wx - pit.x, dz = wz - pit.z;
                if (dx * dx + dz * dz < (pit.radius * 0.92f) * (pit.radius * 0.92f)) {
                    inPit = true;
                    break;
                }
            }
            if (inPit) continue;

            wy = data.collision.sampleHeight(wx, wz);
            if (wy < -34.0f || wy > 4.0f) continue;

            chosenCx = worldToChunkCoord(wx, ProcMath::WORLD_HALF_SIZE, WorldData::CHUNK_SIZE, WorldData::CHUNKS_PER_SIDE);
            chosenCz = worldToChunkCoord(wz, ProcMath::WORLD_HALF_SIZE, WorldData::CHUNK_SIZE, WorldData::CHUNKS_PER_SIDE);
            if (data.chunks[chosenCz * WorldData::CHUNKS_PER_SIDE + chosenCx].shipwreckRange.indexCount > 0) continue;

            placed = true;
            break;
        }
        if (!placed) continue;

        WorldChunk& chunk = data.chunks[chosenCz * WorldData::CHUNKS_PER_SIDE + chosenCx];

        float hVar1 = ProcMath::hash3(s, 11, 12, seed + 401u);
        float hVar2 = ProcMath::hash3(s, 13, 14, seed + 401u);

        HullParams hp{};
        if (shipType == 0) {
            hp = {31.0f + hVar1 * 5.0f, 4.4f + hVar2 * 0.7f, 4.8f, 2.15f, 0.56f, 2.9f, 1.35f, 0.22f,
                  17, 3, true, true,
                  QVector3D(0.22f, 0.16f, 0.12f), QVector3D(0.32f, 0.24f, 0.18f), QVector3D(0.36f, 0.29f, 0.20f)};
        } else if (shipType == 1) {
            hp = {24.0f + hVar1 * 4.0f, 3.4f + hVar2 * 0.5f, 3.8f, 1.75f, 0.52f, 1.15f, 0.95f, 0.14f,
                  15, 2, true, false,
                  QVector3D(0.18f, 0.20f, 0.18f), QVector3D(0.27f, 0.28f, 0.24f), QVector3D(0.31f, 0.26f, 0.19f)};
        } else if (shipType == 2) {
            hp = {30.0f + hVar1 * 4.0f, 4.2f + hVar2 * 0.6f, 4.5f, 2.05f, 0.58f, 2.3f, 1.10f, 0.20f,
                  16, 2, true, true,
                  QVector3D(0.20f, 0.15f, 0.13f), QVector3D(0.29f, 0.23f, 0.19f), QVector3D(0.34f, 0.27f, 0.21f)};
        } else if (shipType == 3) {
            hp = {21.5f + hVar1 * 3.5f, 3.9f + hVar2 * 0.5f, 4.2f, 2.35f, 0.64f, 2.5f, 1.25f, 0.24f,
                  13, 2, true, true,
                  QVector3D(0.26f, 0.18f, 0.13f), QVector3D(0.35f, 0.26f, 0.19f), QVector3D(0.40f, 0.30f, 0.21f)};
        } else {
            hp = {25.5f + hVar1 * 4.0f, 4.9f + hVar2 * 0.7f, 5.0f, 2.65f, 0.68f, 1.9f, 1.60f, 0.18f,
                  15, 2, false, false,
                  QVector3D(0.23f, 0.19f, 0.15f), QVector3D(0.31f, 0.27f, 0.21f), QVector3D(0.34f, 0.28f, 0.22f)};
        }

        float yaw   = (s == 0) ? 0.65f : (ProcMath::hash3(s, 5, 6, seed) * TWO_PI);
        float pitch = (ProcMath::hash3(s, 9, 10, seed) - 0.5f) * 0.20f;
        float roll  = (shipType == 3)
                         ? ((hVar1 > 0.5f ? 1.0f : -1.0f) * (0.85f + hVar2 * 0.28f))
                         : ((ProcMath::hash3(s, 7, 8, seed) - 0.5f) * 0.42f);

        auto makeBasis = [](float yw, float pt, float rl, QVector3D& rOut, QVector3D& uOut, QVector3D& fOut) {
            fOut = QVector3D(std::sin(yw) * std::cos(pt), std::sin(pt), std::cos(yw) * std::cos(pt)).normalized();
            QVector3D rBase = QVector3D::crossProduct(QVector3D(0.0f, 1.0f, 0.0f), fOut).normalized();
            QVector3D uBase = QVector3D::crossProduct(fOut, rBase).normalized();
            rOut = (rBase * std::cos(rl) + uBase * std::sin(rl)).normalized();
            uOut = QVector3D::crossProduct(fOut, rOut).normalized();
        };

        uint32_t startIdx = static_cast<uint32_t>(data.propIndices.size());
        const size_t shipObbBegin = data.collision.obbs.size();

        if (shipType == 2) {
            QVector3D r1, u1, f1, r2, u2, f2;
            makeBasis(yaw + 0.18f, pitch + 0.12f, roll - 0.28f, r1, u1, f1);
            makeBasis(yaw - 0.24f, pitch - 0.09f, roll + 0.34f, r2, u2, f2);

            QVector3D bowAnchor(wx + f1.x() * 3.8f, 0.0f, wz + f1.z() * 3.8f);
            bowAnchor.setY(data.collision.sampleHeight(bowAnchor.x(), bowAnchor.z()) - 0.2f);

            QVector3D sternAnchor(wx - f2.x() * 3.8f, 0.0f, wz - f2.z() * 3.8f);
            sternAnchor.setY(data.collision.sampleHeight(sternAnchor.x(), sternAnchor.z()) - 0.2f);

            buildShipSection(bowAnchor,   r1, u1, f1, hp,  0.04f,  1.0f, true,  false, false, true,  seed + s * 97u);
            buildShipSection(sternAnchor, r2, u2, f2, hp, -1.0f,  -0.04f, false, true,  true,  false, seed + s * 97u + 19u);

            QVector3D mP0 = sternAnchor + u2 * 1.4f + r2 * 2.5f;
            QVector3D mP1 = bowAnchor   + u1 * 0.9f - r1 * 4.2f;
            appendTimberSegment(data.propVertices, data.propIndices, mP0, mP1, 0.44f, 0.44f, QVector3D(0, 1, 0), hp.woodDark);

            auto regObb = [&](const QVector3D& anchor, const QVector3D& rx, const QVector3D& ux, const QVector3D& fx, float zShift) {
                OBBCollider obb;
                obb.center = anchor + fx * zShift + ux * (hp.depth * 0.55f);
                obb.axisX = rx;
                obb.axisY = ux;
                obb.axisZ = fx;
                obb.halfExtents = QVector3D(hp.halfBeam * 1.04f, hp.depth * 0.65f, hp.length * 0.27f);
                obb.boundingRadius = obb.halfExtents.length();
                uint32_t id = static_cast<uint32_t>(data.collision.obbs.size());
                data.collision.obbs.push_back(obb);
                chunk.obbColliderIds.push_back(id);
            };
            regObb(bowAnchor,   r1, u1, f1,  hp.length * 0.25f);
            regObb(sternAnchor, r2, u2, f2, -hp.length * 0.25f);
        } else {
            QVector3D rTilted, uTilted, fwd;
            makeBasis(yaw, pitch, roll, rTilted, uTilted, fwd);

            float sinkOffset = (shipType == 3) ? (hp.halfBeam * 0.35f) : -0.35f;
            QVector3D shipOrigin(wx, wy + sinkOffset, wz);

            buildShipSection(shipOrigin, rTilted, uTilted, fwd, hp, -1.0f, 1.0f, true, true, false, false, seed + s * 97u);

            OBBCollider hullObb;
            hullObb.center = shipOrigin + uTilted * (hp.depth * 0.55f);
            hullObb.axisX = rTilted;
            hullObb.axisY = uTilted;
            hullObb.axisZ = fwd;
            hullObb.halfExtents = QVector3D(hp.halfBeam * 1.04f, hp.depth * 0.68f, hp.length * 0.52f);
            hullObb.boundingRadius = hullObb.halfExtents.length();

            uint32_t obbId = static_cast<uint32_t>(data.collision.obbs.size());
            data.collision.obbs.push_back(hullObb);
            chunk.obbColliderIds.push_back(obbId);
        }

        const size_t shipObbEnd = data.collision.obbs.size();

        // Раскрытые и разбитые сундуки с золотыми монетами в окрестности корабля
        {
            const int targetChests = (s < 2) ? 4 : (2 + static_cast<int>(ProcMath::hash3(s, 31, 47, seed + 881u) * 2.99f));
            const float chunkMinX = -ProcMath::WORLD_HALF_SIZE + chunk.cx * WorldData::CHUNK_SIZE + 3.0f;
            const float chunkMaxX = chunkMinX + WorldData::CHUNK_SIZE - 6.0f;
            const float chunkMinZ = -ProcMath::WORLD_HALF_SIZE + chunk.cz * WorldData::CHUNK_SIZE + 3.0f;
            const float chunkMaxZ = chunkMinZ + WorldData::CHUNK_SIZE - 6.0f;

            std::vector<QVector3D> placedChests;
            placedChests.reserve(targetChests);

            for (int c = 0; c < targetChests; ++c) {
                for (int att = 0; att < 22; ++att) {
                    const uint32_t hSeed = seed + 901u + static_cast<uint32_t>(s * 53 + c * 17 + att * 7);
                    float hAng  = ProcMath::hash3(s, c, att * 3 + 1, hSeed);
                    float hDist = ProcMath::hash3(s, c, att * 3 + 2, hSeed);
                    float hYaw  = ProcMath::hash3(s, c, att * 3 + 3, hSeed);

                    // Распределяем сундуки по разным секторам вокруг корпуса
                    float baseAng = yaw + (TWO_PI * static_cast<float>(c)) / static_cast<float>(targetChests)
                                    + (hAng - 0.5f) * 1.15f + att * 0.42f;
                    // Эллиптический отступ вокруг вытянутого корпуса корабля
                    float rx = hp.halfBeam + 3.2f + hDist * 8.5f;
                    float rz = hp.length * 0.44f + 2.8f + hDist * 7.5f;
                    float localX = std::sin(baseAng) * rx;
                    float localZ = std::cos(baseAng) * rz;

                    float syw = std::sin(yaw), cyw = std::cos(yaw);
                    float cx = wx + localX * cyw + localZ * syw;
                    float cz = wz - localX * syw + localZ * cyw;

                    if (cx < chunkMinX || cx > chunkMaxX || cz < chunkMinZ || cz > chunkMaxZ) continue;
                    if (ProcMath::sampleBasinWallFactor(cx, cz, seed) > 0.45f) continue;

                    float cy = data.collision.sampleHeight(cx, cz);
                    if (cy < -44.0f || cy > ProcMath::WATER_SURFACE_Y - 3.2f) continue;

                    QVector3D cNorm = data.collision.sampleNormal(cx, cz);
                    if (cNorm.y() < 0.70f) continue;

                    QVector3D cand(cx, cy, cz);

                    // Не пересекаться с корпусом корабля и не улетать слишком далеко от него
                    float minObbDist = 1e6f;
                    for (size_t oi = shipObbBegin; oi < shipObbEnd; ++oi) {
                        minObbDist = std::min(minObbDist, distanceToObbSurface(cand + cNorm * 0.5f, data.collision.obbs[oi]));
                    }
                    if (minObbDist < 1.85f || minObbDist > 16.5f) continue;

                    // Не втыкаться в крупные валуны чанка
                    bool hitBoulder = false;
                    for (uint32_t sid : chunk.sphereColliderIds) {
                        const auto& sph = data.collision.spheres[sid];
                        float minGap = sph.radius + 1.45f;
                        if ((cand - sph.center).lengthSquared() < minGap * minGap) {
                            hitBoulder = true;
                            break;
                        }
                    }
                    if (hitBoulder) continue;

                    // Выдерживать дистанцию между соседними сундуками
                    bool tooClose = false;
                    for (const auto& prev : placedChests) {
                        if ((cand - prev).lengthSquared() < 3.4f * 3.4f) {
                            tooClose = true;
                            break;
                        }
                    }
                    if (tooClose) continue;

                    // Чередуем раскрытые и разбитые сундуки, поворачивая фасадом преимущественно от корпуса
                    bool isSmashed = ((c + s) % 2 == 1);
                    float outwardYaw = std::atan2(cx - wx, cz - wz) + (hYaw - 0.5f) * 1.1f;

                    appendTreasureChest(data, cand, cNorm, outwardYaw, isSmashed, hSeed + 193u);
                    placedChests.push_back(cand);

                    // Компактный коллайдер сундука (индексируется затем в CollisionWorld::buildGrid)
                    uint32_t colId = static_cast<uint32_t>(data.collision.spheres.size());
                    data.collision.spheres.push_back({cand + cNorm * 0.45f, 1.05f});
                    chunk.sphereColliderIds.push_back(colId);
                    break;
                }
            }
        }

        uint32_t addedCount = static_cast<uint32_t>(data.propIndices.size()) - startIdx;
        chunk.shipwreckRange = {startIdx, addedCount};

        chunk.maxBounds.setY(std::max(chunk.maxBounds.y(), wy + 26.0f));
        chunk.center = (chunk.minBounds + chunk.maxBounds) * 0.5f;
        chunk.boundingRadius = std::max(chunk.boundingRadius, (chunk.maxBounds - chunk.center).length() + 18.0f);
    }
}

// ============================================================================
// ОБЪЁМНЫЕ СОЛНЕЧНЫЕ ЛУЧИ, ПУЗЫРЬКИ И ПЛАНКТОН
// ============================================================================

void WorldGenerator::generateGodRaysAndParticles(WorldData& data, uint32_t seed) {
    // 1. Единая замкнутая прокси-геометрия единичного цилиндра (CCW наружу)
    // Локальные координаты: x = cos(a), y = 0 (верх) .. 1 (низ), z = sin(a)
    constexpr int SIDES = 16;
    data.godRayMeshVerts.clear();
    data.godRayMeshInds.clear();
    data.godRayMeshVerts.reserve(2 + SIDES * 2);

    const uint32_t topCenterIdx = 0;
    const uint32_t botCenterIdx = 1;
    data.godRayMeshVerts.emplace_back(0.0f, 0.0f, 0.0f);
    data.godRayMeshVerts.emplace_back(0.0f, 1.0f, 0.0f);

    const uint32_t topRingBase = 2;
    const uint32_t botRingBase = 2 + SIDES;
    for (int s = 0; s < SIDES; ++s) {
        float a = (TWO_PI * static_cast<float>(s)) / static_cast<float>(SIDES);
        float c = std::cos(a), sn = std::sin(a);
        data.godRayMeshVerts.emplace_back(c, 0.0f, sn);
    }
    for (int s = 0; s < SIDES; ++s) {
        float a = (TWO_PI * static_cast<float>(s)) / static_cast<float>(SIDES);
        float c = std::cos(a), sn = std::sin(a);
        data.godRayMeshVerts.emplace_back(c, 1.0f, sn);
    }

    for (int s = 0; s < SIDES; ++s) {
        uint32_t sNext = static_cast<uint32_t>((s + 1) % SIDES);
        uint32_t t0 = topRingBase + s;
        uint32_t t1 = topRingBase + sNext;
        uint32_t b0 = botRingBase + s;
        uint32_t b1 = botRingBase + sNext;

        // Боковая стенка (нормаль наружу в правостороннем базисе U, A, W)
        data.godRayMeshInds.insert(data.godRayMeshInds.end(), {t0, b0, t1, t1, b0, b1});
        // Верхний торец (нормаль -A)
        data.godRayMeshInds.insert(data.godRayMeshInds.end(), {topCenterIdx, t0, t1});
        // Нижний торец (нормаль +A)
        data.godRayMeshInds.insert(data.godRayMeshInds.end(), {botCenterIdx, b1, b0});
    }

    // 2. Инстансы объёмных солнечных столбов по всей акватории
    const QVector3D sunDir = QVector3D(-0.28f, 0.92f, -0.22f).normalized();
    constexpr int SHAFT_COUNT = 210;
    data.godRayInstances.clear();
    data.godRayInstances.reserve(SHAFT_COUNT);

    for (int i = 0; i < SHAFT_COUNT; ++i) {
        float h1 = ProcMath::hash3(i, 1, 2, seed + 601u);
        float h2 = ProcMath::hash3(i, 3, 4, seed + 601u);
        float h3 = ProcMath::hash3(i, 5, 6, seed + 601u);
        float h4 = ProcMath::hash3(i, 7, 8, seed + 601u);

        float ang  = h1 * TWO_PI;
        float dist = (i < 14) ? (24.0f + std::sqrt(h2) * 95.0f) : (std::sqrt(h2) * 460.0f);
        float x = std::cos(ang) * dist;
        float z = std::sin(ang) * dist;

        float floorTop = data.collision.sampleHeight(x, z);
        if (floorTop > 13.0f) continue;

        float topY = ProcMath::WATER_SURFACE_Y - 0.10f;
        float estDrop = std::max(18.0f, topY - floorTop);
        QVector3D estBot = QVector3D(x, topY, z) - sunDir * (estDrop / sunDir.y());
        float floorBot = data.collision.sampleHeight(estBot.x(), estBot.z());
        float botY = std::max(std::min(floorTop, floorBot) - 6.0f, -40.0f);

        float shaftLen = (topY - botY) / sunDir.y();
        if (shaftLen < 10.0f) continue;

        QVector3D topCenter(x, topY, z);
        QVector3D botCenter = topCenter - sunDir * shaftLen;

        float rTop = 2.2f + h3 * 3.0f;
        float rBot = rTop * (1.35f + h4 * 0.35f);
        float intensity = 0.85f + h4 * 0.50f;
        float freqScale = 0.85f + h3 * 0.45f;

        GodRayInstance inst;
        inst.topCenterRTop = QVector4D(topCenter.x(), topCenter.y(), topCenter.z(), rTop);
        inst.botCenterRBot = QVector4D(botCenter.x(), botCenter.y(), botCenter.z(), rBot);
        inst.rayParams     = QVector4D(intensity, h1, freqScale, 0.0f);
        data.godRayInstances.push_back(inst);
    }

    // 3. Всплывающие вертикальные завесы пузырьков
    constexpr int BUBBLE_STREAMS     = 36;
    constexpr int BUBBLES_PER_STREAM = 34;
    constexpr int AMBIENT_PARTICLES  = 2376; // Всего ровно 3600 частиц
    data.particles.clear();
    data.particles.reserve(BUBBLE_STREAMS * BUBBLES_PER_STREAM + AMBIENT_PARTICLES);

    for (int st = 0; st < BUBBLE_STREAMS; ++st) {
        float sx = (ProcMath::hash3(st, 1, 7, seed + 751u) - 0.5f) * 156.0f;
        float sz = (ProcMath::hash3(st, 2, 9, seed + 751u) - 0.5f) * 156.0f;
        float streamSpd = 1.9f + ProcMath::hash3(st, 3, 11, seed + 751u) * 1.8f;

        for (int b = 0; b < BUBBLES_PER_STREAM; ++b) {
            float h1 = ProcMath::hash3(st, b, 1, seed + 761u);
            float h2 = ProcMath::hash3(st, b, 2, seed + 761u);
            float h3 = ProcMath::hash3(st, b, 3, seed + 761u);

            float ang = h1 * TWO_PI;
            float rad = 0.12f + h2 * 1.15f;
            float y = -28.0f + (static_cast<float>(b) / static_cast<float>(BUBBLES_PER_STREAM)) * 56.0f + (h3 - 0.5f) * 1.2f;

            Particle p;
            p.pos = QVector3D(sx + std::cos(ang) * rad, y, sz + std::sin(ang) * rad);
            float szVal = -(0.12f + h3 * 0.34f); // отрицательный размер -> шейдер рисует пузырёк с бликом
            p.colorSize = QVector4D(0.80f, 0.97f, 1.00f, szVal);
            p.speedY = streamSpd + (h2 - 0.5f) * 0.45f;
            p.phase = h1 * TWO_PI;
            data.particles.push_back(p);
        }
    }

    // 4. Рассеянные пузырьки, морской снег и биолюминесцентный планктон в толще воды
    for (int i = 0; i < AMBIENT_PARTICLES; ++i) {
        float hx = ProcMath::hash3(i, 1, 3, seed + 733u);
        float hy = ProcMath::hash3(i, 2, 4, seed + 733u);
        float hz = ProcMath::hash3(i, 3, 5, seed + 733u);
        float ht = ProcMath::hash3(i, 4, 6, seed + 733u);

        bool isBubble = (ht > 0.54f);
        Particle p;
        p.pos = QVector3D((hx - 0.5f) * 160.0f, -26.0f + hy * 54.0f, (hz - 0.5f) * 160.0f);
        if (isBubble) {
            float sz = -(0.13f + (ht - 0.54f) * 0.42f);
            p.colorSize = QVector4D(0.76f, 0.96f, 1.0f, sz);
            p.speedY = 1.55f + hy * 2.15f;
        } else {
            float sz = 0.15f + ht * 0.34f;
            p.colorSize = (ht < 0.28f) ? QVector4D(0.36f, 1.0f, 0.78f, sz)
                                       : QVector4D(0.50f, 0.80f, 1.0f, sz);
            p.speedY = 0.18f + hy * 0.42f;
        }
        p.phase = hx * TWO_PI;
        data.particles.push_back(p);
    }
}
