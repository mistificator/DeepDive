#pragma once

#include "DiverModel.h"
#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>
#include <array>

struct DiverAnimInput {
    QVector3D worldPos{0.0f, 0.0f, 0.0f};
    QVector3D velocity{0.0f, 0.0f, 0.0f};
    QVector3D wishDir{0.0f, 0.0f, 0.0f};

    float yaw      = 0.0f; // Radians, +Z rotated toward +X
    float pitch    = 0.0f; // Radians, positive tilts +Z upward (+Y)
    float bank     = 0.0f; // Radians, roll around +Z
    float yawRate  = 0.0f; // Angular velocity (rad/s) for anticipatory head turn

    bool  sprint     = false;
    bool  isAirborne = false;

    // Optional world-space point of interest (e.g., whale / angler / wreck)
    bool      hasLookTarget = false;
    QVector3D lookTargetWorld{0.0f, 0.0f, 0.0f};
};

class DiverAnimator {
public:
    DiverAnimator();

    void reset(const DiverSkeleton& skeleton);
    void update(float dt, const DiverSkeleton& skeleton, const DiverAnimInput& input);
    void translateWorld(const QVector3D& delta);

    const std::array<QMatrix4x4, DIVER_MAX_BONES>& skinMatrices() const { return m_skinMatrices; }
    QVector3D boneWorldPos(DiverBone bone) const {
        return m_globalMat[static_cast<int>(bone)].column(3).toVector3D();
    }
    bool      isInitialized() const { return m_initialized; }
    QVector3D regulatorWorldPos() const { return m_regulatorWorldPos; }
    QVector3D headForwardWorld() const { return m_headForwardWorld; }
    float     swimBlend() const { return m_swimBlend; }
    float     breathPhase() const { return m_breathPhase; }
    bool      isExhaling() const { return m_exhaling; }

private:
    std::array<QQuaternion, DIVER_BONE_COUNT> m_localRot{};
    std::array<QMatrix4x4, DIVER_BONE_COUNT>  m_globalMat{};
    std::array<QMatrix4x4, DIVER_MAX_BONES>   m_skinMatrices{};

    QVector3D m_regulatorWorldPos{0.0f, 0.0f, 0.0f};
    QVector3D m_headForwardWorld{0.0f, 0.0f, 1.0f};

    float m_swimPhase      = 0.0f;
    float m_idlePhase      = 0.0f;
    float m_scullPhase     = 0.0f;
    float m_revStrokePhase = 0.0f;
    float m_breathPhase    = 0.0f;
    float m_swimBlend      = 0.0f;
    float m_sprintBlend    = 0.0f;
    float m_reverseBlend   = 0.0f;
    float m_airborneBlend  = 0.0f;

    float m_localFwd       = 0.0f;
    float m_localLeft      = 0.0f;
    float m_localUp        = 0.0f;
    float m_lastFwdSpeed   = 0.0f;
    float m_accelSurge     = 0.0f;
    float m_smoothYawRate  = 0.0f;
    float m_smoothBank     = 0.0f;
    float m_smoothPitch    = 0.0f;

    float m_headYaw        = 0.0f;
    float m_headPitch      = 0.0f;
    bool  m_exhaling       = false;
    bool  m_initialized    = false;
};
