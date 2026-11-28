#include "DiverAnimator.h"
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi = 3.14159265358979323846f;

inline float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

inline QQuaternion rotX(float rad) {
    return QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, qRadiansToDegrees(rad));
}

inline QQuaternion rotY(float rad) {
    return QQuaternion::fromAxisAndAngle(0.0f, 1.0f, 0.0f, qRadiansToDegrees(rad));
}

inline QQuaternion rotZ(float rad) {
    return QQuaternion::fromAxisAndAngle(0.0f, 0.0f, 1.0f, qRadiansToDegrees(rad));
}
} // namespace

DiverAnimator::DiverAnimator() {
    for (auto& m : m_skinMatrices) {
        m.setToIdentity();
    }
    for (auto& r : m_localRot) {
        r = QQuaternion();
    }
}

void DiverAnimator::reset(const DiverSkeleton& skeleton) {
    m_swimPhase   = 0.0f;
    m_idlePhase   = 0.0f;
    m_swimBlend   = 0.0f;
    m_sprintBlend = 0.0f;
    m_headYaw     = 0.0f;
    m_headPitch   = 0.0f;
    m_initialized = true;

    for (int i = 0; i < DIVER_BONE_COUNT; ++i) {
        m_localRot[i] = QQuaternion();
        m_globalMat[i].setToIdentity();
        m_globalMat[i].translate(skeleton.bindPos[i]);
    }
    for (auto& m : m_skinMatrices) {
        m.setToIdentity();
    }
}

