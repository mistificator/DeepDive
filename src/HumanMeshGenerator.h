#pragma once

#include "DiverModel.h"
#include <QVector3D>
#include <cstdint>
#include <vector>

enum class HumanBodyStyle : int {
    AnatomicalBase = 0, // Bare anatomical human figure (distinct bilateral female breasts, bare feet, skin material)
    WetsuitDraped  = 1  // Elastic neoprene wetsuit compression & panel-ready vertex encoding for scuba divers
};

namespace HumanMeshUtil {

struct TubeNode {
    QVector3D pos;
    float     rx = 0.01f;
    float     ry = 0.01f;
    uint8_t   b0 = 0;
    float     w0 = 1.0f;
    uint8_t   b1 = 0;
    float     w1 = 0.0f;
    uint8_t   b2 = 0;
    float     w2 = 0.0f;
};

struct RibbonNode {
    QVector3D pos;
    QVector3D nOut;
    float     halfWidth = 0.015f;
    float     halfThick = 0.004f;
    uint8_t   b0 = 0;
    float     w0 = 1.0f;
    uint8_t   b1 = 0;
    float     w1 = 0.0f;
    uint8_t   b2 = 0;
    float     w2 = 0.0f;
};

// Shared analytical torso surface, outward normal & skinning weights (unscaled meters)
float     computePelvisThighWeight(float x, float y);
void      computeTorsoSkinWeights(const DiverProportions& p, const QVector3D& ptUnscaled,
                             uint8_t& b0, float& w0,
                             uint8_t& b1, float& w1,
                             uint8_t& b2, float& w2);
QVector3D evalTorsoBaseSurface(const DiverProportions& p, float y, float ang, HumanBodyStyle style);
QVector3D evalTorsoOutwardNormal(const DiverProportions& p, float y, float ang, HumanBodyStyle style);

// Guaranteed outward-CCW procedural mesh primitives
void        emitTriCCW(const std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                uint32_t i0, uint32_t i1, uint32_t i2);
DiverVertex makeVertex4(const QVector3D& pos, const QVector3D& norm,
                        const QVector3D& col, float matId,
                        uint8_t b0, float w0,
                        uint8_t b1 = 0, float w1 = 0.0f,
                        uint8_t b2 = 0, float w2 = 0.0f,
                        uint8_t b3 = 0, float w3 = 0.0f);

void appendEllipsoid(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                     const QVector3D& center, const QVector3D& radii,
                     int stacks, int slices,
                     const QVector3D& col, float matId, uint8_t boneId);

void appendSkinnedLimb(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                       const QVector3D& pA, const QVector3D& pB,
                       float rxA, float rzA, float rxB, float rzB,
                       int rings, int segs,
                       const QVector3D& col, float matId,
                       uint8_t boneA, uint8_t boneB,
                       float blendStart = 0.65f, float blendEnd = 1.0f);

void appendDiscZ(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                 const QVector3D& center, float radX, float radY, float halfDepth,
                 int segs, const QVector3D& col, float matId, uint8_t boneId);

void appendSkinnedTube(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                       const std::vector<TubeNode>& nodes, int segs,
                       const QVector3D& col, float matId);

void appendSurfaceRibbon(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                         const std::vector<RibbonNode>& nodes, bool closed,
                         const QVector3D& col, float matId);

void appendBoxBone(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                   const QVector3D& center, const QVector3D& halfExt,
                   const QVector3D& col, float matId,
                   uint8_t b0, float w0 = 1.0f, uint8_t b1 = 0, float w1 = 0.0f,
                   uint8_t b2 = 0, float w2 = 0.0f);

} // namespace HumanMeshUtil

class HumanMeshGenerator {
public:
    // Generates a complete standalone anatomical human figure (bare skin, natural proportions, bare feet)
    static DiverMeshData generate(DiverGender gender);

    // Appends the unified torso+legs, head, arms, palms & 5-finger hands in the requested body style
    static void buildBaseBody(std::vector<DiverVertex>& verts, std::vector<uint32_t>& inds,
                              const DiverProportions& p, const DiverSkeleton& sk,
                              HumanBodyStyle style);
};
