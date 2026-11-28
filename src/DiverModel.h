#pragma once

#include <QMatrix4x4>
#include <QVector3D>
#include <array>
#include <cstdint>
#include <vector>

enum class DiverGender : int {
    Male = 0,
    Female = 1
};

// Material IDs passed to DiverFrag via vertex attribute
constexpr float DIVER_MAT_NEOPRENE = 0.0f; // Dark matte wetsuit base
constexpr float DIVER_MAT_ACCENT   = 1.0f; // Colored wetsuit panels (blue / pink)
constexpr float DIVER_MAT_GLASS    = 2.0f; // Reflective mask visor
constexpr float DIVER_MAT_METAL    = 3.0f; // Scuba tanks, valves, buckles
constexpr float DIVER_MAT_RUBBER   = 4.0f; // Fins, straps, regulator, hoses
constexpr float DIVER_MAT_SKIN     = 5.0f; // Skin / subtle organic highlights

// Topologically sorted skeleton (parent index is always < child index)
enum DiverBone : int {
    BONE_PELVIS = 0,
    BONE_SPINE_LOWER,
    BONE_SPINE_UPPER,
    BONE_CHEST,
    BONE_NECK,
    BONE_HEAD,

    // Left arm (4)
    BONE_CLAVICLE_L,
    BONE_UPPER_ARM_L,
    BONE_FOREARM_L,
    BONE_HAND_L,

    // Left hand fingers (15: 5 fingers x 3 phalanges)
    BONE_THUMB_1_L,  BONE_THUMB_2_L,  BONE_THUMB_3_L,
    BONE_INDEX_1_L,  BONE_INDEX_2_L,  BONE_INDEX_3_L,
    BONE_MIDDLE_1_L, BONE_MIDDLE_2_L, BONE_MIDDLE_3_L,
    BONE_RING_1_L,   BONE_RING_2_L,   BONE_RING_3_L,
    BONE_PINKY_1_L,  BONE_PINKY_2_L,  BONE_PINKY_3_L,

    // Right arm (4)
    BONE_CLAVICLE_R,
    BONE_UPPER_ARM_R,
    BONE_FOREARM_R,
    BONE_HAND_R,

    // Right hand fingers (15: 5 fingers x 3 phalanges)
    BONE_THUMB_1_R,  BONE_THUMB_2_R,  BONE_THUMB_3_R,
    BONE_INDEX_1_R,  BONE_INDEX_2_R,  BONE_INDEX_3_R,
    BONE_MIDDLE_1_R, BONE_MIDDLE_2_R, BONE_MIDDLE_3_R,
    BONE_RING_1_R,   BONE_RING_2_R,   BONE_RING_3_R,
    BONE_PINKY_1_R,  BONE_PINKY_2_R,  BONE_PINKY_3_R,

    // Left leg + flexible fin (5)
    BONE_THIGH_L,
    BONE_SHIN_L,
    BONE_FOOT_L,
    BONE_FIN_MID_L,
    BONE_FIN_TIP_L,

    // Right leg + flexible fin (5)
    BONE_THIGH_R,
    BONE_SHIN_R,
    BONE_FOOT_R,
    BONE_FIN_MID_R,
    BONE_FIN_TIP_R,

    DIVER_BONE_COUNT // 54 bones
};

constexpr int DIVER_MAX_BONES = 64; // Matches uniform mat4 uBones[64] in GLSL

struct DiverVertex {
    QVector3D pos;
    QVector3D normal;
    QVector3D color;
    float     materialId = DIVER_MAT_NEOPRENE;
    uint8_t   boneIds[4] = {0, 0, 0, 0};
    float     boneWeights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
};

struct DiverProportions {
    DiverGender gender = DiverGender::Male;

    // Overall scale (heightScale baked directly into bind positions & vertices)
    float heightScale       = 1.0f;

    // Horizontal anatomical widths (half-widths in meters before heightScale)
    float shoulderHalfWidth = 0.22f;
    float hipHalfWidth      = 0.10f; // Hip joint X offset (larger for female -> thigh gap)

    // Cross-section radii (X = width, Z = front-back depth)
    float pelvisRadiusX     = 0.15f;
    float pelvisRadiusZ     = 0.11f;
    float waistRadiusX      = 0.14f;
    float waistRadiusZ      = 0.105f;
    float chestRadiusX      = 0.20f;
    float chestRadiusZ      = 0.13f;

    // Dimorphic volume factors
    float breastVolume      = 0.0f;  // 0.0 = male flat athletic chest, 1.0 = female bust
    float gluteDepth        = 0.03f; // Rear protrusion of glutes
    float gluteWidth        = 0.14f;
    float thighRadius       = 0.085f;
    float calfRadius        = 0.056f;
    float upperArmRadius    = 0.056f;
    float forearmRadius     = 0.044f;
    float headRadius        = 0.108f;