void DiverAnimator::update(float dt, const DiverSkeleton& skeleton, const DiverAnimInput& input) {
    if (!m_initialized) {
        reset(skeleton);
    }

    const float safeDt = clampf(dt, 0.0f, 0.1f);
    const float speed  = input.velocity.length();

    // Smooth locomotion state blending
    const float targetSwim   = clampf((speed - 0.5f) / 6.5f, 0.0f, 1.0f);
    const float targetSprint = (input.sprint && speed > 3.5f) ? 1.0f : 0.0f;
    const float blendRate    = 1.0f - std::exp(-5.0f * safeDt);
    m_swimBlend   = lerpf(m_swimBlend,   targetSwim,   blendRate);
    m_sprintBlend = lerpf(m_sprintBlend, targetSprint, blendRate);

    const float kickFreq = lerpf(1.75f, lerpf(3.4f, 5.1f, m_sprintBlend), m_swimBlend);
    m_swimPhase += safeDt * kickFreq * 2.0f * kPi * 0.5f;
    m_idlePhase += safeDt * 1.45f;
    if (m_swimPhase > 1000.0f) m_swimPhase -= 1000.0f;
    if (m_idlePhase > 1000.0f) m_idlePhase -= 1000.0f;

    // Reset all bone rotations to bind pose
    for (auto& r : m_localRot) {
        r = QQuaternion();
    }

    // 1. Torso & spine trim:
    // Bind pose is upright (+Y head, +Z chest/face).
    // +X rotation pitches the head forward toward +Z and belly toward -Y.
    const float trimAngle = lerpf(0.72f, 1.44f, m_swimBlend); // ~41 deg hovering -> ~82 deg horizontal swimming
    const float bodySway  = std::sin(m_swimPhase) * lerpf(0.03f, 0.055f, m_swimBlend);
    const float hoverBob  = std::sin(m_idlePhase * 1.3f) * 0.035f * (1.0f - m_swimBlend);

    m_localRot[BONE_PELVIS]      = rotX(trimAngle) * rotY(bodySway * 0.65f);
    m_localRot[BONE_SPINE_LOWER] = rotX(-0.08f * m_swimBlend + 0.03f * std::sin(m_idlePhase)) * rotY(-bodySway * 0.35f);
    m_localRot[BONE_SPINE_UPPER] = rotX(-0.10f * m_swimBlend) * rotY(-bodySway * 0.30f);
    m_localRot[BONE_CHEST]       = rotX(-0.10f * m_swimBlend);

    // 2. Anticipatory head & neck turn (look-at + turn anticipation)
    float targetHeadYaw   = clampf(input.yawRate * 0.42f, -0.78f, 0.78f);
    float targetHeadPitch = 0.0f;

    if (input.hasLookTarget) {
        QVector3D toTarget = input.lookTargetWorld - input.worldPos;
        if (toTarget.lengthSquared() > 0.25f) {
            toTarget.normalize();
            const float cy = std::cos(input.yaw),   sy = std::sin(input.yaw);
            const float cp = std::cos(input.pitch), sp = std::sin(input.pitch);
            const QVector3D fwd(sy * cp, sp, cy * cp);
            const QVector3D right(cy, 0.0f, -sy); // Note: world +X rotated by yaw is diver's left (+X)
            const QVector3D left = right;
            const QVector3D up = QVector3D::crossProduct(fwd, -left).normalized();

            const float fDot = QVector3D::dotProduct(toTarget, fwd);
            if (fDot > 0.15f) {
                const float lDot = QVector3D::dotProduct(toTarget, left);
                const float uDot = QVector3D::dotProduct(toTarget, up);
                targetHeadYaw   = clampf(std::atan2(lDot, fDot), -0.88f, 0.88f);
                targetHeadPitch = clampf(std::asin(clampf(uDot, -0.95f, 0.95f)), -0.45f, 0.45f);
            }
        }
    }

    const float headRate = 1.0f - std::exp(-7.5f * safeDt);
    m_headYaw   = lerpf(m_headYaw,   targetHeadYaw,   headRate);
    m_headPitch = lerpf(m_headPitch, targetHeadPitch, headRate);

    // Compensate torso trim so the diver looks forward along +Z
    const float lookCompPitch = -(trimAngle - 0.28f * m_swimBlend) * 0.78f - m_headPitch;
    // Note: when horizontal, world yaw around +Y maps largely to local neck/head roll+yaw
    const float headTurnLocalY = m_headYaw * (1.0f - 0.65f * m_swimBlend);
    const float headTurnLocalZ = -m_headYaw * (0.75f * m_swimBlend);

    m_localRot[BONE_NECK] = rotX(lookCompPitch * 0.42f) * rotY(headTurnLocalY * 0.42f) * rotZ(headTurnLocalZ * 0.42f);
    m_localRot[BONE_HEAD] = rotX(lookCompPitch * 0.58f) * rotY(headTurnLocalY * 0.58f) * rotZ(headTurnLocalZ * 0.58f);

    // 3. Arms & articulated 5-finger hands (basic Stage 1 animation, expanded in Stage 4)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f; // +1 = Left (+X), -1 = Right (-X)
        const int clav   = (sideIdx == 0) ? BONE_CLAVICLE_L  : BONE_CLAVICLE_R;
        const int uArm   = (sideIdx == 0) ? BONE_UPPER_ARM_L : BONE_UPPER_ARM_R;
        const int fArm   = (sideIdx == 0) ? BONE_FOREARM_L   : BONE_FOREARM_R;
        const int hand   = (sideIdx == 0) ? BONE_HAND_L      : BONE_HAND_R;
        const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L   : BONE_THUMB_1_R;

        const float armPhase = m_idlePhase + (sideIdx == 0 ? 0.0f : 1.15f);
        const float swimWave = std::sin(m_swimPhase + (sideIdx == 0 ? kPi : 0.0f));

        // Hovering: relaxed arms slightly forward & sculling; Swimming: streamlined back along sides
        const float hoverPitch   = -0.55f + 0.14f * std::sin(armPhase);
        const float hoverAbduct  =  0.38f + 0.16f * std::cos(armPhase * 0.85f);
        const float swimPitch    =  lerpf(0.08f, 0.22f, m_sprintBlend) + 0.10f * swimWave;
        const float swimAbduct   =  lerpf(0.24f, 0.12f, m_sprintBlend) + 0.05f * std::cos(m_swimPhase);

        const float uPitch  = lerpf(hoverPitch,  swimPitch,  m_swimBlend);
        const float uAbduct = lerpf(hoverAbduct, swimAbduct, m_swimBlend);
        const float elbowBend = lerpf(-0.62f + 0.14f * std::sin(armPhase - 0.6f),
                                      lerpf(-0.28f, -0.14f, m_sprintBlend) + 0.08f * swimWave,
                                      m_swimBlend);

        m_localRot[clav] = rotZ(side * lerpf(0.04f, -0.04f, m_swimBlend));
        m_localRot[uArm] = rotX(uPitch) * rotZ(side * uAbduct) * rotY(side * 0.12f);
        m_localRot[fArm] = rotX(elbowBend);
        m_localRot[hand] = rotZ(side * (0.08f * std::sin(armPhase - 1.1f)));

        // Fingers: 5 fingers x 3 phalanges with organic cascading wave
        const float baseCurl = lerpf(0.28f, lerpf(0.16f, 0.34f, m_sprintBlend), m_swimBlend);
        for (int f = 0; f < 5; ++f) {
            const int b0 = thumb1 + f * 3;
            const float fWave = 0.11f * std::sin(armPhase * 1.4f - f * 0.45f);
            const float curl  = clampf(baseCurl + f * 0.035f + fWave, 0.05f, 0.85f);

            if (f == 0) {
                // Thumb opposes slightly inward & curls cleanly
                m_localRot[b0 + 0] = rotZ(-side * (curl * 0.65f)) * rotY(side * 0.32f);
                m_localRot[b0 + 1] = rotZ(-side * (curl * 0.75f));
                m_localRot[b0 + 2] = rotZ(-side * (curl * 0.85f));
            } else {
                const float splay = (static_cast<float>(f) - 2.2f) * lerpf(0.065f, 0.015f, m_swimBlend);
                m_localRot[b0 + 0] = rotX(splay) * rotZ(-side * (curl * 0.85f));
                m_localRot[b0 + 1] = rotZ(-side * (curl * 1.05f));
                m_localRot[b0 + 2] = rotZ(-side * (curl * 0.90f));
            }
        }
    }

    // 4. Legs & flexible fins (flutter kick with traveling phase lag)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side   = (sideIdx == 0) ? 1.0f : -1.0f;
        const int thigh    = (sideIdx == 0) ? BONE_THIGH_L   : BONE_THIGH_R;
        const int shin     = (sideIdx == 0) ? BONE_SHIN_L    : BONE_SHIN_R;
        const int foot     = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid   = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip   = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        const float ph     = m_swimPhase + (sideIdx == 0 ? 0.0f : kPi);
        const float amp    = lerpf(0.18f, lerpf(0.32f, 0.44f, m_sprintBlend), m_swimBlend);

        const float hipSwing  = std::sin(ph) * amp + lerpf(-0.16f, 0.02f, m_swimBlend);
        const float kneeWave  = std::sin(ph - 0.85f);
        const float kneeBend  = clampf(lerpf(0.36f, 0.20f, m_swimBlend) + kneeWave * amp * 1.05f, 0.03f, 1.15f);
        const float ankleFlex = std::sin(ph - 1.55f) * amp * 0.85f + 0.12f * m_swimBlend;
        const float finWave1  = std::sin(ph - 2.15f) * amp * 1.15f;
        const float finWave2  = std::sin(ph - 2.75f) * amp * 1.35f;

        // Slight outward splay keeps legs cleanly separated (especially for wider female pelvis)
        m_localRot[thigh]  = rotX(hipSwing) * rotZ(side * 0.045f);
        m_localRot[shin]   = rotX(kneeBend);
        m_localRot[foot]   = rotX(ankleFlex);
        m_localRot[finMid] = rotX(finWave1);
        m_localRot[finTip] = rotX(finWave2);
    }

    // 5. Forward Kinematics -> World Space -> Skinning Matrices
    QMatrix4x4 worldRoot;
    worldRoot.translate(input.worldPos + QVector3D(0.0f, hoverBob, 0.0f));
    worldRoot.rotate(qRadiansToDegrees(input.yaw),    0.0f, 1.0f, 0.0f);
    worldRoot.rotate(qRadiansToDegrees(-input.pitch), 1.0f, 0.0f, 0.0f);
    worldRoot.rotate(qRadiansToDegrees(input.bank),   0.0f, 0.0f, 1.0f);

    for (int i = 0; i < DIVER_BONE_COUNT; ++i) {
        QMatrix4x4 localM;
        localM.translate(skeleton.localBindOffset[i]);
        localM.rotate(m_localRot[i]);

        const int p = skeleton.parents[i];
        m_globalMat[i] = (p < 0) ? (worldRoot * localM) : (m_globalMat[p] * localM);
        m_skinMatrices[i] = m_globalMat[i] * skeleton.invBindMatrices[i];
    }

    // Update attachment world coordinates (for breathing bubbles & look direction)
    m_regulatorWorldPos = m_globalMat[BONE_HEAD].map(skeleton.regulatorLocalPos);
    m_headForwardWorld  = m_globalMat[BONE_HEAD].mapVector(QVector3D(0.0f, 0.0f, 1.0f)).normalized();
}
