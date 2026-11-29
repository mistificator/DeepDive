#include "DeepDiveEngine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace {
constexpr float PI     = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

// Large negative surface margin disables the water-surface ceiling in CollisionWorld
// while preserving terrain, spire, boulder, shipwreck, and caldera wall collisions.
constexpr float AIRBORNE_SURFACE_MARGIN = -220.0f;
constexpr float BULLET_TIME_MIN_SCALE   = 0.26f;

inline float wrapAngle(float a) {
    while (a > PI)  a -= TWO_PI;
    while (a < -PI) a += TWO_PI;
    return a;
}

inline QVector3D faunaLocalToWorld(const FaunaAgent& a, const QVector3D& localPos) {
    const QVector3D s = localPos * a.scale;
    const float cy = std::cos(a.yaw),   sy = std::sin(a.yaw);
    const float cp = std::cos(a.pitch), sp = std::sin(a.pitch);
    const float cb = std::cos(a.bank),  sb = std::sin(a.bank);

    const QVector3D v1(cb * s.x() - sb * s.y(),
                       sb * s.x() + cb * s.y(),
                       s.z());
    const QVector3D v2(v1.x(),
                       cp * v1.y() + sp * v1.z(),
                       -sp * v1.y() + cp * v1.z());
    const QVector3D v3(cy * v2.x() + sy * v2.z(),
                       v2.y(),
                       -sy * v2.x() + cy * v2.z());
    return v3 + a.pos;
}

constexpr const char* BIOME_NAMES[4] = {
    "Tropical Reef (Vibrant)",
    "Kelp Reef (Emerald)",
    "Purple Grotto",
    "Abyssal Trench"
};

constexpr const char* CAMERA_MODE_NAMES[6] = {
    "1st Person",
    "3rd Person (Fish)",
    "3rd Person (Manta)",
    "3rd Person (Bathyscaphe)",
    "3rd Person (Diver M)",
    "3rd Person (Diver F)"
};

constexpr const char* THIRD_PERSON_VIEW_NAMES[4] = {
    "Rear",
    "Front",
    "Side",
    "Far Rear"
};
} // namespace

// ============================================================================
// LIFECYCLE & WORLD SETUP
// ============================================================================

DeepDiveEngine::DeepDiveEngine() {
    std::random_device rd;
    const auto timeSeed = static_cast<uint32_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    m_rng.seed(rd() ^ timeSeed);

    m_diverSkeletonMale   = DiverSkeleton::build(DiverProportions::forGender(DiverGender::Male));
    m_diverSkeletonFemale = DiverSkeleton::build(DiverProportions::forGender(DiverGender::Female));
    m_diverAnimator.reset(m_diverSkeletonMale);

    m_sprayGpuVerts.reserve(MAX_SPRAY_PARTICLES);
    configurePlayerAvatar(true);
}

