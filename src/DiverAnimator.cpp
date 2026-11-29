#include "DiverAnimator.h"
#include <QtMath>
#include <algorithm>
#include <cmath>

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

inline float smoothExp(float rate, float dt) {
    return 1.0f - std::exp(-rate * dt);
}

inline float wrapPhase(float ph) {
    if (ph >= kTwoPi) {
        ph = std::fmod(ph, kTwoPi);
    } else if (ph < 0.0f) {
        ph = std::fmod(ph, kTwoPi) + kTwoPi;
    }
    return ph;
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
    m_swimPhase      = 0.0f;
    m_idlePhase      = 0.0f;
    m_scullPhase     = 0.0f;
    m_revStrokePhase = 0.0f;
    m_breathPhase    = 0.0f;
    m_swimBlend      = 0.0f;
    m_sprintBlend    = 0.0f;
    m_reverseBlend   = 0.0f;
    m_airborneBlend  = 0.0f;

    m_localFwd       = 0.0f;
    m_localLeft      = 0.0f;
    m_localUp        = 0.0f;
    m_lastFwdSpeed   = 0.0f;
    m_accelSurge     = 0.0f;
    m_smoothYawRate  = 0.0f;
    m_smoothBank     = 0.0f;
    m_smoothPitch    = 0.0f;

    m_headYaw        = 0.0f;
    m_headPitch      = 0.0f;
    m_exhaling       = false;
    m_initialized    = true;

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

    // 1. Decompose world velocity into diver's local frame (fwd = +Z, left = +X, up = +Y)
    const float cy = std::cos(input.yaw),   sy = std::sin(input.yaw);
    const float cp = std::cos(input.pitch), sp = std::sin(input.pitch);
    const QVector3D worldFwd(sy * cp, sp, cy * cp);
    const QVector3D worldLeft(cy, 0.0f, -sy);
    const QVector3D worldUp = QVector3D::crossProduct(worldFwd, worldLeft).normalized();

    const float rawFwd  = QVector3D::dotProduct(input.velocity, worldFwd);
    const float rawLeft = QVector3D::dotProduct(input.velocity, worldLeft);
    const float rawUp   = QVector3D::dotProduct(input.velocity, worldUp);
    const float wishRev = clampf(-QVector3D::dotProduct(input.wishDir, worldFwd), 0.0f, 1.0f);

    const float velAlpha = smoothExp(6.5f, safeDt);
    m_localFwd      = lerpf(m_localFwd,      rawFwd,        velAlpha);
    m_localLeft     = lerpf(m_localLeft,     rawLeft,       velAlpha);
    m_localUp       = lerpf(m_localUp,       rawUp,         velAlpha);
    m_smoothYawRate = lerpf(m_smoothYawRate, clampf(input.yawRate, -2.5f, 2.5f), smoothExp(7.0f, safeDt));
    m_smoothBank    = lerpf(m_smoothBank,    clampf(input.bank,    -0.8f, 0.8f), smoothExp(6.5f, safeDt));
    m_smoothPitch   = lerpf(m_smoothPitch,   clampf(input.pitch,   -1.3f, 1.3f), smoothExp(6.5f, safeDt));

    const float rawAccel = (safeDt > 1e-4f) ? clampf((m_localFwd - m_lastFwdSpeed) / safeDt, -12.0f, 12.0f) : 0.0f;
    m_lastFwdSpeed = m_localFwd;
    m_accelSurge   = lerpf(m_accelSurge, clampf(rawAccel * 0.06f, -0.35f, 0.45f), smoothExp(5.0f, safeDt));

    // Locomotion state weights (forward swim, sprint, reverse push-off, airborne)
    const float fwdSpeed      = std::max(0.0f, m_localFwd);
    const float revSpeed      = std::max(0.0f, -m_localFwd);
    const float latSpeed      = std::sqrt(m_localLeft * m_localLeft + m_localUp * m_localUp);
    const float targetSprint  = (input.sprint && fwdSpeed > 2.8f) ? clampf((fwdSpeed - 2.8f) / 4.2f, 0.0f, 1.0f) : 0.0f;
    const float targetReverse = clampf(std::max((revSpeed - 0.14f) / 1.6f, wishRev), 0.0f, 1.0f) * (1.0f - targetSprint);
    const float effFwdSpeed   = std::max(fwdSpeed, latSpeed * 0.65f);
    const float targetSwim    = clampf((effFwdSpeed - 0.35f) / 5.8f, 0.0f, 1.0f) * (1.0f - targetReverse * 0.92f);
    const float targetAir     = input.isAirborne ? 1.0f : 0.0f;

    m_swimBlend     = lerpf(m_swimBlend,     targetSwim,    smoothExp(4.8f, safeDt));
    m_sprintBlend   = lerpf(m_sprintBlend,   targetSprint,  smoothExp(4.2f, safeDt));
    m_reverseBlend  = lerpf(m_reverseBlend,  targetReverse, smoothExp(6.5f, safeDt));
    m_airborneBlend = lerpf(m_airborneBlend, targetAir,     smoothExp(7.0f, safeDt));

    // 2. Rhythmic phases: flutter kick, idle sculling, reverse push-off stroke & scuba breathing
    const float turnActivity = clampf(std::abs(m_smoothYawRate) * 0.45f + std::abs(m_localLeft) * 0.14f, 0.0f, 0.85f);
    const float kickHz       = lerpf(0.68f + turnActivity * 0.35f + m_reverseBlend * 0.55f,
                               lerpf(1.42f, 2.25f, m_sprintBlend),
                               m_swimBlend);
    const float waterScale   = 1.0f - 0.45f * m_airborneBlend;

    m_swimPhase      = wrapPhase(m_swimPhase      + safeDt * kickHz * kTwoPi * waterScale);
    m_idlePhase      = wrapPhase(m_idlePhase      + safeDt * 1.15f);
    m_scullPhase     = wrapPhase(m_scullPhase     + safeDt * (1.55f + turnActivity * 0.95f));
    const float revHz = lerpf(0.78f, 1.18f, clampf(revSpeed / 4.0f, 0.0f, 1.0f));
    m_revStrokePhase = wrapPhase(m_revStrokePhase + safeDt * revHz * kTwoPi * waterScale);

    const float breathPeriod = lerpf(5.2f, 3.6f, m_sprintBlend);
    m_breathPhase = wrapPhase(m_breathPhase + safeDt * (kTwoPi / breathPeriod));

    const float bNorm = m_breathPhase / kTwoPi;
    float breathWave = 0.0f;
    if (bNorm < 0.40f) {
        const float u = bNorm / 0.40f;
        breathWave = 0.5f - 0.5f * std::cos(u * kPi);
        m_exhaling = false;
    } else {
        const float u = (bNorm - 0.40f) / 0.60f;
        breathWave = 0.5f + 0.5f * std::cos(u * kPi);
        m_exhaling = (u < 0.72f);
    }
    const float breathDelta = breathWave - 0.5f;

    for (auto& r : m_localRot) {
        r = QQuaternion();
    }

    // Two-phase reverse push-off stroke waveform (u in [0..1]):
    //  [0.00..0.44]: Crisp forward double-arm push (extend 0 -> 1, palms flat forward)
    //  [0.44..0.56]: Brief extended glide & feathering (extend ≈ 1, palms turn edge-on)
    //  [0.56..1.00]: Smooth slicing recovery back to chest (extend 1 -> 0)
    const float revU = m_revStrokePhase / kTwoPi;
    float revExtend = 0.0f;
    float revPushPower = 0.0f;
    if (revU < 0.44f) {
        const float t = revU / 0.44f;
        revExtend    = t * t * (3.0f - 2.0f * t);
        revPushPower = std::sin(t * kPi); // Peaks mid-push
    } else if (revU < 0.56f) {
        revExtend    = 1.0f;
        revPushPower = 0.0f;
    } else {
        const float t = (revU - 0.56f) / 0.44f;
        revExtend    = 1.0f - (t * t * (3.0f - 2.0f * t));
        revPushPower = 0.0f;
    }

    // 3. Torso, pelvis & traveling spine S-wave
    // Bind pose: upright (+Y head, +Z face/chest).
    // +X pitches forward toward horizontal; negative X reclines the diver clearly BACKWARD!
    const float baseTrim  = lerpf(0.64f, lerpf(1.40f, 1.50f, m_sprintBlend), m_swimBlend);
    const float revTrim   = -0.22f - 0.07f * revPushPower; // Leaning clearly back (~13..17 deg past vertical)
    const float trimAngle = clampf(lerpf(baseTrim, revTrim, m_reverseBlend)
                                       + 0.08f * clampf(-m_localUp * 0.25f, -0.5f, 0.5f),
                                   -0.42f, 1.54f);

    const float kickAmpRef = lerpf(0.14f, lerpf(0.30f, 0.43f, m_sprintBlend), m_swimBlend) * waterScale;
    const float hipRoll    = std::sin(m_swimPhase) * (0.045f + 0.075f * m_swimBlend) * (kickAmpRef / 0.32f);
    const float hipYaw     = std::cos(m_swimPhase) * (0.025f + 0.045f * m_swimBlend) * (kickAmpRef / 0.32f);
    const float hipPitchW  = std::sin(m_swimPhase * 2.0f) * 0.022f * m_swimBlend * waterScale;
    const float revRecoil  = -0.09f * revPushPower * m_reverseBlend * waterScale; // Chest leans back slightly on each push

    const float turnBend  = clampf(m_smoothYawRate * 0.14f + m_localLeft * 0.028f, -0.26f, 0.26f);
    const float pitchArch = clampf(m_smoothPitch * 0.16f + m_localUp * 0.032f, -0.18f, 0.22f);

    // Reverse adds gentle backward thoracic recline (total ~22-26 deg lean back while backing up)
    const float spineArchTotal = (0.24f * m_swimBlend + 0.06f * m_sprintBlend + pitchArch + 0.14f * m_reverseBlend);
    const float breathChest    = breathDelta * lerpf(0.055f, 0.030f, m_swimBlend);

    const float hoverBob = (std::sin(m_idlePhase) * 0.032f + breathDelta * 0.024f)
                           * (1.0f - std::max(m_swimBlend, m_reverseBlend)) * (1.0f - m_airborneBlend);

    m_localRot[BONE_PELVIS]      = rotX(trimAngle + hipPitchW + revRecoil * 0.35f) * rotY(hipYaw) * rotZ(hipRoll);
    m_localRot[BONE_SPINE_LOWER] = rotX(-spineArchTotal * 0.30f + breathChest * 0.20f + revRecoil * 0.30f)
                                   * rotY(-hipYaw * 0.45f + turnBend * 0.26f)
                                   * rotZ(-hipRoll * 0.50f - turnBend * 0.22f * m_swimBlend);
    m_localRot[BONE_SPINE_UPPER] = rotX(-spineArchTotal * 0.36f - breathChest * 0.35f + revRecoil * 0.35f)
                                   * rotY(-hipYaw * 0.35f + turnBend * 0.38f)
                                   * rotZ(-hipRoll * 0.35f - turnBend * 0.34f * m_swimBlend);
    m_localRot[BONE_CHEST]       = rotX(-spineArchTotal * 0.34f - breathChest * 0.55f + revRecoil * 0.25f)
                             * rotY(-hipYaw * 0.20f + turnBend * 0.36f)
                             * rotZ(-hipRoll * 0.15f - turnBend * 0.30f * m_swimBlend);

    // 4. Stabilized, anticipatory head & neck gaze (compensates both horizontal trim and backward recline!)
    const float idleLookYaw   = (std::sin(m_idlePhase * 0.43f) * 0.16f + std::sin(m_idlePhase * 0.19f + 1.4f) * 0.10f)
                              * (1.0f - std::max(m_swimBlend, m_reverseBlend) * 0.85f);
    const float idleLookPitch = std::sin(m_idlePhase * 0.31f + 0.7f) * 0.06f * (1.0f - m_swimBlend);

    float targetHeadYaw   = clampf(m_smoothYawRate * 0.42f + idleLookYaw, -0.82f, 0.82f);
    float targetHeadPitch = clampf(m_localUp * 0.045f + idleLookPitch, -0.35f, 0.38f);

    if (input.hasLookTarget) {
        QVector3D toTarget = input.lookTargetWorld - input.worldPos;
        if (toTarget.lengthSquared() > 0.25f) {
            toTarget.normalize();
            const float fDot = QVector3D::dotProduct(toTarget, worldFwd);
            if (fDot > 0.12f) {
                const float lDot = QVector3D::dotProduct(toTarget, worldLeft);
                const float uDot = QVector3D::dotProduct(toTarget, worldUp);
                targetHeadYaw   = clampf(std::atan2(lDot, fDot), -0.90f, 0.90f);
                targetHeadPitch = clampf(std::asin(clampf(uDot, -0.95f, 0.95f)), -0.45f, 0.45f);
            }
        }
    }

    const float headAlpha = smoothExp(7.5f, safeDt);
    m_headYaw   = lerpf(m_headYaw,   targetHeadYaw,   headAlpha);
    m_headPitch = lerpf(m_headPitch, targetHeadPitch, headAlpha);

    // Allow negative chestTilt when leaning back so neck/head nod slightly forward to keep eyes level
    const float chestTilt      = clampf(trimAngle - spineArchTotal, -0.65f, 1.48f);
    const float lookCompPitch  = clampf(-chestTilt * 0.80f - m_headPitch, -1.18f, 0.58f);
    const float headTurnLocalY =  m_headYaw * std::cos(chestTilt);
    const float headTurnLocalZ = -m_headYaw * std::sin(chestTilt);

    m_localRot[BONE_NECK] = rotX(lookCompPitch * 0.42f) * rotY(headTurnLocalY * 0.40f) * rotZ(headTurnLocalZ * 0.40f);
    m_localRot[BONE_HEAD] = rotX(lookCompPitch * 0.58f) * rotY(headTurnLocalY * 0.60f) * rotZ(headTurnLocalZ * 0.60f);

    // 5. Arms, wrists & 5-finger articulated hands
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side = (sideIdx == 0) ? 1.0f : -1.0f; // +1 = Left (+X), -1 = Right (-X)
        const int clav   = (sideIdx == 0) ? BONE_CLAVICLE_L  : BONE_CLAVICLE_R;
        const int uArm   = (sideIdx == 0) ? BONE_UPPER_ARM_L : BONE_UPPER_ARM_R;
        const int fArm   = (sideIdx == 0) ? BONE_FOREARM_L   : BONE_FOREARM_R;
        const int hand   = (sideIdx == 0) ? BONE_HAND_L      : BONE_HAND_R;
        const int thumb1 = (sideIdx == 0) ? BONE_THUMB_1_L   : BONE_THUMB_1_R;

        const float scullPh   = m_scullPhase + (sideIdx == 0 ? 0.0f : 1.35f);
        const float scullX    = std::sin(scullPh);
        const float scullFig8 = std::sin(scullPh * 2.0f);
        const float scullCos  = std::cos(scullPh);
        const float swimOpp   = std::sin(m_swimPhase + (sideIdx == 0 ? kPi : 0.0f)) * waterScale;

        const float turnSide   = clampf(side * m_smoothYawRate * 0.55f, -0.75f, 0.75f);
        const float strafeSide = clampf(side * m_localLeft * 0.08f, -0.35f, 0.35f);

        // Hover posture
        const float hoverPitch  = -0.58f + 0.16f * scullX;
        const float hoverAbduct =  0.40f + 0.16f * scullCos;
        const float hoverElbow  = -0.72f + 0.18f * std::sin(scullPh - 0.65f);

        // Cruise & Sprint postures
        const float cruisePitch  = -0.22f + 0.09f * swimOpp + 0.12f * m_accelSurge;
        const float cruiseAbduct =  0.28f + 0.06f * std::cos(m_swimPhase + (sideIdx == 0 ? 0.0f : kPi));
        const float cruiseElbow  = -0.44f + 0.10f * std::sin(m_swimPhase + (sideIdx == 0 ? kPi : 0.0f) - 0.6f);

        const float sprintPitch  =  0.07f + 0.05f * swimOpp;
        const float sprintAbduct =  0.175f + 0.025f * std::cos(m_swimPhase);
        const float sprintElbow  = -0.15f + 0.04f * swimOpp;

        const float swimPitch  = lerpf(cruisePitch,  sprintPitch,  m_sprintBlend);
        const float swimAbduct = lerpf(cruiseAbduct, sprintAbduct, m_sprintBlend);
        const float swimElbow  = lerpf(cruiseElbow,  sprintElbow,  m_sprintBlend);

        // Reverse push-off stroke (symmetrical two-handed forward thrust, zero circular waving):
        //  Tucked at chest (revExtend=0): elbows bent back near ribs, hands ready at chest
        //  Full thrust     (revExtend=1): arms driven straight forward & slightly out, palms pushing water forward
        const float revPitch  = lerpf(-0.34f, -1.42f, revExtend);
        const float revAbduct = lerpf( 0.24f,  0.46f, revExtend) + 0.06f * revPushPower;
        const float revElbow  = lerpf(-1.58f, -0.16f, revExtend);

        const float fwdOrHoverPitch  = lerpf(hoverPitch,  swimPitch,  m_swimBlend);
        const float fwdOrHoverAbduct = lerpf(hoverAbduct, swimAbduct, m_swimBlend);
        const float fwdOrHoverElbow  = lerpf(hoverElbow,  swimElbow,  m_swimBlend);

        const float uPitch = clampf(lerpf(fwdOrHoverPitch, revPitch, m_reverseBlend)
                                        + turnSide * 0.22f + 0.06f * m_accelSurge * (1.0f - m_reverseBlend),
                                    -1.52f, 0.16f);
        const float uAbduct = clampf(lerpf(fwdOrHoverAbduct, revAbduct, m_reverseBlend)
                                         - turnSide * 0.14f + strafeSide * 0.18f
                                         + 0.12f * m_airborneBlend,
                                     0.16f, 1.15f);
        const float elbowBend = clampf(lerpf(fwdOrHoverElbow, revElbow, m_reverseBlend)
                                           - std::max(0.0f, turnSide) * 0.18f,
                                       -1.65f, -0.08f);

        const float clavLift  = clampf(lerpf(0.04f, -0.03f, m_swimBlend) + (uAbduct - 0.30f) * 0.14f
                                          + breathDelta * 0.035f + m_reverseBlend * (0.04f + 0.05f * revExtend),
                                      -0.08f, 0.22f);
        const float clavFwd   = clampf(-uPitch * 0.12f + m_reverseBlend * 0.10f * revExtend, -0.06f, 0.22f);

        // Wrist dorsiflexion (+side * Z) presses the flat of both palms straight forward during the push,
        // then flattens edge-on during recovery to slice cleanly back to the chest without drag
        const float baseTwist     = lerpf(0.14f + 0.18f * scullFig8, lerpf(0.18f, 0.26f, m_sprintBlend), m_swimBlend);
        const float revArmTwist   = lerpf(-0.22f, -0.42f, revPushPower); // Subtle inward thumb angle while pushing
        const float armTwist      = lerpf(baseTwist, revArmTwist, m_reverseBlend);

        const float baseWristFlex = lerpf(0.18f * std::sin(scullPh - 1.15f),
                                          0.09f * std::sin(m_swimPhase + (sideIdx == 0 ? kPi : 0.0f) - 1.25f),
                                          m_swimBlend) * waterScale;
        const float revWristExt   = lerpf(-0.14f, 0.96f, smoothstepf(0.05f, 0.65f, revPushPower)) * waterScale;
        const float wristFlex     = lerpf(baseWristFlex, revWristExt, m_reverseBlend);

        const float baseWristPitch = lerpf(0.12f * scullFig8, lerpf(0.06f, -0.05f, m_sprintBlend), m_swimBlend) * waterScale;
        const float wristPitch     = lerpf(baseWristPitch, 0.06f * revPushPower, m_reverseBlend);

        const float forearmPronate = lerpf(0.16f * scullCos * (1.0f - m_swimBlend * 0.7f),
                                           lerpf(0.08f, -0.26f, revPushPower),
                                           m_reverseBlend);

        m_localRot[clav] = rotZ(side * clavLift) * rotY(-side * clavFwd);
        m_localRot[uArm] = rotX(uPitch) * rotZ(side * uAbduct) * rotY(side * armTwist);
        m_localRot[fArm] = rotX(elbowBend) * rotY(side * forearmPronate);
        m_localRot[hand] = rotZ(side * wristFlex) * rotX(wristPitch);

        // Fingers: firm flat paddle during forward push, softly relaxed during slicing recovery
        const float baseCurl = lerpf(lerpf(0.32f + 0.10f * std::sin(scullPh - 1.4f),
                                           lerpf(0.20f, 0.12f, m_sprintBlend),
                                           m_swimBlend),
                                     lerpf(0.32f, 0.07f, revPushPower),
                                     m_reverseBlend);
        const float splayAmp = lerpf(lerpf(0.075f, lerpf(0.032f, 0.008f, m_sprintBlend), m_swimBlend),
                                     lerpf(0.038f, 0.006f, revPushPower),
                                     m_reverseBlend);
        const float waveAmp  = lerpf(0.13f, lerpf(0.07f, 0.03f, m_sprintBlend), m_swimBlend)
                              * (1.0f - 0.75f * m_reverseBlend) * waterScale;

        for (int f = 0; f < 5; ++f) {
            const int b0 = thumb1 + f * 3;
            const float fLag  = static_cast<float>(f) * 0.42f;
            const float fWave = waveAmp * std::sin(scullPh * 1.25f - fLag);
            const float curl  = clampf(baseCurl + static_cast<float>(f) * 0.042f + fWave, 0.04f, 0.88f);

            if (f == 0) {
                m_localRot[b0 + 0] = rotZ(-side * (curl * 0.58f)) * rotY(side * lerpf(0.34f, 0.22f, std::max(m_sprintBlend, m_reverseBlend)));
                m_localRot[b0 + 1] = rotZ(-side * (curl * 0.72f));
                m_localRot[b0 + 2] = rotZ(-side * (curl * 0.82f));
            } else {
                const float splay = (static_cast<float>(f) - 2.25f) * splayAmp;
                const float p1 = curl * 0.78f;
                const float p2 = curl * 1.04f + 0.05f * std::sin(scullPh * 1.25f - fLag - 0.5f) * waterScale;
                const float p3 = curl * 0.88f + 0.07f * std::sin(scullPh * 1.25f - fLag - 1.0f) * waterScale;
                m_localRot[b0 + 0] = rotX(splay) * rotZ(-side * clampf(p1, 0.03f, 0.95f));
                m_localRot[b0 + 1] = rotZ(-side * clampf(p2, 0.03f, 1.05f));
                m_localRot[b0 + 2] = rotZ(-side * clampf(p3, 0.02f, 0.95f));
            }
        }
    }

    // 6. Legs & whip-like 2-segment flexible scuba fins (forward flutter kick + reclined reverse balance kick)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float side   = (sideIdx == 0) ? 1.0f : -1.0f;
        const int thigh    = (sideIdx == 0) ? BONE_THIGH_L   : BONE_THIGH_R;
        const int shin     = (sideIdx == 0) ? BONE_SHIN_L    : BONE_SHIN_R;
        const int foot     = (sideIdx == 0) ? BONE_FOOT_L    : BONE_FOOT_R;
        const int finMid   = (sideIdx == 0) ? BONE_FIN_MID_L : BONE_FIN_MID_R;
        const int finTip   = (sideIdx == 0) ? BONE_FIN_TIP_L : BONE_FIN_TIP_R;

        const float ph     = m_swimPhase + (sideIdx == 0 ? 0.0f : kPi);
        const float legAmp = lerpf(0.16f + turnActivity * 0.08f + m_reverseBlend * 0.14f,
                                   lerpf(0.28f, 0.41f, m_sprintBlend),
                                   m_swimBlend) * waterScale;

        const float hoverHipBias = -0.22f;
        const float swimHipBias  =  lerpf(-0.02f, 0.03f, m_sprintBlend);
        const float revHipBias   = -0.44f; // Legs angled naturally forward-down while torso leans back
        const float hipSwing     = std::sin(ph) * legAmp
                               + lerpf(lerpf(hoverHipBias, swimHipBias, m_swimBlend), revHipBias, m_reverseBlend);

        const float rawKneeWave = std::sin(ph - 0.88f);
        const float asymKnee    = (rawKneeWave > 0.0f) ? (rawKneeWave * 1.18f) : (rawKneeWave * 0.62f);
        const float fwdKnee     = lerpf(0.46f, lerpf(0.22f, 0.14f, m_sprintBlend), m_swimBlend) + asymKnee * legAmp * 1.12f;
        const float revKnee     = 0.58f + std::sin(ph + 0.65f) * legAmp * 1.15f;
        const float kneeBend    = clampf(lerpf(fwdKnee, revKnee, m_reverseBlend), 0.05f, 1.32f);

        const float finPressure = lerpf(0.75f + m_reverseBlend * 0.30f,
                                        lerpf(1.15f, 1.42f, m_sprintBlend),
                                        m_swimBlend) * waterScale;
        const float fwdAnkle = std::sin(ph - 1.52f) * legAmp * 0.78f * finPressure + lerpf(0.06f, 0.18f, m_swimBlend);
        const float revAnkle = std::sin(ph + 1.15f) * legAmp * 0.85f * finPressure - 0.14f;
        const float ankleFlex = lerpf(fwdAnkle, revAnkle, m_reverseBlend);

        const float fwdFin1 = std::sin(ph - 2.12f) * legAmp * 1.10f * finPressure;
        const float fwdFin2 = std::sin(ph - 2.74f) * legAmp * 1.38f * finPressure;
        const float revFin1 = std::sin(ph + 1.65f) * legAmp * 1.10f * finPressure;
        const float revFin2 = std::sin(ph + 2.20f) * legAmp * 1.30f * finPressure;

        const float hipSplay = clampf(lerpf(0.034f, lerpf(0.022f, 0.016f, m_sprintBlend), m_swimBlend)
                                          + std::abs(m_smoothYawRate) * 0.012f
                                          + m_reverseBlend * 0.026f,
                                          0.015f, 0.095f);
        const float hipTwist = side * lerpf(0.06f, 0.02f, m_swimBlend);

        m_localRot[thigh]  = rotX(hipSwing) * rotZ(side * hipSplay) * rotY(hipTwist);
        m_localRot[shin]   = rotX(kneeBend);
        m_localRot[foot]   = rotX(ankleFlex);
        m_localRot[finMid] = rotX(lerpf(fwdFin1, revFin1, m_reverseBlend));
        m_localRot[finTip] = rotX(lerpf(fwdFin2, revFin2, m_reverseBlend));
    }

    // 7. Forward Kinematics -> World Space -> Skinning Matrices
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
        m_globalMat[i]    = (p < 0) ? (worldRoot * localM) : (m_globalMat[p] * localM);
        m_skinMatrices[i] = m_globalMat[i] * skeleton.invBindMatrices[i];
    }

    m_regulatorWorldPos = m_globalMat[BONE_HEAD].map(skeleton.regulatorLocalPos);
    m_headForwardWorld  = m_globalMat[BONE_HEAD].mapVector(QVector3D(0.0f, 0.0f, 1.0f)).normalized();
}
