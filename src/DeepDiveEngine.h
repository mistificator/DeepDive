#pragma once
#include <QMatrix4x4>
#include <QVector3D>
#include <array>
#include <cstdint>
#include <random>
#include <vector>
#include "DiverAnimator.h"
#include "DiverModel.h"
#include "Noise.h"
#include "WorldGenerator.h"

enum class CameraMode {
    FirstPerson = 0,
    ThirdPersonFish = 1,
    ThirdPersonManta = 2,
    ThirdPersonBathyscaphe = 3,
    ThirdPersonDiverMale = 4,
    ThirdPersonDiverFemale = 5
};

enum class ThirdPersonView {
    Rear = 0,
    Front = 1,
    Side = 2,
    FarRear = 3
};

struct EngineInput {
    float yawDelta = 0.0f;
    float pitchDelta = 0.0f;
    float moveForward = 0.0f;
    float moveRight = 0.0f;
    float moveUp = 0.0f;
    bool sprint = false;
};

struct EngineStepEvents {
    bool playerCollisionImpact = false;
    float collisionImpactSpeed = 0.0f;
    bool whaleCalled = false;

    // Water/air transition events (for audio splashes, rumble, and 3D spray bursts)
    bool breachedSurface = false;
    bool splashedDown = false;
    bool cameraCrossedSurface = false;
    bool cameraEnteredAir = false;
    float splashIntensity = 0.0f;
};

struct BiomeVisuals {
    QVector3D waterShallow;
    QVector3D waterDeep;
    QVector3D sunColor;
    QVector3D carpetTint;
    QVector3D kelpTint;
    QVector3D sunDir;
    float vibrance = 1.0f;
    float fogScale = 1.0f;
};

class DeepDiveEngine {
public:
    static constexpr int MAX_PLAYERS         = 2;
    static constexpr int MAX_LURE_LIGHTS     = 8;
    static constexpr int MAX_SPRAY_PARTICLES = 384;
    static constexpr int MAX_DIVER_BUBBLES   = 360;

    DeepDiveEngine();
    ~DeepDiveEngine() = default;

    // World lifecycle & simulation step (dt is real frame delta time in seconds)
    void setWorld(WorldData&& world, uint32_t seed);
    EngineStepEvents update(float dt, const EngineInput& input);
    std::array<EngineStepEvents, MAX_PLAYERS> update(
        float dt, const std::array<EngineInput, MAX_PLAYERS>& inputs);

    // Local split-screen multiplayer control
    void setMultiplayerEnabled(bool enabled);
    bool isMultiplayer() const { return m_playerCount > 1; }
    int playerCount() const { return m_playerCount; }
    void reunitePlayers();

    // World & per-player gameplay actions
    void cycleBiome();
    void cycleCameraMode(int playerIdx = 0);
    void cycleThirdPersonView(int playerIdx = 0);
    void toggleHeadlight(int playerIdx = 0);
    void summonWhaleNearPlayer(int playerIdx = 0);

    // Shared world state for renderer, HUD, and audio
    const WorldData& world() const { return m_world; }
    const FaunaAgent& whale() const { return m_whale; }
    const std::array<QVector3D, MAX_LURE_LIGHTS>& lurePositions() const { return m_lurePositions; }
    int lureCount() const { return m_lureCount; }
    const std::vector<SprayGpuVertex>& sprayVertices() const { return m_sprayGpuVerts; }
    const std::vector<Particle>& diverBubbleParticles() const { return m_diverBubbleParticles; }

    uint32_t seed() const { return m_seed; }
    float simulationTime() const { return m_time; }
    float timeScale() const { return m_timeScale; }
    float bulletTimeFactor() const { return m_bulletTimeFactor; }

    // Per-player breaching, dual-medium & collision state
    bool isPlayerColliding(int playerIdx = 0) const { return playerState(playerIdx).colliding; }
    bool isPlayerAirborne(int playerIdx = 0) const { return playerState(playerIdx).isAirborne; }
    bool isCameraAboveWater(int playerIdx = 0) const { return playerState(playerIdx).camAboveWater; }
    float splashScreenAmount(int playerIdx = 0) const { return playerState(playerIdx).splashScreenAmount; }
    float lensWetness(int playerIdx = 0) const { return playerState(playerIdx).lensWetness; }
    float dynamicFovOffset(int playerIdx = 0) const { return playerState(playerIdx).dynamicFovOffset; }
    float waterHeightAtCamera(int playerIdx = 0) const { return playerState(playerIdx).camWaterHeight; }
    float surfaceAltitude(int playerIdx = 0) const;