    // Wetsuit palette
    QVector3D suitBaseColor   {0.10f, 0.115f, 0.14f};
    QVector3D suitPanelColor  {0.16f, 0.18f, 0.21f};
    QVector3D accentColor     {0.12f, 0.64f, 0.98f};
    QVector3D accentBright    {0.34f, 0.80f, 1.00f};
    QVector3D tankColor       {0.78f, 0.82f, 0.86f};
    QVector3D bcdColor        {0.08f, 0.09f, 0.11f};

    static DiverProportions forGender(DiverGender g) {
        DiverProportions p;
        p.gender = g;
        if (g == DiverGender::Male) {
            p.heightScale       = 1.06f; // ~1.86 m
            p.shoulderHalfWidth = 0.238f;
            p.hipHalfWidth      = 0.098f;
            p.pelvisRadiusX     = 0.146f;
            p.pelvisRadiusZ     = 0.110f;
            p.waistRadiusX      = 0.152f;
            p.waistRadiusZ      = 0.112f;
            p.chestRadiusX      = 0.212f;
            p.chestRadiusZ      = 0.134f;
            p.breastVolume      = 0.0f;
            p.gluteDepth        = 0.028f;
            p.gluteWidth        = 0.136f;
            p.thighRadius       = 0.088f;
            p.calfRadius        = 0.058f;
            p.upperArmRadius    = 0.060f;
            p.forearmRadius     = 0.047f;
            p.headRadius        = 0.110f;
            p.suitBaseColor     = QVector3D(0.095f, 0.110f, 0.138f);
            p.suitPanelColor    = QVector3D(0.145f, 0.168f, 0.205f);
            p.accentColor       = QVector3D(0.10f, 0.62f, 0.96f); // Голубые элементы
            p.accentBright      = QVector3D(0.32f, 0.80f, 1.00f);
            p.tankColor         = QVector3D(0.76f, 0.82f, 0.88f);
        } else {
            p.heightScale       = 0.95f; // ~1.67 m
            p.shoulderHalfWidth = 0.180f;
            p.hipHalfWidth      = 0.124f; // Широкая постановка бёдер + зазор между ногами
            p.pelvisRadiusX     = 0.184f;
            p.pelvisRadiusZ     = 0.126f;
            p.waistRadiusX      = 0.114f;
            p.waistRadiusZ      = 0.092f;
            p.chestRadiusX      = 0.156f;
            p.chestRadiusZ      = 0.114f;
            p.breastVolume      = 1.0f;   // Выраженная грудь
            p.gluteDepth        = 0.068f; // Объёмные округлые ягодицы
            p.gluteWidth        = 0.178f;
            p.thighRadius       = 0.080f; // 0.124 - 0.080 = чёткий просвет между бёдрами
            p.calfRadius        = 0.050f;
            p.upperArmRadius    = 0.046f;
            p.forearmRadius     = 0.036f;
            p.headRadius        = 0.102f;
            p.suitBaseColor     = QVector3D(0.100f, 0.102f, 0.130f);
            p.suitPanelColor    = QVector3D(0.160f, 0.155f, 0.190f);
            p.accentColor       = QVector3D(0.95f, 0.26f, 0.60f); // Розовые элементы
            p.accentBright      = QVector3D(1.00f, 0.50f, 0.76f);
            p.tankColor         = QVector3D(0.84f, 0.80f, 0.84f);
        }
        return p;
    }
};

struct DiverSkeleton {
    std::array<int, DIVER_BONE_COUNT>        parents{};
    std::array<QVector3D, DIVER_BONE_COUNT>  bindPos{};         // Model-space bind joint positions (upright +Y, face +Z, left +X)
    std::array<QVector3D, DIVER_BONE_COUNT>  localBindOffset{}; // Offset from parent in bind pose
    std::array<QMatrix4x4, DIVER_BONE_COUNT> invBindMatrices{};

    // Attachment points in local bone space (for bubbles, hoses, etc.)
    QVector3D regulatorLocalPos{0.0f, -0.045f, 0.135f}; // Relative to BONE_HEAD
    QVector3D tankValveLocalPos{0.0f,  0.115f, -0.22f}; // Relative to BONE_CHEST

    static DiverSkeleton build(const DiverProportions& props);
};

struct DiverMeshData {
    DiverGender              gender = DiverGender::Male;
    DiverProportions         props;
    DiverSkeleton            skeleton;
    std::vector<DiverVertex> vertices;
    std::vector<uint32_t>    indices;
};

class DiverMeshGenerator {
public:
    static DiverMeshData generate(DiverGender gender);
};
