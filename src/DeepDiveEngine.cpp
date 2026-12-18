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

inline QVector3D safeNormalized(const QVector3D& v, const QVector3D& fallback) {
    const float lenSq = v.lengthSquared();
    return (lenSq > 1e-6f) ? (v / std::sqrt(lenSq)) : fallback;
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

inline bool obbIntersectsSphere(const QVector3D& p, float radius, const OBBCollider& obb) {
    const float broadR = obb.boundingRadius + radius;
    const QVector3D d = p - obb.center;
    if (d.lengthSquared() >= broadR * broadR) return false;

    const float dx = QVector3D::dotProduct(d, obb.axisX);
    const float dy = QVector3D::dotProduct(d, obb.axisY);
    const float dz = QVector3D::dotProduct(d, obb.axisZ);
    const float cx = ProcMath::clamp(dx, -obb.halfExtents.x(), obb.halfExtents.x());
    const float cy = ProcMath::clamp(dy, -obb.halfExtents.y(), obb.halfExtents.y());
    const float cz = ProcMath::clamp(dz, -obb.halfExtents.z(), obb.halfExtents.z());
    const float ex = dx - cx;
    const float ey = dy - cy;
    const float ez = dz - cz;
    return (ex * ex + ey * ey + ez * ez) < (radius * radius);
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

    m_sprayGpuVerts.reserve(MAX_SPRAY_PARTICLES);
    m_diverBubbleParticles.reserve(MAX_DIVER_BUBBLES);

    for (int i = 0; i < MAX_PLAYERS; ++i) {
        m_players[i].diverAnimator.reset(m_diverSkeletonMale);
        configurePlayerAvatar(i, true);
    }
    m_players[1].pos = m_players[0].pos + QVector3D(4.2f, 0.0f, 0.0f);
    m_players[1].camPos = m_players[1].pos;
    m_players[1].avatar.pos = m_players[1].pos;
}

void DeepDiveEngine::setWorld(WorldData&& world, uint32_t seed) {
    m_seed = seed;
    m_world = std::move(world);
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

    m_timeScale = 1.0f;
    m_bulletTimeFactor = 0.0f;

    for (auto& sp : m_sprayPool) sp.active = false;
    m_sprayCursor = 0;
    m_sprayGpuVerts.clear();

    for (auto& db : m_diverBubbles) db.active = false;
    m_diverBubbleCursor = 0;
    m_diverBubbleParticles.clear();

    for (int i = 0; i < MAX_PLAYERS; ++i) {
        auto& p = m_players[i];
        p.colliding = false;
        p.wasColliding = false;
        p.isAirborne = false;
        p.camAboveWater = false;
        p.camWaterHeight = ProcMath::WATER_SURFACE_Y;
        p.airborneTime = 0.0f;
        p.airTrailTimer = 0.0f;
        p.breachCooldown = 0.0f;
        p.surfaceWakeTimer = 0.0f;
        p.bulletTimeRealElapsed = 0.0f;
        p.splashScreenAmount = 0.0f;
        p.lensWetness = 0.0f;
        p.dynamicFovOffset = 0.0f;
        p.diverYawRate = 0.0f;
        p.diverBubbleAccum = 0.0f;
        p.wasDiverExhaling = false;

        p.thirdPersonView = ThirdPersonView::Rear;
        p.camOrbitYaw = 0.0f;
        p.camDistMult = 1.0f;
        p.camLiftY    = 0.44f;
        p.camSideOff  = 0.0f;
        p.vel         = QVector3D(0.0f, 0.0f, 0.0f);
    }

    // Position and validate Player 1 first
    configurePlayerAvatar(0, true);
    m_players[0].diverAnimator.reset(activeDiverSkeleton(0));
    resolvePlayerEnvironmentCollision(0, playerSurfaceMargin(0));
    m_players[0].avatar.pos = m_players[0].pos;

    spawnWhalePass(true, 0);
    refreshWhaleColliders();

    m_players[0].camArmDist = defaultCameraArmDist(0);
    updatePlayerAvatarAndCamera(0, 0.016f, 0.016f, QVector3D(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, false, false);

    // Place Player 2 safely beside Player 1
    placePlayerNearPartner(1, 0);

    refreshLureLights();
}

// ============================================================================
// LOCAL MULTIPLAYER LIFECYCLE
// ============================================================================

void DeepDiveEngine::setMultiplayerEnabled(bool enabled) {
    const int nextCount = enabled ? MAX_PLAYERS : 1;
    if (nextCount == m_playerCount) return;

    m_playerCount = nextCount;
    if (m_playerCount > 1) {
        placePlayerNearPartner(1, 0);
        refreshLureLights();
    }
}

void DeepDiveEngine::reunitePlayers() {
    if (m_playerCount < 2) return;
    placePlayerNearPartner(1, 0);
}

void DeepDiveEngine::placePlayerNearPartner(int targetIdx, int anchorIdx) {
    const int tIdx = clampPlayerIndex(targetIdx);
    const int aIdx = clampPlayerIndex(anchorIdx);
    auto& target = m_players[tIdx];
    const auto& anchor = m_players[aIdx];

    const QVector3D anchorFwd = controlForward(aIdx);
    const QVector3D anchorRgt = controlRight(aIdx);
    const float surfY = ProcMath::sampleWaterWaveHeight(anchor.pos.x(), anchor.pos.z(), m_time);
    const float safeAnchorY = std::min(anchor.pos.y(), surfY - playerSurfaceMargin(tIdx) - 0.6f);
    const QVector3D basePos(anchor.pos.x(), safeAnchorY, anchor.pos.z());

    const float probeR = std::max(playerCollisionRadius(tIdx) + 0.35f, 1.35f);
    const std::array<QVector3D, 8> offsets = {{
        anchorRgt * 4.5f,
        anchorRgt * -4.5f,
        anchorRgt * 3.6f - anchorFwd * 3.0f,
        anchorRgt * -3.6f - anchorFwd * 3.0f,
        anchorRgt * 6.5f + QVector3D(0.0f, 1.2f, 0.0f),
        anchorRgt * -6.5f + QVector3D(0.0f, 1.2f, 0.0f),
        -anchorFwd * 5.0f,
        QVector3D(0.0f, -3.5f, 0.0f)
    }};

    QVector3D chosenPos = basePos + anchorRgt * 4.2f;
    for (const QVector3D& off : offsets) {
        const QVector3D cand = basePos + off;
        if (isCameraPointClear(cand, probeR, false)) {
            chosenPos = cand;
            break;
        }
    }

    target.pos = chosenPos;
    target.vel = QVector3D(0.0f, 0.0f, 0.0f);
    target.yaw = anchor.yaw;
    target.pitch = anchor.pitch;
    target.colliding = false;
    target.wasColliding = false;
    target.isAirborne = false;
    target.airborneTime = 0.0f;
    target.airTrailTimer = 0.0f;
    target.breachCooldown = 0.25f;
    target.surfaceWakeTimer = 0.0f;
    target.bulletTimeRealElapsed = 0.0f;
    target.splashScreenAmount = 0.0f;
    target.lensWetness = 0.0f;
    target.dynamicFovOffset = 0.0f;
    target.diverYawRate = 0.0f;
    target.diverBubbleAccum = 0.0f;
    target.wasDiverExhaling = false;

    configurePlayerAvatar(tIdx, true);
    if (isDiverCameraMode(tIdx)) {
        target.diverAnimator.reset(activeDiverSkeleton(tIdx));
    }

    resolvePlayerEnvironmentCollision(tIdx, playerSurfaceMargin(tIdx));
    target.avatar.pos = target.pos;
    target.camArmDist = defaultCameraArmDist(tIdx) * target.camDistMult;
    updatePlayerAvatarAndCamera(tIdx, 0.016f, 0.016f, QVector3D(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, false, false);

    target.camWaterHeight = ProcMath::sampleWaterWaveHeight(target.camPos.x(), target.camPos.z(), m_time);
    target.camAboveWater  = (target.camPos.y() > target.camWaterHeight);
}

QVector3D DeepDiveEngine::playerAuraColor(int playerIdx) const {
    if (clampPlayerIndex(playerIdx) == 0) {
        // Player 1: shimmering electric ocean blue (visible only to Player 2)
        return QVector3D(0.16f, 0.62f, 1.00f);
    }
    // Player 2: shimmering bioluminescent emerald green (visible only to Player 1)
    return QVector3D(0.16f, 0.96f, 0.46f);
}

// ============================================================================
// CONTROLS, CAMERA MODE & STATE QUERIES
// ============================================================================

void DeepDiveEngine::cycleBiome() {
    m_paletteIndex = (m_paletteIndex + 1) % 4;
}

void DeepDiveEngine::toggleHeadlight(int playerIdx) {
    auto& p = playerState(playerIdx);
    p.headlightEnabled = !p.headlightEnabled;
}

QVector3D DeepDiveEngine::headlightColor(int playerIdx) const {
    if (!isHeadlightActive(playerIdx)) {
        return QVector3D(0.0f, 0.0f, 0.0f);
    }
    return QVector3D(1.38f, 1.26f, 0.98f);
}

const DiverSkeleton& DeepDiveEngine::activeDiverSkeleton(int playerIdx) const {
    return (playerState(playerIdx).cameraMode == CameraMode::ThirdPersonDiverFemale)
    ? m_diverSkeletonFemale
    : m_diverSkeletonMale;
}

void DeepDiveEngine::cycleCameraMode(int playerIdx) {
    const int idx = clampPlayerIndex(playerIdx);
    auto& p = m_players[idx];

    const int next = (static_cast<int>(p.cameraMode) + 1) % 6;
    p.cameraMode = static_cast<CameraMode>(next);

    // Bathyscaphe and scuba divers stay buoyant on the waves rather than flying in bullet-time
    if ((p.cameraMode == CameraMode::ThirdPersonBathyscaphe || isDiverCameraMode(idx)) && p.isAirborne) {
        const float waveY = ProcMath::sampleWaterWaveHeight(p.pos.x(), p.pos.z(), m_time);
        p.isAirborne = false;
        p.bulletTimeRealElapsed = 0.0f;
        p.pos.setY(std::min(p.pos.y(), waveY - 0.25f));
        p.vel.setY(std::min(p.vel.y(), 0.0f));
    }

    configurePlayerAvatar(idx, true);
    if (isDiverCameraMode(idx)) {
        p.diverYawRate = 0.0f;
        p.diverBubbleAccum = 0.0f;
        p.wasDiverExhaling = false;
        p.diverAnimator.reset(activeDiverSkeleton(idx));
    }

    // Ensure the resized multi-sphere player hull is clear of rocks and cliffs
    resolvePlayerEnvironmentCollision(idx, p.isAirborne ? AIRBORNE_SURFACE_MARGIN : playerSurfaceMargin(idx));
    p.avatar.pos = p.pos;

    std::array<float, MAX_PLAYERS> unusedImpacts{};
    resolveFaunaAndPlayerCollisions(unusedImpacts);

    p.camArmDist = defaultCameraArmDist(idx) * p.camDistMult;
    updatePlayerAvatarAndCamera(idx, 0.016f, 0.016f, QVector3D(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, false, false);
}

void DeepDiveEngine::cycleThirdPersonView(int playerIdx) {
    auto& p = playerState(playerIdx);
    const int next = (static_cast<int>(p.thirdPersonView) + 1) % 4;
    p.thirdPersonView = static_cast<ThirdPersonView>(next);
}

void DeepDiveEngine::summonWhaleNearPlayer(int playerIdx) {
    spawnWhalePass(true, clampPlayerIndex(playerIdx));
    refreshWhaleColliders();
}

const char* DeepDiveEngine::cameraModeName(int playerIdx) const {
    return CAMERA_MODE_NAMES[static_cast<int>(playerState(playerIdx).cameraMode)];
}

const char* DeepDiveEngine::thirdPersonViewName(int playerIdx) const {
    return THIRD_PERSON_VIEW_NAMES[static_cast<int>(playerState(playerIdx).thirdPersonView)];
}

QVector3D DeepDiveEngine::controlForward(int playerIdx) const {
    const auto& p = playerState(playerIdx);
    return QVector3D(
               std::sin(p.yaw) * std::cos(p.pitch),
               std::sin(p.pitch),
               -std::cos(p.yaw) * std::cos(p.pitch)
               ).normalized();
}

QVector3D DeepDiveEngine::controlRight(int playerIdx) const {
    const auto& p = playerState(playerIdx);
    return QVector3D(std::cos(p.yaw), 0.0f, std::sin(p.yaw)).normalized();
}

QVector3D DeepDiveEngine::cameraForward(int playerIdx) const {
    const auto& p = playerState(playerIdx);
    const float viewYaw = (p.cameraMode == CameraMode::FirstPerson) ? p.yaw : (p.yaw + p.camOrbitYaw);
    return QVector3D(
               std::sin(viewYaw) * std::cos(p.pitch),
               std::sin(p.pitch),
               -std::cos(viewYaw) * std::cos(p.pitch)
               ).normalized();
}

QVector3D DeepDiveEngine::cameraRight(int playerIdx) const {
    const auto& p = playerState(playerIdx);
    const float viewYaw = (p.cameraMode == CameraMode::FirstPerson) ? p.yaw : (p.yaw + p.camOrbitYaw);
    return QVector3D(std::cos(viewYaw), 0.0f, std::sin(viewYaw)).normalized();
}

float DeepDiveEngine::diveDepth(int playerIdx) const {
    return std::max(0.0f, ProcMath::WATER_SURFACE_Y - playerState(playerIdx).pos.y());
}

float DeepDiveEngine::surfaceAltitude(int playerIdx) const {
    const auto& p = playerState(playerIdx);
    const float waveY = ProcMath::sampleWaterWaveHeight(p.pos.x(), p.pos.z(), m_time);
    return p.pos.y() - waveY;
}

float DeepDiveEngine::radialDistance(int playerIdx) const {
    const auto& p = playerState(playerIdx);
    return std::sqrt(p.pos.x() * p.pos.x() + p.pos.z() * p.pos.z());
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

void DeepDiveEngine::enterPhotoMode() {
    if (m_photoModeActive) return;
    auto& p = m_players[0];
    m_photoModeActive  = true;
    m_savedPhotoCamPos = p.camPos;
    m_savedPhotoYaw    = p.yaw;
    m_savedPhotoPitch  = p.pitch;
}

void DeepDiveEngine::exitPhotoMode() {
    if (!m_photoModeActive) return;
    auto& p = m_players[0];
    m_photoModeActive = false;
    p.camPos          = m_savedPhotoCamPos;
    p.yaw             = m_savedPhotoYaw;
    p.pitch           = m_savedPhotoPitch;
}

void DeepDiveEngine::updatePhotoCamera(float dt, const EngineInput& input) {
    if (!m_photoModeActive) return;
    auto& p = m_players[0];

    p.yaw   += input.yawDelta;
    p.pitch  = std::clamp(p.pitch + input.pitchDelta, -1.52f, 1.52f);

    const float cp = std::cos(p.pitch);
    const QVector3D forward(std::sin(p.yaw) * cp, std::sin(p.pitch), -std::cos(p.yaw) * cp);
    const QVector3D right = QVector3D::crossProduct(forward, QVector3D(0.0f, 1.0f, 0.0f)).normalized();
    const QVector3D up(0.0f, 1.0f, 0.0f);

    const float speed = input.sprint ? 26.0f : 11.0f;
    QVector3D move = forward * input.moveForward + right * input.moveRight + up * input.moveUp;
    if (move.lengthSquared() > 1.0f) {
        move.normalize();
    }
    p.camPos += move * (speed * dt);
    p.camWaterHeight = ProcMath::sampleWaterWaveHeight(p.camPos.x(), p.camPos.z(), m_time);
    p.camAboveWater  = (p.camPos.y() > p.camWaterHeight);
}

// ============================================================================
// THIRD-PERSON AVATAR, MULTI-SPHERE HULL COLLISIONS & SPRING-ARM CAMERA
// ============================================================================

void DeepDiveEngine::configurePlayerAvatar(int playerIdx, bool resetOrientation) {
    const int idx = clampPlayerIndex(playerIdx);
    auto& p = m_players[idx];

    if (p.cameraMode == CameraMode::ThirdPersonFish) {
        p.avatar.type           = FAUNA_TYPE_FISH;
        p.avatar.scale          = 0.85f;
        p.avatar.boundingRadius = 0.72f;
        p.avatar.cruiseSpeed    = 6.5f;
        p.avatar.tint           = (idx == 0)
                            ? QVector3D(1.18f, 0.94f, 0.54f)
                            : QVector3D(0.68f, 1.18f, 0.86f);
    } else if (p.cameraMode == CameraMode::ThirdPersonManta) {
        p.avatar.type           = FAUNA_TYPE_MANTA;
        p.avatar.scale          = 1.35f;
        p.avatar.boundingRadius = 2.05f;
        p.avatar.cruiseSpeed    = 8.0f;
        p.avatar.tint           = (idx == 0)
                            ? QVector3D(0.96f, 1.06f, 1.16f)
                            : QVector3D(0.86f, 1.14f, 0.96f);
    } else if (p.cameraMode == CameraMode::ThirdPersonBathyscaphe) {
        p.avatar.type           = FAUNA_TYPE_BATHYSCAPHE;
        p.avatar.scale          = 1.18f;
        p.avatar.boundingRadius = 1.95f;
        p.avatar.cruiseSpeed    = 7.5f;
        p.avatar.tint           = QVector3D(1.0f, 1.0f, 1.0f);
    } else if (isDiverCameraMode(idx)) {
        p.avatar.type           = -1.0f; // Rendered via dedicated skeletal diver pipeline
        p.avatar.scale          = 1.0f;
        p.avatar.boundingRadius = (p.cameraMode == CameraMode::ThirdPersonDiverMale) ? 0.95f : 0.88f;
        p.avatar.cruiseSpeed    = 5.2f;
        p.avatar.tint           = QVector3D(1.0f, 1.0f, 1.0f);
    }

    p.avatar.pos = p.pos;
    p.avatar.vel = p.vel;

    if (resetOrientation) {
        const QVector3D fwd = controlForward(idx);
        const float horiz = std::sqrt(fwd.x() * fwd.x() + fwd.z() * fwd.z());
        const float pitchLim = (p.cameraMode == CameraMode::ThirdPersonBathyscaphe)
                                   ? 0.42f
                                   : (isDiverCameraMode(idx) ? 0.75f : 0.55f);
        p.avatar.yaw   = std::atan2(fwd.x(), fwd.z());
        p.avatar.pitch = ProcMath::clamp(std::atan2(fwd.y(), std::max(horiz, 0.1f)), -pitchLim, pitchLim);
        p.avatar.bank  = 0.0f;
    }
}

float DeepDiveEngine::playerCollisionRadius(int playerIdx) const {
    const CameraMode mode = playerState(playerIdx).cameraMode;
    if (mode == CameraMode::ThirdPersonFish)        return 0.72f;
    if (mode == CameraMode::ThirdPersonManta)       return 1.95f;
    if (mode == CameraMode::ThirdPersonBathyscaphe) return 1.60f;
    if (mode == CameraMode::ThirdPersonDiverMale)   return 0.95f;
    if (mode == CameraMode::ThirdPersonDiverFemale) return 0.88f;
    return 1.45f;
}

float DeepDiveEngine::playerFloorMargin(int playerIdx) const {
    const CameraMode mode = playerState(playerIdx).cameraMode;
    if (mode == CameraMode::ThirdPersonFish)        return 0.40f;
    if (mode == CameraMode::ThirdPersonManta)       return 0.90f;
    if (mode == CameraMode::ThirdPersonBathyscaphe) return 0.15f;
    if (isDiverCameraMode(playerIdx))               return 0.52f;
    return 0.45f;
}

float DeepDiveEngine::playerSurfaceMargin(int playerIdx) const {
    const CameraMode mode = playerState(playerIdx).cameraMode;
    if (mode == CameraMode::ThirdPersonFish)        return 0.85f;
    if (mode == CameraMode::ThirdPersonManta)       return 1.40f;
    if (mode == CameraMode::ThirdPersonBathyscaphe) return 0.18f;
    if (isDiverCameraMode(playerIdx))               return 0.35f;
    return 1.60f;
}

float DeepDiveEngine::defaultCameraArmDist(int playerIdx) const {
    const CameraMode mode = playerState(playerIdx).cameraMode;
    if (mode == CameraMode::ThirdPersonFish)        return 4.2f;
    if (mode == CameraMode::ThirdPersonManta)       return 9.2f;
    if (mode == CameraMode::ThirdPersonBathyscaphe) return 8.4f;
    if (mode == CameraMode::ThirdPersonDiverMale)   return 3.85f;
    if (mode == CameraMode::ThirdPersonDiverFemale) return 3.55f;
    return 0.0f;
}

bool DeepDiveEngine::resolvePlayerEnvironmentCollision(int playerIdx, float surfaceMargin) {
    const int idx = clampPlayerIndex(playerIdx);
    auto& p = m_players[idx];

    const bool isSub   = (p.cameraMode == CameraMode::ThirdPersonBathyscaphe);
    const bool isManta = (p.cameraMode == CameraMode::ThirdPersonManta);
    const bool isDiver = isDiverCameraMode(idx);

    if (!isDiver && !isSub && !isManta) {
        return m_world.collision.resolveSphereCollision(
            p.pos, &p.vel,
            playerCollisionRadius(idx), playerFloorMargin(idx), surfaceMargin);
    }

    struct HullSphere {
        QVector3D offset;
        float radius;
        float floorMargin;
        float surfMargin;
    };

    std::array<HullSphere, 7> hull{};
    int hullCount = 0;

    auto avatarOffset = [&](const QVector3D& localPos) -> QVector3D {
        return faunaLocalToWorld(p.avatar, localPos) - p.avatar.pos;
    };

    const bool allowAbove = (surfaceMargin < 0.0f);

    if (isDiver) {
        const float s = (p.cameraMode == CameraMode::ThirdPersonDiverFemale) ? 0.95f : 1.06f;
        const float auxSurf = allowAbove ? surfaceMargin : 0.08f;

        if (p.diverAnimator.isInitialized()) {
            // Exact 7-sphere hull locked to the real animated diver skeleton
            const QVector3D pelvisW  = p.diverAnimator.boneWorldPos(BONE_PELVIS);
            const QVector3D spineUpW = p.diverAnimator.boneWorldPos(BONE_SPINE_UPPER);
            const QVector3D chestW   = p.diverAnimator.boneWorldPos(BONE_CHEST);
            const QVector3D neckW    = p.diverAnimator.boneWorldPos(BONE_NECK);
            const QVector3D headW    = p.diverAnimator.boneWorldPos(BONE_HEAD);
            const QVector3D uArmLW   = p.diverAnimator.boneWorldPos(BONE_UPPER_ARM_L);
            const QVector3D fArmLW   = p.diverAnimator.boneWorldPos(BONE_FOREARM_L);
            const QVector3D uArmRW   = p.diverAnimator.boneWorldPos(BONE_UPPER_ARM_R);
            const QVector3D fArmRW   = p.diverAnimator.boneWorldPos(BONE_FOREARM_R);
            const QVector3D shinLW   = p.diverAnimator.boneWorldPos(BONE_SHIN_L);
            const QVector3D shinRW   = p.diverAnimator.boneWorldPos(BONE_SHIN_R);
            const QVector3D footLW   = p.diverAnimator.boneWorldPos(BONE_FOOT_L);
            const QVector3D footRW   = p.diverAnimator.boneWorldPos(BONE_FOOT_R);

            const QVector3D leftAxis = safeNormalized(uArmLW - uArmRW, QVector3D(1.0f, 0.0f, 0.0f));
            const QVector3D torsoUp  = safeNormalized(chestW - pelvisW, QVector3D(0.0f, 1.0f, 0.0f));
            const QVector3D backDir  = safeNormalized(QVector3D::crossProduct(torsoUp, leftAxis), QVector3D(0.0f, 0.0f, -1.0f));
            const QVector3D headUp   = safeNormalized(headW - neckW, torsoUp);
            const QVector3D headFwd  = safeNormalized(p.diverAnimator.headForwardWorld(), -backDir);

            hull[0] = { QVector3D(0.0f, 0.0f, 0.0f),                                                 0.28f * s, 0.12f, surfaceMargin }; // Pelvis
            hull[1] = { 0.5f * (chestW + spineUpW) + backDir * (0.12f * s) - pelvisW,                0.36f * s, 0.12f, auxSurf };       // Chest + twin tanks
            hull[2] = { headW + headUp * (0.06f * s) + headFwd * (0.04f * s) - pelvisW,              0.26f * s, 0.10f, auxSurf };       // Head + mask + regulator
            hull[3] = { (uArmLW * 0.68f + fArmLW * 0.32f) - pelvisW,                                 0.22f * s, 0.10f, auxSurf };       // Left shoulder / upper arm
            hull[4] = { (uArmRW * 0.68f + fArmRW * 0.32f) - pelvisW,                                 0.22f * s, 0.10f, auxSurf };       // Right shoulder / upper arm
            hull[5] = { 0.5f * (shinLW + shinRW) - pelvisW,                                          0.27f * s, 0.10f, auxSurf };       // Knees / thighs
            hull[6] = { 0.5f * (footLW + footRW) - pelvisW,                                          0.25f * s, 0.10f, auxSurf };       // Ankles / fin pockets
            hullCount = 7;
        } else {
            hull[0] = { QVector3D(0.0f, 0.0f, 0.0f), 0.48f * s, 0.16f, surfaceMargin };
            hullCount = 1;
        }
    } else if (isSub) {
        const float sc = p.avatar.scale;
        const float auxSurf = allowAbove ? surfaceMargin : 0.05f;
        // 4 spheres protecting main hull, nose dome/lights, stern shroud & top conning tower
        hull[0] = { avatarOffset(QVector3D(0.0f,  0.04f,  0.00f)), 1.15f * sc, 0.15f, surfaceMargin };
        hull[1] = { avatarOffset(QVector3D(0.0f, -0.05f,  0.98f)), 0.86f * sc, 0.14f, auxSurf };
        hull[2] = { avatarOffset(QVector3D(0.0f,  0.00f, -1.18f)), 0.74f * sc, 0.14f, auxSurf };
        hull[3] = { avatarOffset(QVector3D(0.0f,  0.82f,  0.06f)), 0.62f * sc, 0.12f, auxSurf };
        hullCount = 4;
    } else { // Manta
        const float sc = p.avatar.scale;
        const float auxSurf = allowAbove ? surfaceMargin : 0.90f;
        hull[0] = { avatarOffset(QVector3D( 0.00f, 0.0f,  0.15f)), 0.95f * sc, 0.65f, surfaceMargin };
        hull[1] = { avatarOffset(QVector3D( 1.45f, 0.0f, -0.18f)), 0.72f * sc, 0.45f, auxSurf };
        hull[2] = { avatarOffset(QVector3D(-1.45f, 0.0f, -0.18f)), 0.72f * sc, 0.45f, auxSurf };
        hull[3] = { avatarOffset(QVector3D( 0.00f, 0.0f, -1.25f)), 0.55f * sc, 0.40f, auxSurf };
        hullCount = 4;
    }

    bool hitAny = false;
    for (int pass = 0; pass < 3; ++pass) {
        bool passHit = false;
        for (int i = 0; i < hullCount; ++i) {
            QVector3D spPos = p.pos + hull[i].offset;
            const QVector3D before = spPos;
            if (m_world.collision.resolveSphereCollision(
                    spPos, &p.vel,
                    hull[i].radius, hull[i].floorMargin, hull[i].surfMargin)) {
                p.pos += (spPos - before);
                hitAny  = true;
                passHit = true;
            }
        }
        if (!passHit) break;
    }
    return hitAny;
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

    if ((!col.cellSpheres.empty() || !col.cellObbs.empty()) && col.chunksPerSide > 0) {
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
                const int cellIdx = cz * col.chunksPerSide + cx;
                if (!col.cellSpheres.empty()) {
                    for (uint32_t id : col.cellSpheres[cellIdx]) {
                        const auto& sph = col.spheres[id];
                        const float rSum = sph.radius + radius;
                        if ((pt - sph.center).lengthSquared() < rSum * rSum) {
                            return false;
                        }
                    }
                }
                if (!col.cellObbs.empty()) {
                    for (uint32_t id : col.cellObbs[cellIdx]) {
                        if (obbIntersectsSphere(pt, radius, col.obbs[id])) {
                            return false;
                        }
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

void DeepDiveEngine::updatePlayerAvatarAndCamera(int playerIdx, float realDt, float simDt,
                                                 const QVector3D& wishDir,
                                                 float moveForward, float moveRight,
                                                 bool moving, bool sprint) {
    const int idx = clampPlayerIndex(playerIdx);
    auto& p = m_players[idx];

    if (p.cameraMode == CameraMode::FirstPerson) {
        p.camPos = p.pos;
        p.camArmDist = 0.0f;
        p.headlightPos = p.pos;
        p.headlightDir = controlForward(idx);
        return;
    }

    const bool isManta = (p.cameraMode == CameraMode::ThirdPersonManta);
    const bool isSub   = (p.cameraMode == CameraMode::ThirdPersonBathyscaphe);
    const bool isDiver = isDiverCameraMode(idx);
    const float speed  = p.vel.length();
    const float prevAvatarYaw = p.avatar.yaw;

    const QVector3D ctrlFwd = controlForward(idx);
    const QVector3D avatarFwdXZ(std::sin(p.avatar.yaw), 0.0f, std::cos(p.avatar.yaw));

    // True reverse movement (S key) for scuba divers and bathyscaphe — never flip 180 deg toward camera
    const bool wantsReverse    = (isDiver || isSub) && !p.isAirborne && (moveForward < -0.05f);
    const bool coastingReverse = (isDiver || isSub) && !p.isAirborne && !moving
                                 && (QVector3D::dotProduct(p.vel, avatarFwdXZ) < -0.15f);

    // 1. Update avatar transform and swim/propeller cycle phase
    p.avatar.pos = p.pos;
    p.avatar.vel = p.vel;

    if (isSub) {
        const float propSpinRate = 3.6f + speed * 2.15f + (moving ? (sprint ? 12.5f : 5.5f) : 0.0f);
        const float propDir = (wantsReverse || coastingReverse) ? -1.0f : 1.0f;
        p.avatar.phase = std::fmod(p.avatar.phase + simDt * propSpinRate * propDir + TWO_PI * 16.0f,
                                   TWO_PI * 16.0f);
    } else if (!isDiver) {
        const float phaseRate = isManta
                                    ? (p.isAirborne ? (0.06f + speed * 0.055f) : (0.10f + speed * 0.085f))
                                    : (p.isAirborne ? (0.45f + speed * 0.28f)  : (0.30f + speed * 0.24f));
        p.avatar.phase = std::fmod(p.avatar.phase + simDt * phaseRate, TWO_PI * 16.0f);
    }

    const float turnSmooth = isSub ? 3.8f
                                   : (isDiver ? 5.6f
                                              : (p.isAirborne ? (isManta ? 6.5f : 10.5f)
                                                              : (isManta ? 5.2f : 9.5f)));
    const float maxPitch   = isSub ? 0.44f
                                 : (isDiver ? 0.82f
                                            : (p.isAirborne ? 1.05f : (isManta ? 0.55f : 0.72f)));
    const float maxBank    = isSub ? 0.20f : (isDiver ? 0.34f : (isManta ? 0.42f : 0.48f));

    const float waveAtPlayer = ProcMath::sampleWaterWaveHeight(p.pos.x(), p.pos.z(), m_time);
    const bool subAtSurface = isSub && (p.pos.y() > waveAtPlayer - 1.15f);

    QVector3D steerDir(0.0f, 0.0f, 0.0f);
    if (p.isAirborne && speed > 0.5f) {
        steerDir = p.vel / speed;
    } else if (wantsReverse) {
        steerDir = ctrlFwd;
    } else if (moving && wishDir.lengthSquared() > 1e-4f) {
        steerDir = wishDir.normalized();
    } else if (speed > 0.65f && !coastingReverse) {
        steerDir = p.vel / speed;
    }

    if (steerDir.lengthSquared() > 1e-4f) {
        const float horiz = std::sqrt(steerDir.x() * steerDir.x() + steerDir.z() * steerDir.z());
        float targetYaw = p.avatar.yaw;
        if (horiz > 0.08f) {
            targetYaw = std::atan2(steerDir.x(), steerDir.z());
        }
        const float dYaw = wrapAngle(targetYaw - p.avatar.yaw);
        const float k = ProcMath::clamp(simDt * turnSmooth, 0.0f, 1.0f);
        p.avatar.yaw = wrapAngle(p.avatar.yaw + dYaw * k);

        float targetPitch = ProcMath::clamp(
            std::atan2(steerDir.y(), std::max(horiz, 0.25f)), -maxPitch, maxPitch);
        if (wantsReverse) {
            targetPitch = ProcMath::clamp(targetPitch * 0.55f, -0.48f, 0.48f);
        }

        float targetBank = p.isAirborne
                               ? ProcMath::clamp(-dYaw * 0.65f + std::sin(p.airborneTime * 2.2f) * (isManta ? 0.10f : 0.18f),
                                                 -maxBank, maxBank)
                               : (wantsReverse
                                      ? ProcMath::clamp(-dYaw * (isSub ? 0.32f : 0.45f) - moveRight * (isSub ? 0.12f : 0.18f),
                                                        -maxBank, maxBank)
                                      : ProcMath::clamp(-dYaw * (isSub ? 0.42f : (isDiver ? 0.62f : (isManta ? 0.85f : 1.05f))),
                                                        -maxBank, maxBank));

        if (subAtSurface) {
            const QVector3D waveN = ProcMath::sampleWaterWaveNormal(p.pos.x(), p.pos.z(), m_time);
            const QVector3D subFwd(std::sin(p.avatar.yaw), 0.0f, std::cos(p.avatar.yaw));
            const QVector3D subRgt(std::cos(p.avatar.yaw), 0.0f, -std::sin(p.avatar.yaw));
            targetPitch = ProcMath::clamp(targetPitch * 0.35f - QVector3D::dotProduct(waveN, subFwd) * 0.55f, -0.26f, 0.26f);
            targetBank  = ProcMath::clamp(targetBank - QVector3D::dotProduct(waveN, subRgt) * 0.55f, -0.24f, 0.24f);
        }

        p.avatar.pitch = ProcMath::mix(p.avatar.pitch, targetPitch, k);
        p.avatar.bank  = ProcMath::mix(p.avatar.bank, targetBank, ProcMath::clamp(simDt * 4.5f, 0.0f, 1.0f));
    } else {
        const float relax = ProcMath::clamp(simDt * (isSub ? 2.6f : 3.0f), 0.0f, 1.0f);
        float restPitch = 0.0f;
        float restBank  = 0.0f;
        if (subAtSurface) {
            const QVector3D waveN = ProcMath::sampleWaterWaveNormal(p.pos.x(), p.pos.z(), m_time);
            const QVector3D subFwd(std::sin(p.avatar.yaw), 0.0f, std::cos(p.avatar.yaw));
            const QVector3D subRgt(std::cos(p.avatar.yaw), 0.0f, -std::sin(p.avatar.yaw));
            restPitch = ProcMath::clamp(-QVector3D::dotProduct(waveN, subFwd) * 0.65f, -0.22f, 0.22f);
            restBank  = ProcMath::clamp(-QVector3D::dotProduct(waveN, subRgt) * 0.65f, -0.22f, 0.22f);
        }
        p.avatar.pitch = ProcMath::mix(p.avatar.pitch, restPitch, relax);
        p.avatar.bank  = ProcMath::mix(p.avatar.bank,  restBank,  relax);
    }

    // 2. Update procedural diver skeleton BEFORE post-pose collision so bones are 100% current
    if (isDiver) {
        const float instYawRate = (simDt > 1e-4f)
        ? (wrapAngle(p.avatar.yaw - prevAvatarYaw) / simDt)
        : 0.0f;
        p.diverYawRate = ProcMath::mix(p.diverYawRate, instYawRate, ProcMath::clamp(simDt * 8.0f, 0.0f, 1.0f));

        DiverAnimInput animIn;
        animIn.worldPos   = p.pos;
        animIn.velocity   = p.vel;
        animIn.wishDir    = wishDir;
        animIn.yaw        = p.avatar.yaw;
        animIn.pitch      = p.avatar.pitch;
        animIn.bank       = p.avatar.bank;
        animIn.yawRate    = p.diverYawRate;
        animIn.sprint     = sprint && !wantsReverse;
        animIn.isAirborne = p.isAirborne;

        const QVector3D diverFwd(std::sin(p.avatar.yaw), 0.0f, std::cos(p.avatar.yaw));
        const QVector3D whaleHead = faunaLocalToWorld(m_whale, QVector3D(0.0f, 0.25f, 2.5f));
        const QVector3D toWhale   = whaleHead - p.pos;
        const float whaleDistSq   = toWhale.lengthSquared();

        bool lookSet = false;
        if (m_playerCount > 1) {
            const int otherIdx = 1 - idx;
            const QVector3D toPartner = m_players[otherIdx].pos - p.pos;
            const float partnerDistSq = toPartner.lengthSquared();
            if (partnerDistSq < 18.0f * 18.0f && partnerDistSq > 1.2f
                && QVector3D::dotProduct(toPartner.normalized(), diverFwd) > 0.22f) {
                animIn.hasLookTarget   = true;
                animIn.lookTargetWorld = m_players[otherIdx].pos;
                lookSet = true;
            }
        }

        if (!lookSet && whaleDistSq < 68.0f * 68.0f && whaleDistSq > 4.0f
            && QVector3D::dotProduct(toWhale.normalized(), diverFwd) > 0.15f) {
            animIn.hasLookTarget   = true;
            animIn.lookTargetWorld = whaleHead;
            lookSet = true;
        }

        if (!lookSet) {
            float bestAnglerDistSq = 24.0f * 24.0f;
            QVector3D bestAnglerPos;
            bool foundAngler = false;
            for (const auto& ang : m_world.anglerAgents) {
                const QVector3D toAng = ang.pos - p.pos;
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
                if (p.thirdPersonView == ThirdPersonView::Front || p.thirdPersonView == ThirdPersonView::Side) {
                    const QVector3D toCam = p.camPos - p.pos;
                    if (toCam.lengthSquared() > 1.0f
                        && QVector3D::dotProduct(toCam.normalized(), diverFwd) > 0.25f) {
                        animIn.hasLookTarget   = true;
                        animIn.lookTargetWorld = p.camPos;
                    }
                } else {
                    animIn.hasLookTarget   = true;
                    animIn.lookTargetWorld = p.pos + ctrlFwd * 14.0f;
                }
            }
        }

        p.diverAnimator.update(simDt, activeDiverSkeleton(idx), animIn);
    }

    // 3. Post-pose environment collision clamp (eliminates 1-frame clipping when turning near rocks/crags)
    if (isDiver || isSub || isManta) {
        const bool mantaBreachingUp = isManta && sprint && (p.breachCooldown <= 0.0f)
        && (p.pos.y() > waveAtPlayer - 7.5f)
            && (p.vel.y() > 3.2f || (wishDir.y() > 0.22f && speed > 8.0f));
        const float postPoseSurfMargin = (p.isAirborne || mantaBreachingUp)
                                             ? AIRBORNE_SURFACE_MARGIN
                                             : playerSurfaceMargin(idx);
        const QVector3D beforeClamp = p.pos;
        if (resolvePlayerEnvironmentCollision(idx, postPoseSurfMargin)) {
            p.colliding = true;
            const QVector3D delta = p.pos - beforeClamp;
            p.avatar.pos = p.pos;
            p.avatar.vel = p.vel;
            if (isDiver) {
                p.diverAnimator.translateWorld(delta);
            }
        }
    }

    // 4. Smoothly interpolate 3rd-person orbit camera parameters (Rear / Front / Side / Far Rear)
    float targetOrbitYaw = 0.0f;
    float targetDistMult = 1.0f;
    float targetLiftY    = isSub ? 1.48f : (isManta ? 1.15f : (isDiver ? 0.44f : 0.45f));
    float targetSideOff  = isDiver ? 0.22f : 0.0f;

    switch (p.thirdPersonView) {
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
        targetOrbitYaw = 0.5f * PI;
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
    p.camOrbitYaw = wrapAngle(p.camOrbitYaw + wrapAngle(targetOrbitYaw - p.camOrbitYaw) * viewBlend);
    p.camDistMult = ProcMath::mix(p.camDistMult, targetDistMult, viewBlend);
    p.camLiftY    = ProcMath::mix(p.camLiftY,    targetLiftY,    viewBlend);
    p.camSideOff  = ProcMath::mix(p.camSideOff,  targetSideOff,  viewBlend);

    // 5. Spring-arm camera positioned around the final collision-free avatar
    const QVector3D lookFwd = cameraForward(idx);
    const QVector3D lookRgt = cameraRight(idx);
    const bool allowCamAboveWater = p.isAirborne || (p.pos.y() > waveAtPlayer - (isSub ? 3.2f : 2.4f));

    const float baseDist    = defaultCameraArmDist(idx) * p.camDistMult;
    const float desiredDist = baseDist + m_bulletTimeFactor * (isManta ? 1.8f : 1.1f);
    const float minDist     = isSub ? 2.8f : (isManta ? 2.6f : (isDiver ? 1.55f : 1.35f));
    const float camProbeR   = 0.55f;

    QVector3D anchor = p.pos + QVector3D(0.0f, p.camLiftY, 0.0f) + lookRgt * p.camSideOff;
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

    const float armRate = (clearDist < p.camArmDist) ? 18.0f : 6.0f;
    p.camArmDist = ProcMath::mix(p.camArmDist, clearDist, ProcMath::clamp(realDt * armRate, 0.0f, 1.0f));
    p.camPos = anchor - lookFwd * p.camArmDist;

    m_world.collision.resolveSphereCollision(
        p.camPos, nullptr, 0.45f, 0.35f,
        allowCamAboveWater ? AIRBORNE_SURFACE_MARGIN : 0.55f);

    // 6. Update bathyscaphe world-space twin headlight beam origin & direction
    if (isSub) {
        p.headlightPos = faunaLocalToWorld(p.avatar, QVector3D(0.0f, 0.11f, 1.32f));
        const QVector3D aimPoint = faunaLocalToWorld(p.avatar, QVector3D(0.0f, -0.08f, 6.50f));
        QVector3D aimDir = aimPoint - p.headlightPos;
        p.headlightDir = (aimDir.lengthSquared() > 1e-5f) ? aimDir.normalized() : ctrlFwd;
    } else {
        p.headlightPos = p.pos;
        p.headlightDir = ctrlFwd;
    }
}

// ============================================================================
// UNDERWATER PARTICLES, AIRBORNE SPRAY & DIVER REGULATOR BREATHING BUBBLES
// ============================================================================

void DeepDiveEngine::updateParticles(float dt) {
    constexpr float BOX_SPAN_XZ = 160.0f;
    constexpr float BOX_HALF_XZ = BOX_SPAN_XZ * 0.5f;
    constexpr float BOX_SPAN_Y  = 56.0f;
    constexpr float BOX_HALF_Y  = BOX_SPAN_Y * 0.5f;

    const QVector3D& refCam = m_players[0].camPos;
    const float yCenter = std::min(refCam.y(), ProcMath::WATER_SURFACE_Y - BOX_HALF_Y - 1.5f);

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
        p.pos.setX(wrapAround(nextX, refCam.x(), BOX_SPAN_XZ, BOX_HALF_XZ));
        p.pos.setY(wrapAround(nextY, yCenter,    BOX_SPAN_Y,  BOX_HALF_Y));
        p.pos.setZ(wrapAround(p.pos.z(), refCam.z(), BOX_SPAN_XZ, BOX_HALF_XZ));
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

void DeepDiveEngine::spawnDiverBubble(const QVector3D& origin, const QVector3D& initialVel, float sizeScale) {
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);

    DiverBubble& b = m_diverBubbles[m_diverBubbleCursor];
    m_diverBubbleCursor = (m_diverBubbleCursor + 1) % MAX_DIVER_BUBBLES;

    const float rPick = u01(m_rng);
    float sz = 0.052f;
    if (rPick < 0.30f) {
        sz = 0.022f + u01(m_rng) * 0.020f;
    } else if (rPick < 0.75f) {
        sz = 0.044f + u01(m_rng) * 0.030f;
    } else {
        sz = 0.076f + u01(m_rng) * 0.036f;
    }

    b.pos         = origin + QVector3D((u01(m_rng) - 0.5f) * 0.020f,
                               (u01(m_rng) - 0.5f) * 0.018f,
                               (u01(m_rng) - 0.5f) * 0.020f);
    b.vel         = initialVel;
    b.age         = 0.0f;
    b.lifetime    = (2.4f + u01(m_rng) * 2.2f) * (0.85f + 0.35f * sizeScale);
    b.baseSize    = sz * sizeScale;
    b.wobblePhase = u01(m_rng) * TWO_PI;
    b.wobbleFreq  = 3.8f + u01(m_rng) * 4.4f;
    b.wobbleAmp   = 0.10f + u01(m_rng) * 0.16f;
    b.active      = true;
}

void DeepDiveEngine::updateDiverBubbles(float simDt) {
    struct BodyDeflector {
        QVector3D center;
        QVector3D sideAxis;
        QVector3D bodyVel;
        float radius;
    };
    std::array<BodyDeflector, MAX_PLAYERS * 6> deflectors{};
    int deflectorCount = 0;

    // 1. Emit bubbles from each active diver player's regulator & gather their flow deflectors
    for (int pi = 0; pi < m_playerCount; ++pi) {
        auto& p = m_players[pi];
        const bool isDiver = isDiverCameraMode(pi);

        if (isDiver && !p.isAirborne) {
            const QVector3D regPos  = p.diverAnimator.regulatorWorldPos();
            const QVector3D headFwd = p.diverAnimator.headForwardWorld();
            const float regWaveY    = ProcMath::sampleWaterWaveHeight(regPos.x(), regPos.z(), m_time);

            if (regPos.y() < regWaveY - 0.14f) {
                QVector3D headRight = QVector3D::crossProduct(headFwd, QVector3D(0.0f, 1.0f, 0.0f));
                if (headRight.lengthSquared() < 1e-4f) {
                    headRight = controlRight(pi);
                } else {
                    headRight.normalize();
                }

                std::uniform_real_distribution<float> u01(0.0f, 1.0f);
                auto emitFromPort = [&](float sideSign, float sizeMul, float extraOut) {
                    const QVector3D portPos = regPos
                                              + headRight * (sideSign * 0.068f)
                                              + headFwd * 0.022f;
                    const float latSpd = (0.68f + u01(m_rng) * 0.38f) * extraOut;
                    const QVector3D initVel = p.vel * 0.55f
                                              + headRight * (sideSign * latSpd)
                                              + headFwd * (0.12f + u01(m_rng) * 0.10f)
                                              + QVector3D(0.0f, 0.32f + u01(m_rng) * 0.28f, 0.0f);
                    spawnDiverBubble(portPos, initVel, sizeMul);
                };

                const bool exhaling = p.diverAnimator.isExhaling();

                if (exhaling && !p.wasDiverExhaling) {
                    for (int k = 0; k < 4; ++k) {
                        emitFromPort( 1.0f, 1.05f, 1.20f);
                        emitFromPort(-1.0f, 1.05f, 1.20f);
                    }
                }
                p.wasDiverExhaling = exhaling;

                const float rate = exhaling
                                       ? (46.0f + p.diverAnimator.swimBlend() * 24.0f)
                                       : 2.2f;
                p.diverBubbleAccum += rate * simDt;
                int toSpawn = std::min(static_cast<int>(p.diverBubbleAccum), 14);
                p.diverBubbleAccum -= static_cast<float>(toSpawn);

                for (int k = 0; k < toSpawn; ++k) {
                    const float sideSign = ((m_diverBubbleCursor + k) % 2 == 0) ? 1.0f : -1.0f;
                    const float szMul    = exhaling ? 1.0f : 0.48f;
                    emitFromPort(sideSign, szMul, exhaling ? 1.0f : 0.60f);
                }
            } else {
                p.wasDiverExhaling = false;
            }
        } else {
            p.wasDiverExhaling = false;
        }

        if (isDiver && p.diverAnimator.isInitialized()) {
            const float s = (p.cameraMode == CameraMode::ThirdPersonDiverFemale) ? 0.95f : 1.06f;
            const QVector3D pelvisW  = p.diverAnimator.boneWorldPos(BONE_PELVIS);
            const QVector3D spineUpW = p.diverAnimator.boneWorldPos(BONE_SPINE_UPPER);
            const QVector3D chestW   = p.diverAnimator.boneWorldPos(BONE_CHEST);
            const QVector3D neckW    = p.diverAnimator.boneWorldPos(BONE_NECK);
            const QVector3D headW    = p.diverAnimator.boneWorldPos(BONE_HEAD);
            const QVector3D uArmLW   = p.diverAnimator.boneWorldPos(BONE_UPPER_ARM_L);
            const QVector3D uArmRW   = p.diverAnimator.boneWorldPos(BONE_UPPER_ARM_R);

            const QVector3D sideAxis = safeNormalized(uArmLW - uArmRW, QVector3D(1.0f, 0.0f, 0.0f));
            const QVector3D torsoUp  = safeNormalized(chestW - pelvisW, QVector3D(0.0f, 1.0f, 0.0f));
            const QVector3D backDir  = safeNormalized(QVector3D::crossProduct(torsoUp, sideAxis), QVector3D(0.0f, 0.0f, -1.0f));
            const QVector3D headUp   = safeNormalized(headW - neckW, torsoUp);

            deflectors[deflectorCount++] = { headW + headUp * (0.05f * s),                        sideAxis, p.vel, 0.15f * s };
            deflectors[deflectorCount++] = { chestW,                                              sideAxis, p.vel, 0.24f * s };
            deflectors[deflectorCount++] = { 0.5f * (chestW + spineUpW) + backDir * (0.20f * s),  sideAxis, p.vel, 0.26f * s };
            deflectors[deflectorCount++] = { pelvisW,                                             sideAxis, p.vel, 0.21f * s };
            deflectors[deflectorCount++] = { uArmLW,                                              sideAxis, p.vel, 0.15f * s };
            deflectors[deflectorCount++] = { uArmRW,                                              sideAxis, p.vel, 0.15f * s };
        }
    }

    // 2. Integrate buoyancy, helical wobble, body wrap-around & surface popping
    m_diverBubbleParticles.clear();
    const float horizDrag = std::exp(-4.6f * simDt);
    const float riseBlend = 1.0f - std::exp(-4.8f * simDt);

    for (auto& b : m_diverBubbles) {
        if (!b.active) continue;

        b.age += simDt;
        if (b.age >= b.lifetime) {
            b.active = false;
            continue;
        }

        const float targetRise = 1.05f + b.baseSize * 11.5f;
        b.vel.setX(b.vel.x() * horizDrag);
        b.vel.setZ(b.vel.z() * horizDrag);
        b.vel.setY(ProcMath::mix(b.vel.y(), targetRise, riseBlend));

        const float wob = b.age * b.wobbleFreq + b.wobblePhase;
        const QVector3D wobbleVel(std::cos(wob) * b.wobbleAmp,
                                  0.0f,
                                  std::sin(wob * 0.87f + 0.6f) * b.wobbleAmp);
        b.pos += (b.vel + wobbleVel) * simDt;

        // Deflect bubbles cleanly around all active divers' heads, shoulders, chests & tanks
        for (int di = 0; di < deflectorCount; ++di) {
            const auto& def = deflectors[di];
            const QVector3D diff = b.pos - def.center;
            const float minR = def.radius + b.baseSize + 0.035f;
            const float d2 = diff.lengthSquared();
            if (d2 < minR * minR) {
                const float sideDot = QVector3D::dotProduct(diff, def.sideAxis);
                const float sideSign = (std::abs(sideDot) > 0.008f)
                                           ? ((sideDot >= 0.0f) ? 1.0f : -1.0f)
                                           : ((std::sin(b.wobblePhase) >= 0.0f) ? 1.0f : -1.0f);
                QVector3D n = (d2 > 1e-6f)
                                  ? (diff / std::sqrt(d2))
                                  : (def.sideAxis * sideSign);

                if (n.y() < -0.35f) {
                    n = (n + def.sideAxis * (sideSign * 0.95f)).normalized();
                }
                b.pos = def.center + n * minR;

                const QVector3D relV = b.vel - def.bodyVel;
                const float vn = QVector3D::dotProduct(relV, n);
                if (vn < 0.0f) {
                    b.vel -= n * vn;
                }
                b.vel += def.sideAxis * (sideSign * 0.35f * simDt * 18.0f);
            }
        }

        const float waveY = ProcMath::sampleWaterWaveHeight(b.pos.x(), b.pos.z(), m_time);
        if (b.pos.y() >= waveY - 0.08f) {
            b.active = false;
            continue;
        }

        const float t        = b.age / b.lifetime;
        const float fadeIn   = ProcMath::smoothstep(0.0f, 0.025f, b.age);
        const float fadeOut  = 1.0f - ProcMath::smoothstep(0.76f, 1.0f, t);
        const float surfFade = ProcMath::smoothstep(0.08f, 0.50f, waveY - b.pos.y());
        const float alpha    = ProcMath::clamp(fadeIn * fadeOut * surfFade, 0.0f, 1.0f);
        if (alpha <= 0.01f) continue;

        const float curSize = b.baseSize * (0.72f + 0.58f * t);
        Particle gp;
        gp.pos       = b.pos;
        gp.colorSize = QVector4D(0.76f * alpha, 0.94f * alpha, 1.00f * alpha, -curSize);
        gp.speedY    = b.vel.y();
        gp.phase     = b.wobblePhase;
        m_diverBubbleParticles.push_back(gp);
    }
}

// ============================================================================
// MAIN SIMULATION STEP (SINGLE & LOCAL MULTIPLAYER, REAL TIME vs BULLET-TIME)
// ============================================================================

EngineStepEvents DeepDiveEngine::update(float realDt, const EngineInput& input) {
    std::array<EngineInput, MAX_PLAYERS> inputs{};
    inputs[0] = input;
    return update(realDt, inputs)[0];
}

std::array<EngineStepEvents, DeepDiveEngine::MAX_PLAYERS> DeepDiveEngine::update(
    float realDt, const std::array<EngineInput, MAX_PLAYERS>& inputs) {
    std::array<EngineStepEvents, MAX_PLAYERS> events{};

    // 1. Camera look, cooldowns, and shared bullet-time controller (runs in real time)
    float targetTimeScale = 1.0f;
    for (int pi = 0; pi < m_playerCount; ++pi) {
        auto& p = m_players[pi];
        const auto& in = inputs[pi];

        p.yaw   += in.yawDelta;
        p.pitch  = ProcMath::clamp(p.pitch + in.pitchDelta, -1.48f, 1.48f);

        if (p.breachCooldown > 0.0f) {
            p.breachCooldown = std::max(0.0f, p.breachCooldown - realDt);
        }

        const bool isSub       = (p.cameraMode == CameraMode::ThirdPersonBathyscaphe);
        const bool isDiver     = isDiverCameraMode(pi);
        const bool buoyantOnly = (isSub || isDiver);

        if (p.isAirborne && !buoyantOnly) {
            p.bulletTimeRealElapsed += realDt;
            const float preWaveY = ProcMath::sampleWaterWaveHeight(p.pos.x(), p.pos.z(), m_time);
            const float preAlt   = p.pos.y() - preWaveY;
            const bool inUpperArc = (preAlt > 0.75f)
                                    && (p.vel.y() > -6.0f || (in.sprint && preAlt > 2.2f));
            if (inUpperArc && p.bulletTimeRealElapsed < 4.5f) {
                targetTimeScale = std::min(targetTimeScale, BULLET_TIME_MIN_SCALE);
            }
        } else {
            p.bulletTimeRealElapsed = 0.0f;
        }
    }

    const float timeScaleRate = (targetTimeScale < m_timeScale) ? 9.0f : 5.5f;
    m_timeScale = ProcMath::mix(m_timeScale, targetTimeScale, ProcMath::clamp(realDt * timeScaleRate, 0.0f, 1.0f));
    m_bulletTimeFactor = ProcMath::clamp((1.0f - m_timeScale) / (1.0f - BULLET_TIME_MIN_SCALE), 0.0f, 1.0f);

    const float simDt = realDt * m_timeScale;
    m_time += simDt;

    // 2. Update whale first so its multi-sphere hull is fresh for player & fauna avoidance
    bool whaleCalled = false;
    updateWhaleNavigation(simDt, whaleCalled);
    refreshWhaleColliders();
    events[0].whaleCalled = whaleCalled;

    // 3. Integrate body movement for each active player
    std::array<QVector3D, MAX_PLAYERS> wishDirs{};
    std::array<bool, MAX_PLAYERS> isMovings{};
    std::array<float, MAX_PLAYERS> preCollisionSpeeds{};
    std::array<float, MAX_PLAYERS> maxImpactSpeeds{};

    for (int pi = 0; pi < m_playerCount; ++pi) {
        auto& p = m_players[pi];
        const auto& in = inputs[pi];
        auto& ev = events[pi];

        const bool isSub       = (p.cameraMode == CameraMode::ThirdPersonBathyscaphe);
        const bool isDiver     = isDiverCameraMode(pi);
        const bool buoyantOnly = (isSub || isDiver);

        const QVector3D fwd = controlForward(pi);
        const QVector3D rgt = controlRight(pi);
        QVector3D wishDir = fwd * in.moveForward
                            + rgt * in.moveRight
                            + QVector3D(0.0f, in.moveUp, 0.0f);

        const float wishLenSq = wishDir.lengthSquared();
        const bool isMoving = (wishLenSq > 1e-4f);
        if (wishLenSq > 1.0f) {
            wishDir /= std::sqrt(wishLenSq);
        }

        wishDirs[pi]           = wishDir;
        isMovings[pi]          = isMoving;
        preCollisionSpeeds[pi] = p.vel.length();

        bool hitEnv = false;

        if (!p.isAirborne) {
            const bool reversing = (isDiver || isSub) && (in.moveForward < -0.05f);
            float accel = 18.0f;
            float drag  = 3.0f;
            if (p.cameraMode == CameraMode::ThirdPersonFish) {
                accel = in.sprint ? 48.0f : 19.0f;
                drag  = 3.4f;
            } else if (p.cameraMode == CameraMode::ThirdPersonManta) {
                accel = in.sprint ? 54.0f : 21.0f;
                drag  = 2.35f;
            } else if (isSub) {
                accel = reversing ? 12.0f : (in.sprint ? 38.0f : 16.0f);
                drag  = reversing ? 2.40f : 2.05f;
            } else if (isDiver) {
                accel = reversing ? 11.5f : (in.sprint ? 34.0f : 14.5f);
                drag  = reversing ? 3.15f : 2.85f;
            } else {
                accel = in.sprint ? 58.0f : 18.0f;
                drag  = 3.0f;
            }

            p.vel += wishDir * (accel * simDt);
            p.vel *= std::exp(-drag * simDt);
            p.pos += p.vel * simDt;

            const float waveY = ProcMath::sampleWaterWaveHeight(p.pos.x(), p.pos.z(), m_time);

            if (buoyantOnly) {
                const float maxFloatY = waveY - (isSub ? 0.14f : 0.36f);
                if (p.pos.y() > maxFloatY - 0.65f) {
                    if (p.pos.y() > maxFloatY) {
                        const float over = p.pos.y() - maxFloatY;
                        p.pos.setY(maxFloatY);
                        if (p.vel.y() > 0.0f) {
                            p.vel.setY(p.vel.y() * std::exp(-8.0f * simDt) - over * 3.0f);
                        }
                    }
                    const float horizSpd = std::sqrt(p.vel.x() * p.vel.x() + p.vel.z() * p.vel.z());
                    if (horizSpd > (isSub ? 2.8f : 3.2f)) {
                        p.surfaceWakeTimer -= simDt;
                        if (p.surfaceWakeTimer <= 0.0f) {
                            p.surfaceWakeTimer = isSub ? 0.075f : 0.10f;
                            const QVector3D wakeOrigin = isSub
                                                             ? faunaLocalToWorld(p.avatar, QVector3D(0.0f, 0.25f, 1.15f))
                                                             : p.pos;
                            spawnSprayBurst(QVector3D(wakeOrigin.x(), waveY + 0.10f, wakeOrigin.z()),
                                            p.vel * 0.22f, isSub ? 5 : 3,
                                            isSub ? 2.6f : 1.7f, isSub ? 2.2f : 1.5f,
                                            isSub ? 0.72f : 0.48f, 0.62f, 0.85f);
                        }
                    }
                } else {
                    p.pos.setY(p.pos.y() + std::sin(m_time * 1.1f + static_cast<float>(pi) * 1.7f) * 0.004f);
                }

                hitEnv = resolvePlayerEnvironmentCollision(pi, playerSurfaceMargin(pi));
            } else {
                p.pos.setY(p.pos.y() + std::sin(m_time * 1.4f + static_cast<float>(pi) * 1.7f) * 0.006f);

                const bool approachingFastUp = in.sprint
                                               && (p.breachCooldown <= 0.0f)
                                               && (p.pos.y() > waveY - 7.5f)
                                               && (p.vel.y() > 3.2f || (wishDir.y() > 0.22f && p.vel.length() > 8.0f));

                const float activeSurfaceMargin = approachingFastUp ? AIRBORNE_SURFACE_MARGIN : playerSurfaceMargin(pi);
                hitEnv = resolvePlayerEnvironmentCollision(pi, activeSurfaceMargin);

                if (approachingFastUp && p.pos.y() >= waveY - 0.15f) {
                    p.isAirborne = true;
                    p.airborneTime = 0.0f;
                    p.airTrailTimer = 0.0f;
                    p.bulletTimeRealElapsed = 0.0f;

                    float minLaunchVy = 15.2f;
                    float maxLaunchVy = 21.5f;
                    float vyBoost     = 1.32f;
                    if (p.cameraMode == CameraMode::ThirdPersonFish) {
                        minLaunchVy = 15.8f;
                        maxLaunchVy = 22.5f;
                        vyBoost     = 1.38f;
                    } else if (p.cameraMode == CameraMode::ThirdPersonManta) {
                        minLaunchVy = 14.6f;
                        maxLaunchVy = 20.5f;
                        vyBoost     = 1.28f;
                    }

                    const float launchVy = ProcMath::clamp(std::max(p.vel.y() * vyBoost, minLaunchVy),
                                                           minLaunchVy, maxLaunchVy);
                    p.vel.setY(launchVy);

                    QVector3D horizVel(p.vel.x(), 0.0f, p.vel.z());
                    const float hSpd = horizVel.length();
                    if (hSpd < 7.5f) {
                        QVector3D fwdXZ(fwd.x(), 0.0f, fwd.z());
                        if (fwdXZ.lengthSquared() > 1e-4f) {
                            fwdXZ.normalize();
                            p.vel.setX(fwdXZ.x() * 7.5f);
                            p.vel.setZ(fwdXZ.z() * 7.5f);
                        }
                    }

                    p.pos.setY(std::max(p.pos.y(), waveY + 0.35f));

                    ev.breachedSurface = true;
                    ev.splashIntensity = ProcMath::clamp(p.vel.length() / 24.0f, 0.55f, 1.0f);
                    p.splashScreenAmount = std::max(p.splashScreenAmount, 0.88f);
                    p.lensWetness = 1.0f;

                    const float sprayScale = (p.cameraMode == CameraMode::ThirdPersonManta)
                                                 ? 1.35f
                                                 : (p.cameraMode == CameraMode::ThirdPersonFish ? 0.85f : 1.05f);
                    const QVector3D breachOrigin(p.pos.x(), waveY + 0.25f, p.pos.z());
                    spawnSprayBurst(breachOrigin, p.vel * 0.42f, 92, 5.4f * sprayScale, 10.5f, sprayScale, 0.44f);
                }
            }
        } else {
            // Airborne ballistic arc with gentle horizontal air-steer
            constexpr float GRAVITY = 19.5f;
            p.airborneTime += simDt;

            const QVector3D airSteer(wishDir.x(), 0.0f, wishDir.z());
            p.vel += airSteer * (2.6f * simDt);
            p.vel *= std::exp(-0.18f * simDt);
            p.vel.setY(p.vel.y() - GRAVITY * simDt);
            p.pos += p.vel * simDt;

            if (p.airborneTime < 1.35f) {
                p.airTrailTimer -= simDt;
                if (p.airTrailTimer <= 0.0f) {
                    p.airTrailTimer = 0.045f;
                    const float trailScale = (p.cameraMode == CameraMode::ThirdPersonManta) ? 1.15f : 0.72f;
                    spawnSprayBurst(p.pos, p.vel * 0.55f, 4, 2.2f * trailScale, 1.2f, trailScale * 0.75f, 0.25f);
                }
            }

            hitEnv = resolvePlayerEnvironmentCollision(pi, AIRBORNE_SURFACE_MARGIN);

            if (hitEnv && p.airborneTime > 0.35f) {
                const float gradStep = 2.0f;
                const auto& col = m_world.collision;
                const float hPx = col.sampleHeight(p.pos.x() + gradStep, p.pos.z());
                const float hNx = col.sampleHeight(p.pos.x() - gradStep, p.pos.z());
                const float hPz = col.sampleHeight(p.pos.x(), p.pos.z() + gradStep);
                const float hNz = col.sampleHeight(p.pos.x(), p.pos.z() - gradStep);
                QVector3D downhill(hNx - hPx, 0.0f, hNz - hPz);
                if (downhill.lengthSquared() < 0.05f) {
                    downhill = QVector3D(-p.pos.x(), 0.0f, -p.pos.z());
                }
                if (downhill.lengthSquared() > 1e-4f) {
                    downhill.normalize();
                    p.vel += downhill * (14.0f * simDt);
                }
            }

            const float waveY = ProcMath::sampleWaterWaveHeight(p.pos.x(), p.pos.z(), m_time);
            if (p.airborneTime > 0.12f && p.pos.y() <= waveY) {
                const float impactVy = std::abs(p.vel.y());
                p.isAirborne = false;
                p.breachCooldown = 0.65f;
                p.bulletTimeRealElapsed = 0.0f;

                p.vel.setX(p.vel.x() * 0.78f);
                p.vel.setY(std::min(p.vel.y() * 0.56f, -3.5f));
                p.vel.setZ(p.vel.z() * 0.78f);

                ev.splashedDown = true;
                ev.splashIntensity = ProcMath::clamp(impactVy / 18.0f, 0.40f, 1.0f);
                p.splashScreenAmount = std::max(p.splashScreenAmount,
                                                ProcMath::clamp(0.65f + ev.splashIntensity * 0.35f, 0.0f, 1.0f));

                const float crownScale = ((p.cameraMode == CameraMode::ThirdPersonManta) ? 1.40f : 1.0f)
                                         * (0.75f + 0.45f * ev.splashIntensity);
                const QVector3D impactPos(p.pos.x(), waveY + 0.20f, p.pos.z());
                spawnSprayBurst(impactPos, QVector3D(p.vel.x() * 0.18f, 0.0f, p.vel.z() * 0.18f),
                                76, 7.2f * crownScale, 9.2f * crownScale, crownScale, 0.50f);
            }
        }

        p.colliding = hitEnv;
        maxImpactSpeeds[pi] = hitEnv ? preCollisionSpeeds[pi] : 0.0f;
    }

    // 4. Step underwater fauna, soaring seagulls & shoreline crabs, then resolve mutual collisions
    updateFaunaAgents(simDt);
    updateAnglerAgents(simDt);
    updateSeagullAgents(simDt);
    updateCrabAgents(simDt);

    resolveFaunaAndPlayerCollisions(maxImpactSpeeds);

    // 5. Sync avatars, diver skeletons, cameras, surface crossings & screen effects per player
    for (int pi = 0; pi < m_playerCount; ++pi) {
        auto& p = m_players[pi];
        const auto& in = inputs[pi];
        auto& ev = events[pi];

        updatePlayerAvatarAndCamera(pi, realDt, simDt, wishDirs[pi],
                                    in.moveForward, in.moveRight, isMovings[pi], in.sprint);

        if (p.colliding && !p.wasColliding) {
            ev.playerCollisionImpact = true;
            ev.collisionImpactSpeed = std::max(maxImpactSpeeds[pi], preCollisionSpeeds[pi] * 0.65f);
        }
        p.wasColliding = p.colliding;

        p.camWaterHeight = ProcMath::sampleWaterWaveHeight(p.camPos.x(), p.camPos.z(), m_time);
        const bool camAboveNow = (p.camPos.y() > p.camWaterHeight);
        if (camAboveNow != p.camAboveWater) {
            ev.cameraCrossedSurface = true;
            ev.cameraEnteredAir = camAboveNow;
            ev.splashIntensity = std::max(ev.splashIntensity,
                                          ProcMath::clamp(p.vel.length() / 20.0f, 0.45f, 1.0f));
            p.splashScreenAmount = std::max(p.splashScreenAmount, camAboveNow ? 0.94f : 0.88f);
            if (camAboveNow) {
                p.lensWetness = 1.0f;
            }
        }
        p.camAboveWater = camAboveNow;

        p.splashScreenAmount = std::max(0.0f, p.splashScreenAmount - realDt * 1.45f);
        if (p.camAboveWater) {
            p.lensWetness = std::max(0.0f, p.lensWetness - realDt * 0.22f);
        } else {
            p.lensWetness = std::max(0.0f, p.lensWetness - realDt * 3.50f);
        }

        const bool isSub   = (p.cameraMode == CameraMode::ThirdPersonBathyscaphe);
        const bool isDiver = isDiverCameraMode(pi);
        float targetFovOffset = 0.0f;
        if (p.isAirborne) {
            targetFovOffset = 2.5f - m_bulletTimeFactor * 5.5f;
        } else if (in.sprint && isMovings[pi] && !(in.moveForward < -0.05f && (isDiver || isSub))) {
            targetFovOffset = isSub ? 2.6f : (isDiver ? 3.2f : 4.5f);
        }
        p.dynamicFovOffset = ProcMath::mix(p.dynamicFovOffset, targetFovOffset, ProcMath::clamp(realDt * 5.0f, 0.0f, 1.0f));
    }

    refreshLureLights();
    updateParticles(simDt);
    updateAirSpray(simDt);
    updateDiverBubbles(simDt);

    return events;
}