    // Per-player camera mode, 3rd-person orbit view, avatar, diver skeleton & headlight state
    CameraMode cameraMode(int playerIdx = 0) const { return playerState(playerIdx).cameraMode; }
    const char* cameraModeName(int playerIdx = 0) const;
    ThirdPersonView thirdPersonView(int playerIdx = 0) const { return playerState(playerIdx).thirdPersonView; }
    const char* thirdPersonViewName(int playerIdx = 0) const;
    bool hasPlayerAvatar(int playerIdx = 0) const {
        return playerState(playerIdx).cameraMode != CameraMode::FirstPerson;
    }
    bool isDiverCameraMode(int playerIdx = 0) const {
        const CameraMode mode = playerState(playerIdx).cameraMode;
        return mode == CameraMode::ThirdPersonDiverMale
               || mode == CameraMode::ThirdPersonDiverFemale;
    }
    DiverGender activeDiverGender(int playerIdx = 0) const {
        return (playerState(playerIdx).cameraMode == CameraMode::ThirdPersonDiverFemale)
        ? DiverGender::Female
        : DiverGender::Male;
    }
    const FaunaAgent& playerAvatar(int playerIdx = 0) const { return playerState(playerIdx).avatar; }
    const DiverAnimator& diverAnimator(int playerIdx = 0) const { return playerState(playerIdx).diverAnimator; }
    const std::array<QMatrix4x4, DIVER_MAX_BONES>& diverSkinMatrices(int playerIdx = 0) const {
        return playerState(playerIdx).diverAnimator.skinMatrices();
    }

    bool isHeadlightEnabled(int playerIdx = 0) const { return playerState(playerIdx).headlightEnabled; }
    bool isHeadlightActive(int playerIdx = 0) const {
        const auto& p = playerState(playerIdx);
        return p.cameraMode == CameraMode::ThirdPersonBathyscaphe && p.headlightEnabled;
    }
    QVector3D headlightPosition(int playerIdx = 0) const { return playerState(playerIdx).headlightPos; }
    QVector3D headlightDirection(int playerIdx = 0) const { return playerState(playerIdx).headlightDir; }
    QVector3D headlightColor(int playerIdx = 0) const;

    QVector3D playerPosition(int playerIdx = 0) const { return playerState(playerIdx).pos; }
    QVector3D playerVelocity(int playerIdx = 0) const { return playerState(playerIdx).vel; }
    QVector3D cameraPosition(int playerIdx = 0) const { return playerState(playerIdx).camPos; }
    QVector3D cameraForward(int playerIdx = 0) const;
    QVector3D cameraRight(int playerIdx = 0) const;
    float cameraSpeed(int playerIdx = 0) const { return playerState(playerIdx).vel.length(); }
    float diveDepth(int playerIdx = 0) const;
    float radialDistance(int playerIdx = 0) const;

    // Multiplayer aura accent color: P1 (idx 0) = shimmering blue, P2 (idx 1) = shimmering green
    QVector3D playerAuraColor(int playerIdx) const;

    int paletteIndex() const { return m_paletteIndex; }
    int audioBiomeIndex() const { return (m_paletteIndex == 0) ? 0 : (m_paletteIndex - 1); }
    const char* biomeName() const;
    BiomeVisuals biomeVisuals() const;

    void enterPhotoMode();
    void exitPhotoMode();
    void updatePhotoCamera(float dt, const EngineInput& input);

private:
    enum class WhaleState {
        Cruising,
        AvoidingTurn
    };

    enum class CrabBehavior : uint8_t {
        Idle = 0,
        Scuttle = 1,
        Flee = 2
    };

    struct CrabRuntimeState {
        CrabBehavior behavior = CrabBehavior::Idle;
        float stateTimer = 1.0f;
        float sideSign = 1.0f;   // +1 / -1 lateral scuttle direction
        float walkBlend = 0.0f;  // [0..1] leg cycle amplitude encoded into FaunaAgent::type
        float currentSpeed = 0.0f;
    };