void DeepDiveEngine::setWorld(WorldData&& world, uint32_t seed) {
    m_seed = seed;
    m_world = std::move(world);
    m_playerColliding = false;
    m_wasPlayerColliding = false;
    m_fishHashNext.resize(m_world.fishAgents.size(), -1);

    // Initialize staggered runtime AI state for shoreline crabs
    m_crabStates.resize(m_world.crabAgents.size());
    for (size_t i = 0; i < m_crabStates.size(); ++i) {
        const float h1 = ProcMath::hash3(static_cast<int>(i), 1, 7, seed + 7103u);
        const float h2 = ProcMath::hash3(static_cast<int>(i), 2, 11, seed + 7103u);
        auto& st = m_crabStates[i];
        st.behavior = (h1 > 0.42f) ? CrabBehavior::Scuttle : CrabBehavior::Idle;
        st.stateTimer = 0.6f + h2 * 2.8f;
        st.sideSign = (i % 2 == 0) ? 1.0f : -1.0f;
        st.walkBlend = 0.0f;
        st.currentSpeed = 0.0f;
    }

    m_isAirborne = false;
    m_camAboveWater = false;
    m_camWaterHeight = ProcMath::WATER_SURFACE_Y;
    m_airborneTime = 0.0f;
    m_airTrailTimer = 0.0f;
    m_breachCooldown = 0.0f;
    m_surfaceWakeTimer = 0.0f;
    m_bulletTimeRealElapsed = 0.0f;
    m_timeScale = 1.0f;
    m_bulletTimeFactor = 0.0f;
    m_splashScreenAmount = 0.0f;
    m_lensWetness = 0.0f;
    m_dynamicFovOffset = 0.0f;
    m_diverYawRate = 0.0f;

    m_thirdPersonView = ThirdPersonView::Rear;
    m_camOrbitYaw = 0.0f;
    m_camDistMult = 1.0f;
    m_camLiftY    = 0.44f;
    m_camSideOff  = 0.0f;

    for (auto& sp : m_sprayPool) sp.active = false;
    m_sprayCursor = 0;
    m_sprayGpuVerts.clear();

    m_world.collision.resolveSphereCollision(
        m_playerPos, &m_playerVel,
        playerCollisionRadius(), playerFloorMargin(), playerSurfaceMargin());

    spawnWhalePass(true);
    refreshWhaleColliders();
    configurePlayerAvatar(true);
    m_diverAnimator.reset(activeDiverSkeleton());

    m_camArmDist = defaultCameraArmDist();
    updatePlayerAvatarAndCamera(0.016f, 0.016f, QVector3D(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, false, false);
    refreshLureLights();
}

// ============================================================================
// CONTROLS, CAMERA MODE & STATE QUERIES
// ============================================================================

void DeepDiveEngine::cycleBiome() {
    m_paletteIndex = (m_paletteIndex + 1) % 4;
}

void DeepDiveEngine::toggleHeadlight() {
    m_headlightEnabled = !m_headlightEnabled;
}

QVector3D DeepDiveEngine::headlightColor() const {
    if (!isHeadlightActive()) {
        return QVector3D(0.0f, 0.0f, 0.0f);
    }
    return QVector3D(1.38f, 1.26f, 0.98f);
}

const DiverSkeleton& DeepDiveEngine::activeDiverSkeleton() const {
    return (m_cameraMode == CameraMode::ThirdPersonDiverFemale)
    ? m_diverSkeletonFemale
    : m_diverSkeletonMale;
}

void DeepDiveEngine::cycleCameraMode() {
    const int next = (static_cast<int>(m_cameraMode) + 1) % 6;
    m_cameraMode = static_cast<CameraMode>(next);

    // Bathyscaphe and scuba divers stay buoyant on the waves rather than flying in bullet-time
    if ((m_cameraMode == CameraMode::ThirdPersonBathyscaphe || isDiverCameraMode()) && m_isAirborne) {
        const float waveY = ProcMath::sampleWaterWaveHeight(m_playerPos.x(), m_playerPos.z(), m_time);
        m_isAirborne = false;
        m_bulletTimeRealElapsed = 0.0f;
        m_playerPos.setY(std::min(m_playerPos.y(), waveY - 0.25f));
        m_playerVel.setY(std::min(m_playerVel.y(), 0.0f));
    }

    configurePlayerAvatar(true);
    if (isDiverCameraMode()) {
        m_diverYawRate = 0.0f;
        m_diverAnimator.reset(activeDiverSkeleton());
    }

    // Ensure the resized player hull is clear of rocks
    m_world.collision.resolveSphereCollision(
        m_playerPos, &m_playerVel,
        playerCollisionRadius(), playerFloorMargin(),
        m_isAirborne ? AIRBORNE_SURFACE_MARGIN : playerSurfaceMargin());

    float unusedImpact = 0.0f;
    resolveFaunaAndPlayerCollisions(unusedImpact);

    m_camArmDist = defaultCameraArmDist() * m_camDistMult;
    updatePlayerAvatarAndCamera(0.016f, 0.016f, QVector3D(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, false, false);
}

void DeepDiveEngine::cycleThirdPersonView() {
    const int next = (static_cast<int>(m_thirdPersonView) + 1) % 4;
    m_thirdPersonView = static_cast<ThirdPersonView>(next);
}

void DeepDiveEngine::summonWhaleNearPlayer() {
    spawnWhalePass(true);
    refreshWhaleColliders();
}

const char* DeepDiveEngine::cameraModeName() const {
    return CAMERA_MODE_NAMES[static_cast<int>(m_cameraMode)];
}

const char* DeepDiveEngine::thirdPersonViewName() const {
    return THIRD_PERSON_VIEW_NAMES[static_cast<int>(m_thirdPersonView)];
}

QVector3D DeepDiveEngine::controlForward() const {
    return QVector3D(
               std::sin(m_yaw) * std::cos(m_pitch),
               std::sin(m_pitch),
               -std::cos(m_yaw) * std::cos(m_pitch)
               ).normalized();
}

QVector3D DeepDiveEngine::controlRight() const {
    return QVector3D(std::cos(m_yaw), 0.0f, std::sin(m_yaw)).normalized();
}

QVector3D DeepDiveEngine::cameraForward() const {
    const float viewYaw = (m_cameraMode == CameraMode::FirstPerson) ? m_yaw : (m_yaw + m_camOrbitYaw);
    return QVector3D(
               std::sin(viewYaw) * std::cos(m_pitch),
               std::sin(m_pitch),
               -std::cos(viewYaw) * std::cos(m_pitch)
               ).normalized();
}

QVector3D DeepDiveEngine::cameraRight() const {
    const float viewYaw = (m_cameraMode == CameraMode::FirstPerson) ? m_yaw : (m_yaw + m_camOrbitYaw);
    return QVector3D(std::cos(viewYaw), 0.0f, std::sin(viewYaw)).normalized();
}

float DeepDiveEngine::diveDepth() const {
    return std::max(0.0f, ProcMath::WATER_SURFACE_Y - m_playerPos.y());
}

float DeepDiveEngine::surfaceAltitude() const {
    const float waveY = ProcMath::sampleWaterWaveHeight(m_playerPos.x(), m_playerPos.z(), m_time);
    return m_playerPos.y() - waveY;
}

float DeepDiveEngine::radialDistance() const {
    return std::sqrt(m_playerPos.x() * m_playerPos.x() + m_playerPos.z() * m_playerPos.z());
}

const char* DeepDiveEngine::biomeName() const {
    return BIOME_NAMES[m_paletteIndex];
}

BiomeVisuals DeepDiveEngine::biomeVisuals() const {
    BiomeVisuals v;
    v.sunDir = QVector3D(-0.28f, 0.92f, -0.22f).normalized();

    if (m_paletteIndex == 0) {
        // Tropical Reef (Vibrant)
        v.waterShallow = QVector3D(0.11f, 0.68f, 0.78f);
        v.waterDeep    = QVector3D(0.02f, 0.24f, 0.38f);
        v.sunColor     = QVector3D(0.94f, 1.06f, 0.96f);
        v.carpetTint   = QVector3D(0.28f, 0.90f, 0.44f);
        v.kelpTint     = QVector3D(0.88f, 1.06f, 0.60f);
        v.vibrance     = 1.38f;
        v.fogScale     = 1.05f;
    } else if (m_paletteIndex == 1) {
        // Kelp Reef (Emerald)
        v.waterShallow = QVector3D(0.12f, 0.62f, 0.66f);
        v.waterDeep    = QVector3D(0.025f, 0.22f, 0.30f);
        v.sunColor     = QVector3D(0.68f, 0.98f, 0.96f);
        v.carpetTint   = QVector3D(0.20f, 0.78f, 0.46f);
        v.kelpTint     = QVector3D(0.74f, 0.98f, 0.54f);
        v.vibrance     = 1.15f;
        v.fogScale     = 1.12f;
    } else if (m_paletteIndex == 2) {
        // Purple Grotto
        v.waterShallow = QVector3D(0.38f, 0.42f, 0.72f);
        v.waterDeep    = QVector3D(0.11f, 0.08f, 0.26f);
        v.sunColor     = QVector3D(0.80f, 0.86f, 1.12f);
        v.carpetTint   = QVector3D(0.98f, 0.28f, 0.72f);
        v.kelpTint     = QVector3D(0.90f, 0.46f, 0.98f);
        v.vibrance     = 1.24f;
        v.fogScale     = 1.12f;
    } else {
        // Abyssal Trench
        v.waterShallow = QVector3D(0.07f, 0.38f, 0.54f);
        v.waterDeep    = QVector3D(0.01f, 0.08f, 0.16f);
        v.sunColor     = QVector3D(0.52f, 0.88f, 1.02f);
        v.carpetTint   = QVector3D(0.18f, 0.60f, 0.66f);
        v.kelpTint     = QVector3D(0.46f, 0.80f, 0.72f);
        v.vibrance     = 1.08f;
        v.fogScale     = 1.25f;
    }

    return v;
}

// ============================================================================
// THIRD-PERSON AVATAR, DIVER SKELETON & SPRING-ARM CAMERA
// ============================================================================

void DeepDiveEngine::configurePlayerAvatar(bool resetOrientation) {
    if (m_cameraMode == CameraMode::ThirdPersonFish) {
        m_playerAvatar.type           = FAUNA_TYPE_FISH;
        m_playerAvatar.scale          = 0.85f;
        m_playerAvatar.boundingRadius = 0.72f;
        m_playerAvatar.cruiseSpeed    = 6.5f;
        m_playerAvatar.tint           = QVector3D(1.18f, 0.94f, 0.54f);
    } else if (m_cameraMode == CameraMode::ThirdPersonManta) {
        m_playerAvatar.type           = FAUNA_TYPE_MANTA;
        m_playerAvatar.scale          = 1.35f;
        m_playerAvatar.boundingRadius = 2.05f;
        m_playerAvatar.cruiseSpeed    = 8.0f;
        m_playerAvatar.tint           = QVector3D(0.96f, 1.06f, 1.16f);
    } else if (m_cameraMode == CameraMode::ThirdPersonBathyscaphe) {
        m_playerAvatar.type           = FAUNA_TYPE_BATHYSCAPHE;
        m_playerAvatar.scale          = 1.18f;
        m_playerAvatar.boundingRadius = 1.95f;
        m_playerAvatar.cruiseSpeed    = 7.5f;
        m_playerAvatar.tint           = QVector3D(1.0f, 1.0f, 1.0f);
    } else if (isDiverCameraMode()) {
        m_playerAvatar.type           = -1.0f; // Rendered via dedicated skeletal diver pipeline
        m_playerAvatar.scale          = 1.0f;
        m_playerAvatar.boundingRadius = (m_cameraMode == CameraMode::ThirdPersonDiverMale) ? 0.95f : 0.88f;
        m_playerAvatar.cruiseSpeed    = 5.2f;
        m_playerAvatar.tint           = QVector3D(1.0f, 1.0f, 1.0f);
    }

    m_playerAvatar.pos = m_playerPos;
    m_playerAvatar.vel = m_playerVel;

    if (resetOrientation) {
        const QVector3D fwd = controlForward();
        const float horiz = std::sqrt(fwd.x() * fwd.x() + fwd.z() * fwd.z());
        const float pitchLim = (m_cameraMode == CameraMode::ThirdPersonBathyscaphe)
                                   ? 0.42f
                                   : (isDiverCameraMode() ? 0.75f : 0.55f);
        m_playerAvatar.yaw   = std::atan2(fwd.x(), fwd.z());
        m_playerAvatar.pitch = ProcMath::clamp(std::atan2(fwd.y(), std::max(horiz, 0.1f)), -pitchLim, pitchLim);
        m_playerAvatar.bank  = 0.0f;
    }
}

float DeepDiveEngine::playerCollisionRadius() const {
    if (m_cameraMode == CameraMode::ThirdPersonFish)        return 0.72f;
    if (m_cameraMode == CameraMode::ThirdPersonManta)       return 1.95f;
    if (m_cameraMode == CameraMode::ThirdPersonBathyscaphe) return 1.60f;
    if (m_cameraMode == CameraMode::ThirdPersonDiverMale)   return 0.95f;
    if (m_cameraMode == CameraMode::ThirdPersonDiverFemale) return 0.88f;
    return 1.45f;
}

float DeepDiveEngine::playerFloorMargin() const {
    if (m_cameraMode == CameraMode::ThirdPersonFish)        return 0.40f;
    if (m_cameraMode == CameraMode::ThirdPersonManta)       return 0.90f;
    if (m_cameraMode == CameraMode::ThirdPersonBathyscaphe) return 0.15f;
    if (isDiverCameraMode())                                return 0.52f;
    return 0.45f;
}

float DeepDiveEngine::playerSurfaceMargin() const {
    if (m_cameraMode == CameraMode::ThirdPersonFish)        return 0.85f;
    if (m_cameraMode == CameraMode::ThirdPersonManta)       return 1.40f;
    if (m_cameraMode == CameraMode::ThirdPersonBathyscaphe) return 0.18f;
    if (isDiverCameraMode())                                return 0.35f;
    return 1.60f;
}

float DeepDiveEngine::defaultCameraArmDist() const {
    if (m_cameraMode == CameraMode::ThirdPersonFish)        return 4.2f;
    if (m_cameraMode == CameraMode::ThirdPersonManta)       return 9.2f;
    if (m_cameraMode == CameraMode::ThirdPersonBathyscaphe) return 8.4f;
    if (m_cameraMode == CameraMode::ThirdPersonDiverMale)   return 3.85f;
    if (m_cameraMode == CameraMode::ThirdPersonDiverFemale) return 3.55f;
    return 0.0f;
}

bool DeepDiveEngine::isCameraPointClear(const QVector3D& pt, float radius, bool allowAboveWater) const {
    if (!allowAboveWater && pt.y() > ProcMath::WATER_SURFACE_Y - radius) {
        return false;
    }

    const float rHoriz = std::sqrt(pt.x() * pt.x() + pt.z() * pt.z());
    if (rHoriz > ProcMath::BASIN_INNER_RADIUS - radius) {
        return false;
    }

    const auto& col = m_world.collision;
    if (pt.y() < col.sampleHeight(pt.x(), pt.z()) + radius) {
        return false;
    }

    if (!col.cellSpheres.empty() && col.chunksPerSide > 0) {
        const int minCx = std::clamp(static_cast<int>(std::floor((pt.x() - radius + col.worldHalfSize) / col.chunkSize)),
                                     0, col.chunksPerSide - 1);
        const int maxCx = std::clamp(static_cast<int>(std::floor((pt.x() + radius + col.worldHalfSize) / col.chunkSize)),
                                     0, col.chunksPerSide - 1);
        const int minCz = std::clamp(static_cast<int>(std::floor((pt.z() - radius + col.worldHalfSize) / col.chunkSize)),
                                     0, col.chunksPerSide - 1);
        const int maxCz = std::clamp(static_cast<int>(std::floor((pt.z() + radius + col.worldHalfSize) / col.chunkSize)),
                                     0, col.chunksPerSide - 1);
        for (int cz = minCz; cz <= maxCz; ++cz) {
            for (int cx = minCx; cx <= maxCx; ++cx) {
                for (uint32_t id : col.cellSpheres[cz * col.chunksPerSide + cx]) {
                    const auto& sph = col.spheres[id];
                    const float rSum = sph.radius + radius;
                    if ((pt - sph.center).lengthSquared() < rSum * rSum) {
                        return false;
                    }
                }
            }
        }
    }

    // Prevent the third-person camera from clipping inside the whale
    if ((pt - m_whale.pos).lengthSquared() < (m_whaleBroadRadius + radius) * (m_whaleBroadRadius + radius)) {
        for (const auto& ws : m_whaleColliders) {
            const float rSum = ws.radius + radius;
            if ((pt - ws.center).lengthSquared() < rSum * rSum) {
                return false;
            }
        }
    }

    return true;
}

void DeepDiveEngine::updatePlayerAvatarAndCamera(float realDt, float simDt,
                                                 const QVector3D& wishDir,
                                                 float moveForward, float moveRight,
                                                 bool moving, bool sprint) {
    if (m_cameraMode == CameraMode::FirstPerson) {
        m_camPos = m_playerPos;
        m_camArmDist = 0.0f;
        m_headlightPos = m_playerPos;
        m_headlightDir = controlForward();
        return;
    }

    const bool isManta = (m_cameraMode == CameraMode::ThirdPersonManta);
    const bool isSub   = (m_cameraMode == CameraMode::ThirdPersonBathyscaphe);
    const bool isDiver = isDiverCameraMode();
    const float speed  = m_playerVel.length();
    const float prevAvatarYaw = m_playerAvatar.yaw;

    const QVector3D ctrlFwd = controlForward();
    const QVector3D avatarFwdXZ(std::sin(m_playerAvatar.yaw), 0.0f, std::cos(m_playerAvatar.yaw));

    // True reverse movement (S key) for scuba divers and bathyscaphe — never flip 180 deg toward camera
    const bool wantsReverse    = (isDiver || isSub) && !m_isAirborne && (moveForward < -0.05f);
    const bool coastingReverse = (isDiver || isSub) && !m_isAirborne && !moving
                                 && (QVector3D::dotProduct(m_playerVel, avatarFwdXZ) < -0.15f);

    // Update avatar transform and swim/propeller cycle phase
    m_playerAvatar.pos = m_playerPos;
    m_playerAvatar.vel = m_playerVel;

    if (isSub) {
        // Stern propeller spins forward on normal thrust and backward on reverse
        const float propSpinRate = 3.6f + speed * 2.15f + (moving ? (sprint ? 12.5f : 5.5f) : 0.0f);
        const float propDir = (wantsReverse || coastingReverse) ? -1.0f : 1.0f;
        m_playerAvatar.phase = std::fmod(m_playerAvatar.phase + simDt * propSpinRate * propDir + TWO_PI * 16.0f,
                                         TWO_PI * 16.0f);
    } else if (!isDiver) {
        const float phaseRate = isManta
                                    ? (m_isAirborne ? (0.06f + speed * 0.055f) : (0.10f + speed * 0.085f))
                                    : (m_isAirborne ? (0.45f + speed * 0.28f)  : (0.30f + speed * 0.24f));
        m_playerAvatar.phase = std::fmod(m_playerAvatar.phase + simDt * phaseRate, TWO_PI * 16.0f);
    }

    const float turnSmooth = isSub ? 3.8f
                                   : (isDiver ? 5.6f
                                              : (m_isAirborne ? (isManta ? 6.5f : 10.5f)
                                                              : (isManta ? 5.2f : 9.5f)));
    const float maxPitch   = isSub ? 0.44f
                                 : (isDiver ? 0.82f
                                            : (m_isAirborne ? 1.05f : (isManta ? 0.55f : 0.72f)));
    const float maxBank    = isSub ? 0.20f : (isDiver ? 0.34f : (isManta ? 0.42f : 0.48f));

    const float waveAtPlayer = ProcMath::sampleWaterWaveHeight(m_playerPos.x(), m_playerPos.z(), m_time);
    const bool subAtSurface = isSub && (m_playerPos.y() > waveAtPlayer - 1.15f);

    QVector3D steerDir(0.0f, 0.0f, 0.0f);
    if (m_isAirborne && speed > 0.5f) {
        // In mid-air, align the fish/manta smoothly along its ballistic arc
        steerDir = m_playerVel / speed;
    } else if (wantsReverse) {
        // Keep diver / bathyscaphe facing forward along control heading while backing up
        steerDir = ctrlFwd;
    } else if (moving && wishDir.lengthSquared() > 1e-4f) {
        steerDir = wishDir.normalized();
    } else if (speed > 0.65f && !coastingReverse) {
        steerDir = m_playerVel / speed;
    }

    if (steerDir.lengthSquared() > 1e-4f) {
        const float horiz = std::sqrt(steerDir.x() * steerDir.x() + steerDir.z() * steerDir.z());
        float targetYaw = m_playerAvatar.yaw;
        if (horiz > 0.08f) {
            targetYaw = std::atan2(steerDir.x(), steerDir.z());
        }
        const float dYaw = wrapAngle(targetYaw - m_playerAvatar.yaw);
        const float k = ProcMath::clamp(simDt * turnSmooth, 0.0f, 1.0f);
        m_playerAvatar.yaw = wrapAngle(m_playerAvatar.yaw + dYaw * k);

        float targetPitch = ProcMath::clamp(
            std::atan2(steerDir.y(), std::max(horiz, 0.25f)), -maxPitch, maxPitch);
        if (wantsReverse) {
            targetPitch = ProcMath::clamp(targetPitch * 0.55f, -0.48f, 0.48f);
        }

        float targetBank = m_isAirborne
                               ? ProcMath::clamp(-dYaw * 0.65f + std::sin(m_airborneTime * 2.2f) * (isManta ? 0.10f : 0.18f),
                                                 -maxBank, maxBank)
                               : (wantsReverse
                                      ? ProcMath::clamp(-dYaw * (isSub ? 0.32f : 0.45f) - moveRight * (isSub ? 0.12f : 0.18f),
                                                        -maxBank, maxBank)
                                      : ProcMath::clamp(-dYaw * (isSub ? 0.42f : (isDiver ? 0.62f : (isManta ? 0.85f : 1.05f))),
                                                        -maxBank, maxBank));

        if (subAtSurface) {
            const QVector3D waveN = ProcMath::sampleWaterWaveNormal(m_playerPos.x(), m_playerPos.z(), m_time);
            const QVector3D subFwd(std::sin(m_playerAvatar.yaw), 0.0f, std::cos(m_playerAvatar.yaw));
            const QVector3D subRgt(std::cos(m_playerAvatar.yaw), 0.0f, -std::sin(m_playerAvatar.yaw));
            targetPitch = ProcMath::clamp(targetPitch * 0.35f - QVector3D::dotProduct(waveN, subFwd) * 0.55f, -0.26f, 0.26f);
            targetBank  = ProcMath::clamp(targetBank - QVector3D::dotProduct(waveN, subRgt) * 0.55f, -0.24f, 0.24f);
        }

        m_playerAvatar.pitch = ProcMath::mix(m_playerAvatar.pitch, targetPitch, k);
        m_playerAvatar.bank  = ProcMath::mix(m_playerAvatar.bank, targetBank, ProcMath::clamp(simDt * 4.5f, 0.0f, 1.0f));
    } else {
        // Gently level out when hovering or coasting backward so the user can orbit and inspect
        const float relax = ProcMath::clamp(simDt * (isSub ? 2.6f : 3.0f), 0.0f, 1.0f);
        float restPitch = 0.0f;
        float restBank  = 0.0f;
        if (subAtSurface) {
            const QVector3D waveN = ProcMath::sampleWaterWaveNormal(m_playerPos.x(), m_playerPos.z(), m_time);
            const QVector3D subFwd(std::sin(m_playerAvatar.yaw), 0.0f, std::cos(m_playerAvatar.yaw));
            const QVector3D subRgt(std::cos(m_playerAvatar.yaw), 0.0f, -std::sin(m_playerAvatar.yaw));
            restPitch = ProcMath::clamp(-QVector3D::dotProduct(waveN, subFwd) * 0.65f, -0.22f, 0.22f);
            restBank  = ProcMath::clamp(-QVector3D::dotProduct(waveN, subRgt) * 0.65f, -0.22f, 0.22f);
        }
        m_playerAvatar.pitch = ProcMath::mix(m_playerAvatar.pitch, restPitch, relax);
        m_playerAvatar.bank  = ProcMath::mix(m_playerAvatar.bank,  restBank,  relax);
    }

    // Smoothly interpolate 3rd-person orbit camera parameters (Rear / Front / Side / Far Rear)
    float targetOrbitYaw = 0.0f;
    float targetDistMult = 1.0f;
    float targetLiftY    = isSub ? 1.48f : (isManta ? 1.15f : (isDiver ? 0.44f : 0.45f));
    float targetSideOff  = isDiver ? 0.22f : 0.0f;

    switch (m_thirdPersonView) {
    case ThirdPersonView::Rear:
        targetOrbitYaw = 0.0f;
        targetDistMult = 1.0f;
        break;
    case ThirdPersonView::Front:
        targetOrbitYaw = PI;
        targetDistMult = isDiver ? 0.90f : 0.95f;
        targetLiftY    = isSub ? 0.55f : (isManta ? 0.35f : (isDiver ? 0.08f : 0.16f));
        targetSideOff  = 0.0f;
        break;
    case ThirdPersonView::Side:
        targetOrbitYaw = 0.5f * PI; // Camera on left side -> avatar swims left-to-right across screen
        targetDistMult = isDiver ? 1.08f : 1.05f;
        targetLiftY    = isSub ? 0.65f : (isManta ? 0.45f : (isDiver ? 0.12f : 0.20f));
        targetSideOff  = 0.0f;
        break;
    case ThirdPersonView::FarRear:
        targetOrbitYaw = 0.0f;
        targetDistMult = 2.05f;
        targetLiftY    = isSub ? 2.40f : (isManta ? 1.90f : (isDiver ? 0.78f : 0.85f));
        targetSideOff  = 0.0f;
        break;
    }

    const float viewBlend = 1.0f - std::exp(-8.5f * realDt);
    m_camOrbitYaw = wrapAngle(m_camOrbitYaw + wrapAngle(targetOrbitYaw - m_camOrbitYaw) * viewBlend);
    m_camDistMult = ProcMath::mix(m_camDistMult, targetDistMult, viewBlend);
    m_camLiftY    = ProcMath::mix(m_camLiftY,    targetLiftY,    viewBlend);
    m_camSideOff  = ProcMath::mix(m_camSideOff,  targetSideOff,  viewBlend);

    // Spring-arm camera positioned around the avatar according to active ThirdPersonView
    const QVector3D lookFwd = cameraForward();
    const QVector3D lookRgt = cameraRight();
    const bool allowCamAboveWater = m_isAirborne || (m_playerPos.y() > waveAtPlayer - (isSub ? 3.2f : 2.4f));

    const float baseDist    = defaultCameraArmDist() * m_camDistMult;
    const float desiredDist = baseDist + m_bulletTimeFactor * (isManta ? 1.8f : 1.1f);
    const float minDist     = isSub ? 2.8f : (isManta ? 2.6f : (isDiver ? 1.55f : 1.35f));
    const float camProbeR   = 0.55f;

    QVector3D anchor = m_playerPos + QVector3D(0.0f, m_camLiftY, 0.0f) + lookRgt * m_camSideOff;
    if (!allowCamAboveWater) {
        anchor.setY(std::min(anchor.y(), ProcMath::WATER_SURFACE_Y - 0.65f));
    }

    constexpr int TRACE_STEPS = 14;
    float clearDist = desiredDist;
    for (int i = 1; i <= TRACE_STEPS; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(TRACE_STEPS);
        const float d = desiredDist * t;
        const QVector3D probe = anchor - lookFwd * d;
        if (!isCameraPointClear(probe, camProbeR, allowCamAboveWater)) {
            clearDist = std::max(minDist, desiredDist * (static_cast<float>(i - 1) / static_cast<float>(TRACE_STEPS)));
            break;
        }
    }

    // Pull in rapidly on obstacles, extend smoothly when space opens up
    const float armRate = (clearDist < m_camArmDist) ? 18.0f : 6.0f;
    m_camArmDist = ProcMath::mix(m_camArmDist, clearDist, ProcMath::clamp(realDt * armRate, 0.0f, 1.0f));
    m_camPos = anchor - lookFwd * m_camArmDist;

    // Final safety clamp for camera against seafloor/cliffs (and water ceiling only when underwater)
    m_world.collision.resolveSphereCollision(
        m_camPos, nullptr, 0.45f, 0.35f,
        allowCamAboveWater ? AIRBORNE_SURFACE_MARGIN : 0.55f);

    // Update procedural diver skeleton & head look-at when diver avatar is active
    if (isDiver) {
        const float instYawRate = (simDt > 1e-4f)
        ? (wrapAngle(m_playerAvatar.yaw - prevAvatarYaw) / simDt)
        : 0.0f;
        m_diverYawRate = ProcMath::mix(m_diverYawRate, instYawRate, ProcMath::clamp(simDt * 8.0f, 0.0f, 1.0f));

        DiverAnimInput animIn;
        animIn.worldPos   = m_playerPos;
        animIn.velocity   = m_playerVel;
        animIn.wishDir    = wishDir;
        animIn.yaw        = m_playerAvatar.yaw;
        animIn.pitch      = m_playerAvatar.pitch;
        animIn.bank       = m_playerAvatar.bank;
        animIn.yawRate    = m_diverYawRate;
        animIn.sprint     = sprint && !wantsReverse;
        animIn.isAirborne = m_isAirborne;

        // Contextual Look-At: glance toward nearby whale/angler, or toward front camera / forward gaze when hovering
        const QVector3D diverFwd(std::sin(m_playerAvatar.yaw), 0.0f, std::cos(m_playerAvatar.yaw));
        const QVector3D whaleHead = faunaLocalToWorld(m_whale, QVector3D(0.0f, 0.25f, 2.5f));
        const QVector3D toWhale   = whaleHead - m_playerPos;
        const float whaleDistSq   = toWhale.lengthSquared();

        if (whaleDistSq < 68.0f * 68.0f && whaleDistSq > 4.0f
            && QVector3D::dotProduct(toWhale.normalized(), diverFwd) > 0.15f) {
            animIn.hasLookTarget   = true;
            animIn.lookTargetWorld = whaleHead;
        } else {
            float bestAnglerDistSq = 24.0f * 24.0f;
            QVector3D bestAnglerPos;
            bool foundAngler = false;
            for (const auto& ang : m_world.anglerAgents) {
                const QVector3D toAng = ang.pos - m_playerPos;
                const float dSq = toAng.lengthSquared();
                if (dSq < bestAnglerDistSq && dSq > 1.5f
                    && QVector3D::dotProduct(toAng.normalized(), diverFwd) > 0.20f) {
                    bestAnglerDistSq = dSq;
                    bestAnglerPos = ang.pos;
                    foundAngler = true;
                }
            }
            if (foundAngler) {
                animIn.hasLookTarget   = true;
                animIn.lookTargetWorld = bestAnglerPos;
            } else if (!moving && speed < 1.2f) {
                if (m_thirdPersonView == ThirdPersonView::Front || m_thirdPersonView == ThirdPersonView::Side) {
                    const QVector3D toCam = m_camPos - m_playerPos;
                    if (toCam.lengthSquared() > 1.0f
                        && QVector3D::dotProduct(toCam.normalized(), diverFwd) > 0.25f) {
                        animIn.hasLookTarget   = true;
                        animIn.lookTargetWorld = m_camPos;
                    }
                } else {
                    animIn.hasLookTarget   = true;
                    animIn.lookTargetWorld = m_playerPos + ctrlFwd * 14.0f;
                }
            }
        }

        m_diverAnimator.update(simDt, activeDiverSkeleton(), animIn);
    }

    // Update bathyscaphe world-space twin headlight beam origin & direction
    if (isSub) {
        m_headlightPos = faunaLocalToWorld(m_playerAvatar, QVector3D(0.0f, 0.11f, 1.32f));
        const QVector3D aimPoint = faunaLocalToWorld(m_playerAvatar, QVector3D(0.0f, -0.08f, 6.50f));
        QVector3D aimDir = aimPoint - m_headlightPos;
        m_headlightDir = (aimDir.lengthSquared() > 1e-5f) ? aimDir.normalized() : ctrlFwd;
    } else {
        m_headlightPos = m_playerPos;
        m_headlightDir = ctrlFwd;
    }
}

// ============================================================================
// UNDERWATER PARTICLES & 3D AIRBORNE SPRAY / WHALE BLOW SPOUT
// ============================================================================

void DeepDiveEngine::updateParticles(float dt) {
    constexpr float BOX_SPAN_XZ = 160.0f;
    constexpr float BOX_HALF_XZ = BOX_SPAN_XZ * 0.5f;
    constexpr float BOX_SPAN_Y  = 56.0f;
    constexpr float BOX_HALF_Y  = BOX_SPAN_Y * 0.5f;

    const float yCenter = std::min(m_camPos.y(), ProcMath::WATER_SURFACE_Y - BOX_HALF_Y - 1.5f);

    auto wrapAround = [](float val, float center, float span, float halfSpan) {
        float d = val - center;
        if (d > halfSpan || d < -halfSpan) {
            d = std::fmod(d + halfSpan, span);
            if (d < 0.0f) d += span;
            return center + d - halfSpan;
        }
        return val;
    };

    for (auto& p : m_world.particles) {
        const float nextX = p.pos.x() + std::sin(m_time * 1.8f + p.phase) * 0.25f * dt;
        const float nextY = p.pos.y() + p.speedY * dt;
        p.pos.setX(wrapAround(nextX, m_camPos.x(), BOX_SPAN_XZ, BOX_HALF_XZ));
        p.pos.setY(wrapAround(nextY, yCenter,      BOX_SPAN_Y,  BOX_HALF_Y));
        p.pos.setZ(wrapAround(p.pos.z(), m_camPos.z(), BOX_SPAN_XZ, BOX_HALF_XZ));
    }
}

void DeepDiveEngine::spawnSprayBurst(const QVector3D& origin, const QVector3D& inheritedVel,
                                     int count, float radialSpeed, float upSpeed,
                                     float sizeScale, float mistRatio, float gravityScale) {
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);

    for (int i = 0; i < count; ++i) {
        AirSprayParticle& sp = m_sprayPool[m_sprayCursor];
        m_sprayCursor = (m_sprayCursor + 1) % MAX_SPRAY_PARTICLES;

        const float ang   = u01(m_rng) * TWO_PI;
        const float rFrac = std::sqrt(u01(m_rng));
        const float hJitter = (u01(m_rng) - 0.35f) * 0.65f;
        const bool isMist = (u01(m_rng) < mistRatio);

        const float radOff = rFrac * (isMist ? 1.45f : 1.05f) * sizeScale;
        sp.pos = origin + QVector3D(std::cos(ang) * radOff, hJitter, std::sin(ang) * radOff);

        const float spdR = radialSpeed * (0.35f + 0.85f * u01(m_rng));
        const float spdY = upSpeed * (0.45f + 0.80f * u01(m_rng));
        sp.vel = inheritedVel + QVector3D(std::cos(ang) * spdR, spdY, std::sin(ang) * spdR);

        sp.age = 0.0f;
        sp.lifetime = isMist ? (1.15f + u01(m_rng) * 1.10f) : (0.75f + u01(m_rng) * 0.85f);
        sp.baseSize = (isMist ? (0.62f + u01(m_rng) * 0.78f) : (0.18f + u01(m_rng) * 0.26f)) * sizeScale;
        sp.drag = isMist ? 1.35f : 0.28f;
        sp.gravityScale = isMist ? (gravityScale * 0.42f) : gravityScale;
        sp.isMist = isMist;
        sp.active = true;
    }
}

void DeepDiveEngine::updateAirSpray(float simDt) {
    constexpr float GRAVITY = 18.5f;
    m_sprayGpuVerts.clear();

    for (auto& sp : m_sprayPool) {
        if (!sp.active) continue;

        sp.age += simDt;
        if (sp.age >= sp.lifetime) {
            sp.active = false;
            continue;
        }

        sp.vel *= std::exp(-sp.drag * simDt);
        sp.vel.setY(sp.vel.y() - GRAVITY * sp.gravityScale * simDt);
        sp.pos += sp.vel * simDt;

        // Retire droplets once they fall back below the ocean surface
        if (sp.age > 0.14f && sp.pos.y() < ProcMath::WATER_SURFACE_Y - 0.55f) {
            sp.active = false;
            continue;
        }

        const float t = sp.age / sp.lifetime;
        const float fadeIn  = ProcMath::smoothstep(0.0f, 0.10f, t);
        const float fadeOut = 1.0f - ProcMath::smoothstep(0.45f, 1.0f, t);
        const float alpha   = ProcMath::clamp(fadeIn * fadeOut, 0.0f, 1.0f);
        if (alpha <= 0.01f) continue;

        SprayGpuVertex gv;
        gv.pos = sp.pos;
        if (sp.isMist) {
            const float curSize = sp.baseSize * (0.75f + 1.35f * t);
            const QVector3D tint(0.92f, 0.98f, 1.00f);
            const QVector3D premul = tint * (alpha * 0.78f);
            gv.colorSize = QVector4D(premul.x(), premul.y(), premul.z(), curSize);
        } else {
            const float curSize = sp.baseSize * (1.0f - 0.35f * t);
            const QVector3D tint(0.96f, 0.99f, 1.00f);
            const QVector3D premul = tint * alpha;
            gv.colorSize = QVector4D(premul.x(), premul.y(), premul.z(), -curSize);
        }
        m_sprayGpuVerts.push_back(gv);
    }
}

// ============================================================================
// MAIN SIMULATION STEP (REAL TIME vs BULLET-TIME)
// ============================================================================

EngineStepEvents DeepDiveEngine::update(float realDt, const EngineInput& input) {
    EngineStepEvents events;

    // 1. Camera look and cooldowns always run at full real-time responsiveness
    m_yaw += input.yawDelta;
    m_pitch = ProcMath::clamp(m_pitch + input.pitchDelta, -1.48f, 1.48f);

    if (m_breachCooldown > 0.0f) {
        m_breachCooldown = std::max(0.0f, m_breachCooldown - realDt);
    }

    // 2. Bullet-time time-dilation controller (disabled for bathyscaphe and scuba divers)
    const bool isSub       = (m_cameraMode == CameraMode::ThirdPersonBathyscaphe);
    const bool isDiver     = isDiverCameraMode();
    const bool buoyantOnly = (isSub || isDiver);
    const float preWaveY   = ProcMath::sampleWaterWaveHeight(m_playerPos.x(), m_playerPos.z(), m_time);
    const float preAlt     = m_playerPos.y() - preWaveY;

    float targetTimeScale = 1.0f;
    if (m_isAirborne && !buoyantOnly) {
        m_bulletTimeRealElapsed += realDt;
        const bool inUpperArc = (preAlt > 0.75f) && (m_playerVel.y() > -6.0f || (input.sprint && preAlt > 2.2f));
        if (inUpperArc && m_bulletTimeRealElapsed < 4.5f) {
            targetTimeScale = BULLET_TIME_MIN_SCALE;
        }
    } else {
        m_bulletTimeRealElapsed = 0.0f;
    }

    const float timeScaleRate = (targetTimeScale < m_timeScale) ? 9.0f : 5.5f;
    m_timeScale = ProcMath::mix(m_timeScale, targetTimeScale, ProcMath::clamp(realDt * timeScaleRate, 0.0f, 1.0f));
    m_bulletTimeFactor = ProcMath::clamp((1.0f - m_timeScale) / (1.0f - BULLET_TIME_MIN_SCALE), 0.0f, 1.0f);

    const float simDt = realDt * m_timeScale;
    m_time += simDt;

    // 3. Update whale first so its multi-sphere hull is fresh for player & fauna avoidance
    updateWhaleNavigation(simDt, events.whaleCalled);
    refreshWhaleColliders();

    // 4. Integrate player body movement relative to control heading (independent of 3rd-person orbit view)
    const QVector3D fwd = controlForward();
    const QVector3D rgt = controlRight();
    QVector3D wishDir = fwd * input.moveForward
                        + rgt * input.moveRight
                        + QVector3D(0.0f, input.moveUp, 0.0f);

    const float wishLenSq = wishDir.lengthSquared();
    const bool isMoving = (wishLenSq > 1e-4f);
    if (wishLenSq > 1.0f) {
        wishDir /= std::sqrt(wishLenSq);
    }

    const float preCollisionSpeed = m_playerVel.length();
    bool hitEnv = false;

    if (!m_isAirborne) {
        const bool reversing = (isDiver || isSub) && (input.moveForward < -0.05f);
        float accel = 18.0f;
        float drag  = 3.0f;
        if (m_cameraMode == CameraMode::ThirdPersonFish) {
            accel = input.sprint ? 48.0f : 19.0f;
            drag  = 3.4f;
        } else if (m_cameraMode == CameraMode::ThirdPersonManta) {
            accel = input.sprint ? 54.0f : 21.0f;
            drag  = 2.35f;
        } else if (isSub) {
            accel = reversing ? 12.0f : (input.sprint ? 38.0f : 16.0f);
            drag  = reversing ? 2.40f : 2.05f;
        } else if (isDiver) {
            accel = reversing ? 11.5f : (input.sprint ? 34.0f : 14.5f);
            drag  = reversing ? 3.15f : 2.85f;
        } else {
            accel = input.sprint ? 58.0f : 18.0f;
            drag  = 3.0f;
        }

        m_playerVel += wishDir * (accel * simDt);
        m_playerVel *= std::exp(-drag * simDt);
        m_playerPos += m_playerVel * simDt;

        const float waveY = ProcMath::sampleWaterWaveHeight(m_playerPos.x(), m_playerPos.z(), m_time);

        if (buoyantOnly) {
            // Buoyant surface riding for bathyscaphe & surfacing scuba divers
            const float maxFloatY = waveY - (isSub ? 0.14f : 0.36f);
            if (m_playerPos.y() > maxFloatY - 0.65f) {
                if (m_playerPos.y() > maxFloatY) {
                    const float over = m_playerPos.y() - maxFloatY;
                    m_playerPos.setY(maxFloatY);
                    if (m_playerVel.y() > 0.0f) {
                        m_playerVel.setY(m_playerVel.y() * std::exp(-8.0f * simDt) - over * 3.0f);
                    }
                }
                const float horizSpd = std::sqrt(m_playerVel.x() * m_playerVel.x() + m_playerVel.z() * m_playerVel.z());
                if (horizSpd > (isSub ? 2.8f : 3.2f)) {
                    m_surfaceWakeTimer -= simDt;
                    if (m_surfaceWakeTimer <= 0.0f) {
                        m_surfaceWakeTimer = isSub ? 0.075f : 0.10f;
                        const QVector3D wakeOrigin = isSub
                                                         ? faunaLocalToWorld(m_playerAvatar, QVector3D(0.0f, 0.25f, 1.15f))
                                                         : m_playerPos;
                        spawnSprayBurst(QVector3D(wakeOrigin.x(), waveY + 0.10f, wakeOrigin.z()),
                                        m_playerVel * 0.22f, isSub ? 5 : 3,
                                        isSub ? 2.6f : 1.7f, isSub ? 2.2f : 1.5f,
                                        isSub ? 0.72f : 0.48f, 0.62f, 0.85f);
                    }
                }
            } else {
                m_playerPos.setY(m_playerPos.y() + std::sin(m_time * 1.1f) * 0.004f);
            }

            hitEnv = m_world.collision.resolveSphereCollision(
                m_playerPos, &m_playerVel,
                playerCollisionRadius(), playerFloorMargin(), playerSurfaceMargin());
        } else {
            m_playerPos.setY(m_playerPos.y() + std::sin(m_time * 1.4f) * 0.006f);

            const bool approachingFastUp = input.sprint
                                           && (m_breachCooldown <= 0.0f)
                                           && (m_playerPos.y() > waveY - 7.5f)
                                           && (m_playerVel.y() > 3.2f || (wishDir.y() > 0.22f && m_playerVel.length() > 8.0f));

            const float activeSurfaceMargin = approachingFastUp ? AIRBORNE_SURFACE_MARGIN : playerSurfaceMargin();
            hitEnv = m_world.collision.resolveSphereCollision(
                m_playerPos, &m_playerVel,
                playerCollisionRadius(), playerFloorMargin(), activeSurfaceMargin);

            if (approachingFastUp && m_playerPos.y() >= waveY - 0.15f) {
                m_isAirborne = true;
                m_airborneTime = 0.0f;
                m_airTrailTimer = 0.0f;
                m_bulletTimeRealElapsed = 0.0f;

                float minLaunchVy = 15.2f;
                float maxLaunchVy = 21.5f;
                float vyBoost     = 1.32f;
                if (m_cameraMode == CameraMode::ThirdPersonFish) {
                    minLaunchVy = 15.8f;
                    maxLaunchVy = 22.5f;
                    vyBoost     = 1.38f;
                } else if (m_cameraMode == CameraMode::ThirdPersonManta) {
                    minLaunchVy = 14.6f;
                    maxLaunchVy = 20.5f;
                    vyBoost     = 1.28f;
                }

                const float launchVy = ProcMath::clamp(std::max(m_playerVel.y() * vyBoost, minLaunchVy),
                                                       minLaunchVy, maxLaunchVy);
                m_playerVel.setY(launchVy);

                QVector3D horizVel(m_playerVel.x(), 0.0f, m_playerVel.z());
                const float hSpd = horizVel.length();
                if (hSpd < 7.5f) {
                    QVector3D fwdXZ(fwd.x(), 0.0f, fwd.z());
                    if (fwdXZ.lengthSquared() > 1e-4f) {
                        fwdXZ.normalize();
                        m_playerVel.setX(fwdXZ.x() * 7.5f);
                        m_playerVel.setZ(fwdXZ.z() * 7.5f);
                    }
                }

                m_playerPos.setY(std::max(m_playerPos.y(), waveY + 0.35f));

                events.breachedSurface = true;
                events.splashIntensity = ProcMath::clamp(m_playerVel.length() / 24.0f, 0.55f, 1.0f);
                m_splashScreenAmount = std::max(m_splashScreenAmount, 0.88f);
                m_lensWetness = 1.0f;

                const float sprayScale = (m_cameraMode == CameraMode::ThirdPersonManta)
                                             ? 1.35f
                                             : (m_cameraMode == CameraMode::ThirdPersonFish ? 0.85f : 1.05f);
                const QVector3D breachOrigin(m_playerPos.x(), waveY + 0.25f, m_playerPos.z());
                spawnSprayBurst(breachOrigin, m_playerVel * 0.42f, 92, 5.4f * sprayScale, 10.5f, sprayScale, 0.44f);
            }
        }
    } else {
        // Airborne ballistic arc with gentle horizontal air-steer
        constexpr float GRAVITY = 19.5f;
        m_airborneTime += simDt;

        const QVector3D airSteer(wishDir.x(), 0.0f, wishDir.z());
        m_playerVel += airSteer * (2.6f * simDt);
        m_playerVel *= std::exp(-0.18f * simDt);
        m_playerVel.setY(m_playerVel.y() - GRAVITY * simDt);
        m_playerPos += m_playerVel * simDt;

        if (m_airborneTime < 1.35f) {
            m_airTrailTimer -= simDt;
            if (m_airTrailTimer <= 0.0f) {
                m_airTrailTimer = 0.045f;
                const float trailScale = (m_cameraMode == CameraMode::ThirdPersonManta) ? 1.15f : 0.72f;
                spawnSprayBurst(m_playerPos, m_playerVel * 0.55f, 4, 2.2f * trailScale, 1.2f, trailScale * 0.75f, 0.25f);
            }
        }

        hitEnv = m_world.collision.resolveSphereCollision(
            m_playerPos, &m_playerVel,
            playerCollisionRadius(), playerFloorMargin(), AIRBORNE_SURFACE_MARGIN);

        if (hitEnv && m_airborneTime > 0.35f) {
            const float gradStep = 2.0f;
            const auto& col = m_world.collision;
            const float hPx = col.sampleHeight(m_playerPos.x() + gradStep, m_playerPos.z());
            const float hNx = col.sampleHeight(m_playerPos.x() - gradStep, m_playerPos.z());
            const float hPz = col.sampleHeight(m_playerPos.x(), m_playerPos.z() + gradStep);
            const float hNz = col.sampleHeight(m_playerPos.x(), m_playerPos.z() - gradStep);
            QVector3D downhill(hNx - hPx, 0.0f, hNz - hPz);
            if (downhill.lengthSquared() < 0.05f) {
                downhill = QVector3D(-m_playerPos.x(), 0.0f, -m_playerPos.z());
            }
            if (downhill.lengthSquared() > 1e-4f) {
                downhill.normalize();
                m_playerVel += downhill * (14.0f * simDt);
            }
        }

        const float waveY = ProcMath::sampleWaterWaveHeight(m_playerPos.x(), m_playerPos.z(), m_time);
        if (m_airborneTime > 0.12f && m_playerPos.y() <= waveY) {
            const float impactVy = std::abs(m_playerVel.y());
            m_isAirborne = false;
            m_breachCooldown = 0.65f;
            m_bulletTimeRealElapsed = 0.0f;

            m_playerVel.setX(m_playerVel.x() * 0.78f);
            m_playerVel.setY(std::min(m_playerVel.y() * 0.56f, -3.5f));
            m_playerVel.setZ(m_playerVel.z() * 0.78f);

            events.splashedDown = true;
            events.splashIntensity = ProcMath::clamp(impactVy / 18.0f, 0.40f, 1.0f);
            m_splashScreenAmount = std::max(m_splashScreenAmount,
                                            ProcMath::clamp(0.65f + events.splashIntensity * 0.35f, 0.0f, 1.0f));

            const float crownScale = ((m_cameraMode == CameraMode::ThirdPersonManta) ? 1.40f : 1.0f)
                                     * (0.75f + 0.45f * events.splashIntensity);
            const QVector3D impactPos(m_playerPos.x(), waveY + 0.20f, m_playerPos.z());
            spawnSprayBurst(impactPos, QVector3D(m_playerVel.x() * 0.18f, 0.0f, m_playerVel.z() * 0.18f),
                            76, 7.2f * crownScale, 9.2f * crownScale, crownScale, 0.50f);
        }
    }

    m_playerColliding = hitEnv;

    // 5. Step underwater fauna, soaring seagulls & shoreline crabs, then resolve mutual collisions
    updateFaunaAgents(simDt);
    updateAnglerAgents(simDt);
    updateSeagullAgents(simDt);
    updateCrabAgents(simDt);

    float maxImpactSpeed = hitEnv ? preCollisionSpeed : 0.0f;
    resolveFaunaAndPlayerCollisions(maxImpactSpeed);

    if (m_playerColliding && !m_wasPlayerColliding) {
        events.playerCollisionImpact = true;
        events.collisionImpactSpeed = maxImpactSpeed;
    }
    m_wasPlayerColliding = m_playerColliding;

    // 6. Sync third-person avatar orientation, diver skeleton, bathyscaphe headlights & camera position
    updatePlayerAvatarAndCamera(realDt, simDt, wishDir, input.moveForward, input.moveRight, isMoving, input.sprint);

    // 7. Track camera's own crossing of the ocean surface
    m_camWaterHeight = ProcMath::sampleWaterWaveHeight(m_camPos.x(), m_camPos.z(), m_time);
    const bool camAboveNow = (m_camPos.y() > m_camWaterHeight);
    if (camAboveNow != m_camAboveWater) {
        events.cameraCrossedSurface = true;
        events.cameraEnteredAir = camAboveNow;
        events.splashIntensity = std::max(events.splashIntensity,
                                          ProcMath::clamp(m_playerVel.length() / 20.0f, 0.45f, 1.0f));
        m_splashScreenAmount = std::max(m_splashScreenAmount, camAboveNow ? 0.94f : 0.88f);
        if (camAboveNow) {
            m_lensWetness = 1.0f;
        }
    }
    m_camAboveWater = camAboveNow;

    // 8. Decay screen-space splash foam, lens droplets, and smooth dynamic FOV offset in real time
    m_splashScreenAmount = std::max(0.0f, m_splashScreenAmount - realDt * 1.45f);
    if (m_camAboveWater) {
        m_lensWetness = std::max(0.0f, m_lensWetness - realDt * 0.22f);
    } else {
        m_lensWetness = std::max(0.0f, m_lensWetness - realDt * 3.50f);
    }

    float targetFovOffset = 0.0f;
    if (m_isAirborne) {
        targetFovOffset = 2.5f - m_bulletTimeFactor * 5.5f;
    } else if (input.sprint && isMoving && !(input.moveForward < -0.05f && (isDiver || isSub))) {
        targetFovOffset = isSub ? 2.6f : (isDiver ? 3.2f : 4.5f);
    }
    m_dynamicFovOffset = ProcMath::mix(m_dynamicFovOffset, targetFovOffset, ProcMath::clamp(realDt * 5.0f, 0.0f, 1.0f));

    refreshLureLights();
    updateParticles(simDt);
    updateAirSpray(simDt);

    return events;
}