    struct WhaleColliderSphere {
        QVector3D center;
        float radius = 1.0f;
    };

    struct AirSprayParticle {
        QVector3D pos;
        QVector3D vel;
        float age = 0.0f;
        float lifetime = 1.0f;
        float baseSize = 0.4f;
        float drag = 0.45f;
        float gravityScale = 1.0f;
        bool isMist = false;
        bool active = false;
    };

    struct DiverBubble {
        QVector3D pos;
        QVector3D vel;
        float age = 0.0f;
        float lifetime = 3.2f;
        float baseSize = 0.05f;
        float wobblePhase = 0.0f;
        float wobbleFreq = 5.0f;
        float wobbleAmp = 0.16f;
        bool active = false;
    };

    struct PlayerState {
        bool colliding = false;
        bool wasColliding = false;

        // Breaching, airborne ballistics & screen wetness
        bool isAirborne = false;
        bool camAboveWater = false;
        float camWaterHeight = ProcMath::WATER_SURFACE_Y;
        float airborneTime = 0.0f;
        float airTrailTimer = 0.0f;
        float breachCooldown = 0.0f;
        float surfaceWakeTimer = 0.0f;
        float bulletTimeRealElapsed = 0.0f;
        float splashScreenAmount = 0.0f;
        float lensWetness = 0.0f;
        float dynamicFovOffset = 0.0f;

        // Camera mode, 3rd-person orbit rig, avatar & diver animator
        CameraMode cameraMode = CameraMode::FirstPerson;
        ThirdPersonView thirdPersonView = ThirdPersonView::Rear;
        float camOrbitYaw = 0.0f;
        float camDistMult = 1.0f;
        float camLiftY    = 0.44f;
        float camSideOff  = 0.0f;

        FaunaAgent avatar{};
        DiverAnimator diverAnimator;
        float diverYawRate = 0.0f;
        float diverBubbleAccum = 0.0f;
        bool wasDiverExhaling = false;

        bool headlightEnabled = true;
        QVector3D headlightPos{0.0f, -6.0f, 20.0f};
        QVector3D headlightDir{0.0f, 0.0f, -1.0f};

        QVector3D pos{0.0f, -6.0f, 20.0f};
        QVector3D vel{0.0f, 0.0f, 0.0f};
        QVector3D camPos{0.0f, -6.0f, 20.0f};
        float camArmDist = 0.0f;
        float yaw = 0.0f;
        float pitch = 0.06f;
    };

    static constexpr int WHALE_COLLIDER_COUNT = 7;

    int clampPlayerIndex(int idx) const {
        return (idx >= 0 && idx < MAX_PLAYERS) ? idx : 0;
    }
    const PlayerState& playerState(int idx) const { return m_players[clampPlayerIndex(idx)]; }
    PlayerState& playerState(int idx) { return m_players[clampPlayerIndex(idx)]; }

    QVector3D controlForward(int playerIdx) const;
    QVector3D controlRight(int playerIdx) const;
    const DiverSkeleton& activeDiverSkeleton(int playerIdx) const;
    void configurePlayerAvatar(int playerIdx, bool resetOrientation);
    float playerCollisionRadius(int playerIdx) const;
    float playerFloorMargin(int playerIdx) const;
    float playerSurfaceMargin(int playerIdx) const;
    float defaultCameraArmDist(int playerIdx) const;
    bool resolvePlayerEnvironmentCollision(int playerIdx, float surfaceMargin);
    void updatePlayerAvatarAndCamera(int playerIdx, float realDt, float simDt,
                                     const QVector3D& wishDir,
                                     float moveForward, float moveRight,
                                     bool moving, bool sprint);
    bool isCameraPointClear(const QVector3D& pt, float radius, bool allowAboveWater) const;
    void placePlayerNearPartner(int targetIdx, int anchorIdx);

    void spawnWhalePass(bool nearPlayer, int playerIdx = 0);
    float sampleWhaleClearance(float x, float z) const;
    float measureWhaleFreeDist(float x, float z, float yaw, float maxDist) const;
    QVector3D pickWhaleOpenWaypoint(const QVector3D& nearAnchor, float minDist, float maxDist) const;
    void updateWhaleNavigation(float dt, bool& whaleCalledOut);
    void refreshWhaleColliders();
    QVector3D computeWhaleAvoidanceForce(const QVector3D& pos, float agentRadius, float margin) const;

    void updateFaunaAgents(float dt);
    void updateAnglerAgents(float dt);
    void updateSeagullAgents(float dt);
    void updateCrabAgents(float dt);
    void resolveFaunaAndPlayerCollisions(std::array<float, MAX_PLAYERS>& maxPlayerImpactSpeeds);
    void refreshLureLights();
    QVector3D computeAnglerLureWorldPos(const FaunaAgent& a) const;
    void updateParticles(float dt);

    void spawnSprayBurst(const QVector3D& origin, const QVector3D& inheritedVel,
                         int count, float radialSpeed, float upSpeed,
                         float sizeScale, float mistRatio, float gravityScale = 1.0f);
    void updateAirSpray(float simDt);

    void spawnDiverBubble(const QVector3D& origin, const QVector3D& initialVel, float sizeScale);
    void updateDiverBubbles(float simDt);

    // World & shared simulation state
    WorldData m_world;
    uint32_t m_seed = 42u;
    int m_paletteIndex = 0; // 0 = Tropical Reef (Vibrant) by default
    float m_time = 0.0f;
    float m_timeScale = 1.0f;
    float m_bulletTimeFactor = 0.0f;

    // Shared diver reference skeletons (reused by both players)
    DiverSkeleton m_diverSkeletonMale{};
    DiverSkeleton m_diverSkeletonFemale{};

    // Players (index 0 = P1, index 1 = P2 when m_playerCount == 2)
    std::array<PlayerState, MAX_PLAYERS> m_players{};
    int m_playerCount = 1;

    std::array<QVector3D, MAX_LURE_LIGHTS> m_lurePositions{};
    int m_lureCount = 0;

    // 3D airborne spray / mist ring buffer
    std::array<AirSprayParticle, MAX_SPRAY_PARTICLES> m_sprayPool{};
    int m_sprayCursor = 0;
    std::vector<SprayGpuVertex> m_sprayGpuVerts;

    // Shared diver regulator breathing bubbles (visible to both players)
    std::array<DiverBubble, MAX_DIVER_BUBBLES> m_diverBubbles{};
    int m_diverBubbleCursor = 0;
    std::vector<Particle> m_diverBubbleParticles;

    // Autonomous humpback whale state & multi-sphere collider hull
    std::mt19937 m_rng;
    FaunaAgent m_whale;
    std::array<WhaleColliderSphere, WHALE_COLLIDER_COUNT> m_whaleColliders{};
    float m_whaleBroadRadius = 20.0f;

    QVector3D m_whaleWaypoint{0.0f, 20.5f, 0.0f};
    float m_whaleWaypointTimer = 0.0f;
    float m_whaleSongTimer = 7.0f;
    float m_whaleBlowTimer = 1.2f;

    WhaleState m_whaleState = WhaleState::Cruising;
    float m_whaleTurnDir = 1.0f;
    float m_whaleAvoidTimer = 0.0f;
    float m_whaleAvoidAccumYaw = 0.0f;
    float m_whaleCurrentYawRate = 0.0f;
    QVector3D m_whaleProgressAnchor{0.0f, 20.5f, 0.0f};
    float m_whaleProgressTimer = 0.0f;
    float m_whaleStuckAccum = 0.0f;

    bool m_whaleSurfacing = false;
    float m_whaleSurfaceCooldown = 8.0f;
    float m_whaleSurfaceTimer = 0.0f;
    float m_whaleSurfaceBlend = 0.0f;

    // Shoreline crab runtime AI states (1:1 with m_world.crabAgents)
    std::vector<CrabRuntimeState> m_crabStates;

    // Reusable scratch buffer for fish spatial hash (zero per-frame allocations)
    std::vector<int> m_fishHashNext;

    // Photo mode (detached free camera based on P1)
    bool      m_photoModeActive   = false;
    QVector3D m_savedPhotoCamPos;
    float     m_savedPhotoYaw     = 0.0f;
    float     m_savedPhotoPitch   = 0.0f;
};
