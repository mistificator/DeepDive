#include "DeepDiveRender.h"
#include "DeepDiveEngine.h"
#include "Noise.h"
#include <QOpenGLFunctions_4_0_Core>
#include <QVector2D>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>

namespace {
inline float distanceToAABB(const QVector3D& p, const QVector3D& bmin, const QVector3D& bmax) {
    const float cx = ProcMath::clamp(p.x(), bmin.x(), bmax.x());
    const float cy = ProcMath::clamp(p.y(), bmin.y(), bmax.y());
    const float cz = ProcMath::clamp(p.z(), bmin.z(), bmax.z());
    return (p - QVector3D(cx, cy, cz)).length();
}

inline FaunaGpuInstance packFaunaInstance(const FaunaAgent& a) {
    FaunaGpuInstance gpu;
    gpu.posScale  = QVector4D(a.pos.x(), a.pos.y(), a.pos.z(), a.scale);
    gpu.rotPhase  = QVector4D(a.yaw, a.phase, a.type, a.bank);
    gpu.pitchTint = QVector4D(a.pitch, a.tint.x(), a.tint.y(), a.tint.z());
    return gpu;
}

inline int updateLodWithHysteresis(int currentLod, float dist,
                                   const float* thresholds, int maxLod, float band) {
    while (currentLod < maxLod && dist > thresholds[currentLod] + band) {
        ++currentLod;
    }
    while (currentLod > 0 && dist < thresholds[currentLod - 1] - band) {
        --currentLod;
    }
    return currentLod;
}

inline uint8_t updateBinaryLod(uint8_t currentLod, float dist, float threshold, float band) {
    if (currentLod == 0 && dist > threshold + band) return 1;
    if (currentLod != 0 && dist < threshold - band) return 0;
    return currentLod;
}

inline float wrapParticleCoord(float val, float center, float span, float halfSpan) {
    float d = val - center;
    if (d > halfSpan || d < -halfSpan) {
        d = std::fmod(d + halfSpan, span);
        if (d < 0.0f) d += span;
        return center + d - halfSpan;
    }
    return val;
}

inline bool isTessellatedPropArchetype(int archetype) {
    switch (archetype) {
    case PROP_BOULDER_CHUNK:
    case PROP_CLIFF_CRAG:
    case PROP_KELP_COLUMN:
    case PROP_BARREL_SPONGE:
    case PROP_CORAL_BUSH:
    case PROP_TABLE_FAN:
    case PROP_ANEMONE_PEN:
        return true;
    case PROP_GROUND_CARPET:
    case PROP_CLIFF_GRASS:
    default:
        return false;
    }
}

// LOD transition thresholds for each of the 9 instanced prop archetypes (LOD0 -> LOD1 -> Cull)
struct PropLodConfig {
    float lod0Dist;
    float maxDist;
    float hysteresis;
    bool  castShadow;
    float shadowLod0Dist;
    float shadowMaxDist;
};

constexpr std::array<PropLodConfig, PROP_ARCHETYPE_COUNT> PROP_LOD_CFG = {{
    // PROP_BOULDER_CHUNK
    {225.0f, 420.0f, 10.0f, true,  105.0f, 155.0f},
    // PROP_CLIFF_CRAG
    {235.0f, 480.0f, 10.0f, true,  105.0f, 155.0f},
    // PROP_KELP_COLUMN
    {135.0f, 330.0f,  8.0f, true,   85.0f, 150.0f},
    // PROP_BARREL_SPONGE
    {115.0f, 225.0f,  8.0f, true,   60.0f,  95.0f},
    // PROP_GROUND_CARPET
    {100.0f, 195.0f,  8.0f, false,   0.0f,   0.0f},
    // PROP_CORAL_BUSH
    {125.0f, 240.0f,  8.0f, true,   65.0f, 105.0f},
    // PROP_TABLE_FAN
    {140.0f, 265.0f,  8.0f, true,   75.0f, 115.0f},
    // PROP_ANEMONE_PEN
    {120.0f, 230.0f,  8.0f, false,   0.0f,   0.0f},
    // PROP_CLIFF_GRASS
    {130.0f, 540.0f, 12.0f, false,   0.0f,   0.0f}
}};
} // namespace

// ============================================================================
// FRUSTUM CULLING
// ============================================================================

void FrustumPlanes::extractFromMatrix(const QMatrix4x4& m) {
    const QVector4D r0 = m.row(0);
    const QVector4D r1 = m.row(1);
    const QVector4D r2 = m.row(2);
    const QVector4D r3 = m.row(3);

    planes[0] = r3 + r0; // Left
    planes[1] = r3 - r0; // Right
    planes[2] = r3 + r1; // Bottom
    planes[3] = r3 - r1; // Top
    planes[4] = r3 + r2; // Near
    planes[5] = r3 - r2; // Far

    for (auto& pl : planes) {
        const float len = pl.toVector3D().length();
        if (len > 1e-6f) {
            pl /= len;
        }
    }
}

bool FrustumPlanes::intersectsSphere(const QVector3D& center, float radius) const {
    for (const auto& pl : planes) {
        const float dist = pl.x() * center.x() + pl.y() * center.y() + pl.z() * center.z() + pl.w();
        if (dist < -radius) {
            return false;
        }
    }
    return true;
}

void DeepDiveRender::clearScreen(float r, float g, float b) {
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

// ============================================================================
// BUFFER SETUP & WORLD UPLOAD
// ============================================================================

void DeepDiveRender::setupFaunaLodBuffers(FaunaLodBuffers& buf,
                                          const std::vector<FaunaVertex>& verts,
                                          const std::vector<uint32_t>& inds,
                                          size_t maxInstCount) {
    if (buf.vao == 0) {
        glGenVertexArrays(1, &buf.vao);
        glGenBuffers(1, &buf.vbo);
        glGenBuffers(1, &buf.ebo);
        glGenBuffers(1, &buf.instVbo);
    }

    buf.indexCount   = static_cast<GLsizei>(inds.size());
    buf.maxInstances = static_cast<GLsizei>(std::max<size_t>(1, maxInstCount));

    glBindVertexArray(buf.vao);

    glBindBuffer(GL_ARRAY_BUFFER, buf.vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(FaunaVertex),
                 verts.empty() ? nullptr : verts.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buf.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, inds.size() * sizeof(uint32_t),
                 inds.empty() ? nullptr : inds.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(FaunaVertex),
                          reinterpret_cast<void*>(offsetof(FaunaVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(FaunaVertex),
                          reinterpret_cast<void*>(offsetof(FaunaVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(FaunaVertex),
                          reinterpret_cast<void*>(offsetof(FaunaVertex, color)));

    glBindBuffer(GL_ARRAY_BUFFER, buf.instVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<size_t>(buf.maxInstances) * sizeof(FaunaGpuInstance),
                 nullptr, GL_DYNAMIC_DRAW);

    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(FaunaGpuInstance),
                          reinterpret_cast<void*>(offsetof(FaunaGpuInstance, posScale)));
    glVertexAttribDivisor(3, 1);

    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(FaunaGpuInstance),
                          reinterpret_cast<void*>(offsetof(FaunaGpuInstance, rotPhase)));
    glVertexAttribDivisor(4, 1);

    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(FaunaGpuInstance),
                          reinterpret_cast<void*>(offsetof(FaunaGpuInstance, pitchTint)));
    glVertexAttribDivisor(5, 1);

    glBindVertexArray(0);
}

void DeepDiveRender::deleteFaunaLodBuffers(FaunaLodBuffers& buf) {
    if (buf.vao) glDeleteVertexArrays(1, &buf.vao);
    if (buf.vbo) glDeleteBuffers(1, &buf.vbo);
    if (buf.ebo) glDeleteBuffers(1, &buf.ebo);
    if (buf.instVbo) glDeleteBuffers(1, &buf.instVbo);
    buf = {};
}

void DeepDiveRender::setupPropLodBuffers(PropLodBuffers& buf,
                                         const std::vector<EnvVertex>& verts,
                                         const std::vector<uint32_t>& inds,
                                         size_t initialMaxInst) {
    if (buf.vao == 0) {
        glGenVertexArrays(1, &buf.vao);
        glGenBuffers(1, &buf.vbo);
        glGenBuffers(1, &buf.ebo);
        glGenBuffers(1, &buf.instVbo);
    }

    buf.indexCount   = static_cast<GLsizei>(inds.size());
    buf.maxInstances = static_cast<GLsizei>(std::max<size_t>(64, initialMaxInst));

    glBindVertexArray(buf.vao);

    glBindBuffer(GL_ARRAY_BUFFER, buf.vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(EnvVertex),
                 verts.empty() ? nullptr : verts.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buf.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, inds.size() * sizeof(uint32_t),
                 inds.empty() ? nullptr : inds.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                          reinterpret_cast<void*>(offsetof(EnvVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                          reinterpret_cast<void*>(offsetof(EnvVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                          reinterpret_cast<void*>(offsetof(EnvVertex, color)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                          reinterpret_cast<void*>(offsetof(EnvVertex, param)));

    glBindBuffer(GL_ARRAY_BUFFER, buf.instVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<size_t>(buf.maxInstances) * sizeof(PropGpuInstance),
                 nullptr, GL_DYNAMIC_DRAW);

    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(PropGpuInstance),
                          reinterpret_cast<void*>(offsetof(PropGpuInstance, posScaleXZ)));
    glVertexAttribDivisor(4, 1);

    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(PropGpuInstance),
                          reinterpret_cast<void*>(offsetof(PropGpuInstance, rotScaleY)));
    glVertexAttribDivisor(5, 1);

    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(PropGpuInstance),
                          reinterpret_cast<void*>(offsetof(PropGpuInstance, tintFlags)));
    glVertexAttribDivisor(6, 1);

    glBindVertexArray(0);
}

void DeepDiveRender::ensurePropInstCapacity(PropLodBuffers& buf, size_t needed) {
    if (needed <= static_cast<size_t>(buf.maxInstances)) return;
    const size_t newCap = std::max(needed + needed / 2, static_cast<size_t>(512));
    buf.maxInstances = static_cast<GLsizei>(newCap);
    glBindBuffer(GL_ARRAY_BUFFER, buf.instVbo);
    glBufferData(GL_ARRAY_BUFFER, newCap * sizeof(PropGpuInstance), nullptr, GL_DYNAMIC_DRAW);
}

void DeepDiveRender::deletePropLodBuffers(PropLodBuffers& buf) {
    if (buf.vao) glDeleteVertexArrays(1, &buf.vao);
    if (buf.vbo) glDeleteBuffers(1, &buf.vbo);
    if (buf.ebo) glDeleteBuffers(1, &buf.ebo);
    if (buf.instVbo) glDeleteBuffers(1, &buf.instVbo);
    buf = {};
}

void DeepDiveRender::uploadWorld(const WorldData& world) {
    for (int v = 0; v < MAX_VIEWS; ++v) {
        auto& vs = m_viewStates[v];
        vs.chunkLodStates.assign(world.chunks.size(), ChunkLodState{});
        vs.fishLodState.assign(world.fishAgents.size(), 0);
        vs.mantaLodState.assign(world.mantaAgents.size(), 0);
        vs.anglerLodState.assign(world.anglerAgents.size(), 0);
        vs.seagullLodState.assign(world.seagullAgents.size(), 0);
        vs.crabLodState.assign(world.crabAgents.size(), 0);
        vs.whaleLodState = 0;
    }

    auto setupEnvVAO = [&](GLuint vao, GLuint vbo, GLuint ebo,
                           const std::vector<EnvVertex>& verts,
                           const std::vector<uint32_t>& inds) {
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(EnvVertex),
                     verts.empty() ? nullptr : verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, inds.size() * sizeof(uint32_t),
                     inds.empty() ? nullptr : inds.data(), GL_STATIC_DRAW);

        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                              reinterpret_cast<void*>(offsetof(EnvVertex, pos)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                              reinterpret_cast<void*>(offsetof(EnvVertex, normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                              reinterpret_cast<void*>(offsetof(EnvVertex, color)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(EnvVertex),
                              reinterpret_cast<void*>(offsetof(EnvVertex, param)));
    };

    setupEnvVAO(m_terrainVAO, m_terrainVBO, m_terrainEBO,
                world.terrainVertices, world.terrainIndices);
    setupEnvVAO(m_propVAO, m_propVBO, m_propEBO,
                world.propVertices, world.propIndices);

    for (int a = 0; a < PROP_ARCHETYPE_COUNT; ++a) {
        const auto& proto = world.propPrototypes[a];
        setupPropLodBuffers(m_propLod0[a], proto.lod0Verts, proto.lod0Inds, 2048);
        setupPropLodBuffers(m_propLod1[a], proto.lod1Verts, proto.lod1Inds, 4096);
        m_visPropsLod0[a].reserve(2048);
        m_visPropsLod1[a].reserve(4096);
    }

    // Reserve +MAX_VIEWS slots in fish, manta & bathyscaphe buffers for both players' avatars
    setupFaunaLodBuffers(m_fishLod0,        world.fishLod0Verts,        world.fishLod0Inds,        world.fishAgents.size() + MAX_VIEWS);
    setupFaunaLodBuffers(m_fishLod1,        world.fishLod1Verts,        world.fishLod1Inds,        world.fishAgents.size());
    setupFaunaLodBuffers(m_mantaLod0,       world.mantaLod0Verts,       world.mantaLod0Inds,       world.mantaAgents.size() + MAX_VIEWS);
    setupFaunaLodBuffers(m_mantaLod1,       world.mantaLod1Verts,       world.mantaLod1Inds,       world.mantaAgents.size());
    setupFaunaLodBuffers(m_whaleLod0,       world.whaleLod0Verts,       world.whaleLod0Inds,       1);
    setupFaunaLodBuffers(m_whaleLod1,       world.whaleLod1Verts,       world.whaleLod1Inds,       1);
    setupFaunaLodBuffers(m_anglerLod0,      world.anglerLod0Verts,      world.anglerLod0Inds,      world.anglerAgents.size());
    setupFaunaLodBuffers(m_anglerLod1,      world.anglerLod1Verts,      world.anglerLod1Inds,      world.anglerAgents.size());
    setupFaunaLodBuffers(m_seagullLod0,     world.seagullLod0Verts,     world.seagullLod0Inds,     world.seagullAgents.size());
    setupFaunaLodBuffers(m_seagullLod1,     world.seagullLod1Verts,     world.seagullLod1Inds,     world.seagullAgents.size());
    setupFaunaLodBuffers(m_bathyscapheLod0, world.bathyscapheLod0Verts, world.bathyscapheLod0Inds, MAX_VIEWS);
    setupFaunaLodBuffers(m_bathyscapheLod1, world.bathyscapheLod1Verts, world.bathyscapheLod1Inds, MAX_VIEWS);
    setupFaunaLodBuffers(m_crabLod0,        world.crabLod0Verts,        world.crabLod0Inds,        world.crabAgents.size());
    setupFaunaLodBuffers(m_crabLod1,        world.crabLod1Verts,        world.crabLod1Inds,        world.crabAgents.size());

    m_visFishLod0.reserve(world.fishAgents.size() + MAX_VIEWS);
    m_visFishLod1.reserve(world.fishAgents.size());
    m_visMantaLod0.reserve(world.mantaAgents.size() + MAX_VIEWS);
    m_visMantaLod1.reserve(world.mantaAgents.size());
    m_visWhaleLod0.reserve(1);
    m_visWhaleLod1.reserve(1);
    m_visAnglerLod0.reserve(world.anglerAgents.size());
    m_visAnglerLod1.reserve(world.anglerAgents.size());
    m_visSeagullLod0.reserve(world.seagullAgents.size());
    m_visSeagullLod1.reserve(world.seagullAgents.size());
    m_visBathyscapheLod0.reserve(MAX_VIEWS);
    m_visCrabLod0.reserve(world.crabAgents.size());
    m_visCrabLod1.reserve(world.crabAgents.size());

    m_rayIndexCount    = static_cast<GLsizei>(world.godRayMeshInds.size());
    m_rayInstanceCount = static_cast<GLsizei>(world.godRayInstances.size());

    glBindVertexArray(m_rayVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_rayVBO);
    glBufferData(GL_ARRAY_BUFFER,
                 world.godRayMeshVerts.size() * sizeof(QVector3D),
                 world.godRayMeshVerts.empty() ? nullptr : world.godRayMeshVerts.data(),
                 GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_rayEBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 world.godRayMeshInds.size() * sizeof(uint32_t),
                 world.godRayMeshInds.empty() ? nullptr : world.godRayMeshInds.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(QVector3D), nullptr);

    glBindBuffer(GL_ARRAY_BUFFER, m_rayInstVBO);
    glBufferData(GL_ARRAY_BUFFER,
                 world.godRayInstances.size() * sizeof(GodRayInstance),
                 world.godRayInstances.empty() ? nullptr : world.godRayInstances.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(GodRayInstance),
                          reinterpret_cast<void*>(offsetof(GodRayInstance, topCenterRTop)));
    glVertexAttribDivisor(1, 1);

    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GodRayInstance),
                          reinterpret_cast<void*>(offsetof(GodRayInstance, botCenterRBot)));
    glVertexAttribDivisor(2, 1);

    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(GodRayInstance),
                          reinterpret_cast<void*>(offsetof(GodRayInstance, rayParams)));
    glVertexAttribDivisor(3, 1);

    const size_t totalParticleCap = world.particles.size()
                                    + static_cast<size_t>(DeepDiveEngine::MAX_DIVER_BUBBLES);
    glBindVertexArray(m_particleVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_particleVBO);
    glBufferData(GL_ARRAY_BUFFER,
                 std::max<size_t>(1, totalParticleCap) * sizeof(Particle),
                 nullptr,
                 GL_DYNAMIC_DRAW);
    if (!world.particles.empty()) {
        glBufferSubData(GL_ARRAY_BUFFER, 0,
                        world.particles.size() * sizeof(Particle),
                        world.particles.data());
    }
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Particle),
                          reinterpret_cast<void*>(offsetof(Particle, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(Particle),
                          reinterpret_cast<void*>(offsetof(Particle, colorSize)));
    glBindVertexArray(0);
}

// ============================================================================
// RUNTIME TOGGLES
// ============================================================================

void DeepDiveRender::togglePostProcess() {
    m_postProcessEnabled = !m_postProcessEnabled;
}

void DeepDiveRender::toggleShadows() {
    m_shadowsEnabled = !m_shadowsEnabled;
}

void DeepDiveRender::toggleWireframe() {
    m_wireframeMode = !m_wireframeMode;
}

void DeepDiveRender::toggleTessellation() {
    if (m_tessSupported) {
        m_tessEnabled = !m_tessEnabled;
    }
}

// ============================================================================
// CULLING & INSTANCED BATCHING
// ============================================================================

void DeepDiveRender::gatherAndUploadInstProps(const WorldData& world,
                                              const std::vector<std::pair<int, float>>& chunks,
                                              int viewIdx,
                                              bool forShadow) {
    auto& viewState = m_viewStates[std::clamp(viewIdx, 0, MAX_VIEWS - 1)];

    for (int a = 0; a < PROP_ARCHETYPE_COUNT; ++a) {
        m_visPropsLod0[a].clear();
        m_visPropsLod1[a].clear();
    }

    for (const auto& [idx, d] : chunks) {
        const auto& chunk = world.chunks[idx];
        ChunkLodState& st = viewState.chunkLodStates[idx];

        for (int a = 0; a < PROP_ARCHETYPE_COUNT; ++a) {
            const auto& src = chunk.propInstances[a];
            if (src.empty()) continue;

            const auto& cfg = PROP_LOD_CFG[a];
            int lod = 2;

            if (forShadow) {
                if (!cfg.castShadow || d > cfg.shadowMaxDist) continue;
                lod = (d < cfg.shadowLod0Dist) ? 0 : 1;
            } else {
                const float thresh[2] = {cfg.lod0Dist, cfg.maxDist};
                st.propLod[a] = updateLodWithHysteresis(st.propLod[a], d, thresh, 2, cfg.hysteresis);
                lod = st.propLod[a];
            }

            if (lod == 0) {
                m_visPropsLod0[a].insert(m_visPropsLod0[a].end(), src.begin(), src.end());
            } else if (lod == 1) {
                m_visPropsLod1[a].insert(m_visPropsLod1[a].end(), src.begin(), src.end());
            }
        }
    }

    auto uploadBatch = [&](PropLodBuffers& buf, const std::vector<PropGpuInstance>& list) {
        if (list.empty() || buf.instVbo == 0) return;
        ensurePropInstCapacity(buf, list.size());
        glBindBuffer(GL_ARRAY_BUFFER, buf.instVbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, list.size() * sizeof(PropGpuInstance), list.data());
    };

    for (int a = 0; a < PROP_ARCHETYPE_COUNT; ++a) {
        uploadBatch(m_propLod0[a], m_visPropsLod0[a]);
        uploadBatch(m_propLod1[a], m_visPropsLod1[a]);
    }
}

void DeepDiveRender::drawInstPropOne(const PropLodBuffers& buf,
                                     size_t count,
                                     GLenum primitiveMode,
                                     bool countTris) {
    if (count == 0 || buf.indexCount == 0) return;
    const GLsizei clamped = static_cast<GLsizei>(std::min(count, static_cast<size_t>(buf.maxInstances)));
    glBindVertexArray(buf.vao);
    glDrawElementsInstanced(primitiveMode, buf.indexCount, GL_UNSIGNED_INT, nullptr, clamped);
    if (countTris) {
        m_stats.drawnTriangles += (buf.indexCount / 3) * clamped;
        m_stats.visibleInstProps += clamped;
    }
}

void DeepDiveRender::drawInstPropBatches(bool forShadow, bool countTris, bool skipTessProps) {
    for (int a = 0; a < PROP_ARCHETYPE_COUNT; ++a) {
        if (forShadow && !PROP_LOD_CFG[a].castShadow) continue;
        if (!(skipTessProps && isTessellatedPropArchetype(a))) {
            drawInstPropOne(m_propLod0[a], m_visPropsLod0[a].size(), GL_TRIANGLES, countTris);
        }
        drawInstPropOne(m_propLod1[a], m_visPropsLod1[a].size(), GL_TRIANGLES, countTris);
    }
}

void DeepDiveRender::cullAndUploadFauna(const DeepDiveEngine& engine,
                                        const FrustumPlanes& frustum,
                                        int viewerIdx,
                                        bool accumulateStats) {
    auto& vs = m_viewStates[std::clamp(viewerIdx, 0, MAX_VIEWS - 1)];
    const WorldData& world = engine.world();
    const QVector3D camPos = engine.cameraPosition(viewerIdx);
    const FaunaAgent& whale = engine.whale();

    m_visFishLod0.clear();
    m_visFishLod1.clear();
    m_visMantaLod0.clear();
    m_visMantaLod1.clear();
    m_visWhaleLod0.clear();
    m_visWhaleLod1.clear();
    m_visAnglerLod0.clear();
    m_visAnglerLod1.clear();
    m_visSeagullLod0.clear();
    m_visSeagullLod1.clear();
    m_visBathyscapheLod0.clear();
    m_visCrabLod0.clear();
    m_visCrabLod1.clear();

    const bool camAboveWater = engine.isCameraAboveWater(viewerIdx);

    constexpr float FISH_LOD0_DIST    = 115.0f;
    constexpr float FISH_MAX_DIST     = 240.0f;
    constexpr float MANTA_LOD0_DIST   = 200.0f;
    constexpr float MANTA_MAX_DIST    = 350.0f;
    constexpr float WHALE_LOD0_DIST   = 330.0f;
    const float     whaleMaxDist      = camAboveWater ? 900.0f : 460.0f;
    constexpr float ANGLER_LOD0_DIST  = 165.0f;
    constexpr float ANGLER_MAX_DIST   = 310.0f;
    constexpr float SEAGULL_LOD0_DIST = 165.0f;
    const float     seagullMaxDist    = camAboveWater ? 950.0f : 450.0f;
    constexpr float CRAB_LOD0_DIST    = 48.0f;
    const float     crabMaxDist       = camAboveWater ? 150.0f : 115.0f;

    for (size_t i = 0; i < world.fishAgents.size(); ++i) {
        const auto& f = world.fishAgents[i];
        const float dist = (f.pos - camPos).length();
        if (dist > FISH_MAX_DIST) continue;
        if (!frustum.intersectsSphere(f.pos, f.boundingRadius * 1.4f)) continue;

        uint8_t& st = vs.fishLodState[i];
        st = updateBinaryLod(st, dist, FISH_LOD0_DIST, 6.0f);
        if (st == 0) m_visFishLod0.push_back(packFaunaInstance(f));
        else         m_visFishLod1.push_back(packFaunaInstance(f));
    }

    for (size_t i = 0; i < world.mantaAgents.size(); ++i) {
        const auto& m = world.mantaAgents[i];
        const float dist = (m.pos - camPos).length();
        if (dist > MANTA_MAX_DIST) continue;
        if (!frustum.intersectsSphere(m.pos, m.boundingRadius * 1.6f)) continue;

        uint8_t& st = vs.mantaLodState[i];
        st = updateBinaryLod(st, dist, MANTA_LOD0_DIST, 8.0f);
        if (st == 0) m_visMantaLod0.push_back(packFaunaInstance(m));
        else         m_visMantaLod1.push_back(packFaunaInstance(m));
    }

    {
        const float whaleDist = (whale.pos - camPos).length();
        if (whaleDist <= whaleMaxDist && frustum.intersectsSphere(whale.pos, whale.boundingRadius * 1.25f)) {
            vs.whaleLodState = updateBinaryLod(vs.whaleLodState, whaleDist, WHALE_LOD0_DIST, 12.0f);
            if (vs.whaleLodState == 0) m_visWhaleLod0.push_back(packFaunaInstance(whale));
            else                       m_visWhaleLod1.push_back(packFaunaInstance(whale));
        }
    }

    for (size_t i = 0; i < world.anglerAgents.size(); ++i) {
        const auto& a = world.anglerAgents[i];
        const float dist = (a.pos - camPos).length();
        if (dist > ANGLER_MAX_DIST) continue;
        if (!frustum.intersectsSphere(a.pos, a.boundingRadius * 2.0f)) continue;

        uint8_t& st = vs.anglerLodState[i];
        st = updateBinaryLod(st, dist, ANGLER_LOD0_DIST, 8.0f);
        if (st == 0) m_visAnglerLod0.push_back(packFaunaInstance(a));
        else         m_visAnglerLod1.push_back(packFaunaInstance(a));
    }

    for (size_t i = 0; i < world.seagullAgents.size(); ++i) {
        const auto& g = world.seagullAgents[i];
        const float dist = (g.pos - camPos).length();
        if (dist > seagullMaxDist) continue;
        if (!frustum.intersectsSphere(g.pos, g.boundingRadius * 1.8f)) continue;

        uint8_t& st = vs.seagullLodState[i];
        st = updateBinaryLod(st, dist, SEAGULL_LOD0_DIST, 10.0f);
        if (st == 0) m_visSeagullLod0.push_back(packFaunaInstance(g));
        else         m_visSeagullLod1.push_back(packFaunaInstance(g));
    }

    for (size_t i = 0; i < world.crabAgents.size(); ++i) {
        const auto& c = world.crabAgents[i];
        const float dist = (c.pos - camPos).length();
        if (dist > crabMaxDist) continue;
        if (!frustum.intersectsSphere(c.pos, c.boundingRadius * 2.2f)) continue;

        uint8_t& st = vs.crabLodState[i];
        st = updateBinaryLod(st, dist, CRAB_LOD0_DIST, 4.0f);
        if (st == 0) m_visCrabLod0.push_back(packFaunaInstance(c));
        else         m_visCrabLod1.push_back(packFaunaInstance(c));
    }

    // Append every active player's third-person fauna/bathyscaphe avatar at full LOD0
    // (skeletal scuba divers are rendered in their dedicated skinned pass)
    for (int pi = 0; pi < engine.playerCount(); ++pi) {
        if (!engine.hasPlayerAvatar(pi) || engine.isDiverCameraMode(pi)) continue;
        const FaunaAgent& av = engine.playerAvatar(pi);
        if (!frustum.intersectsSphere(av.pos, av.boundingRadius * 1.6f)) continue;

        const CameraMode mode = engine.cameraMode(pi);
        if (mode == CameraMode::ThirdPersonFish) {
            m_visFishLod0.push_back(packFaunaInstance(av));
        } else if (mode == CameraMode::ThirdPersonManta) {
            m_visMantaLod0.push_back(packFaunaInstance(av));
        } else if (mode == CameraMode::ThirdPersonBathyscaphe) {
            m_visBathyscapheLod0.push_back(packFaunaInstance(av));
        }
    }

    auto upload = [&](FaunaLodBuffers& buf, const std::vector<FaunaGpuInstance>& list) {
        if (list.empty() || buf.instVbo == 0) return;
        const size_t count = std::min(list.size(), static_cast<size_t>(buf.maxInstances));
        glBindBuffer(GL_ARRAY_BUFFER, buf.instVbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, count * sizeof(FaunaGpuInstance), list.data());
    };

    upload(m_fishLod0,        m_visFishLod0);
    upload(m_fishLod1,        m_visFishLod1);
    upload(m_mantaLod0,       m_visMantaLod0);
    upload(m_mantaLod1,       m_visMantaLod1);
    upload(m_whaleLod0,       m_visWhaleLod0);
    upload(m_whaleLod1,       m_visWhaleLod1);
    upload(m_anglerLod0,      m_visAnglerLod0);
    upload(m_anglerLod1,      m_visAnglerLod1);
    upload(m_seagullLod0,     m_visSeagullLod0);
    upload(m_seagullLod1,     m_visSeagullLod1);
    upload(m_bathyscapheLod0, m_visBathyscapheLod0);
    upload(m_bathyscapheLod1, m_visBathyscapheLod0);
    upload(m_crabLod0,        m_visCrabLod0);
    upload(m_crabLod1,        m_visCrabLod1);

    if (accumulateStats) {
        m_stats.visibleFishLod0  += static_cast<int>(m_visFishLod0.size());
        m_stats.visibleFishLod1  += static_cast<int>(m_visFishLod1.size());
        m_stats.visibleMantaLod0 += static_cast<int>(m_visMantaLod0.size());
        m_stats.visibleMantaLod1 += static_cast<int>(m_visMantaLod1.size());
        m_stats.visibleAnglers   += static_cast<int>(m_visAnglerLod0.size() + m_visAnglerLod1.size());
        m_stats.visibleSeagulls  += static_cast<int>(m_visSeagullLod0.size() + m_visSeagullLod1.size());
        m_stats.visibleCrabs     += static_cast<int>(m_visCrabLod0.size() + m_visCrabLod1.size());
    }
}

// ============================================================================
// MULTIPLAYER PARTNER AURA (VISIBLE ONLY TO THE OTHER PLAYER)
// ============================================================================

void DeepDiveRender::renderPartnerAura(const DeepDiveEngine& engine,
                                       int viewerIdx,
                                       const QMatrix4x4& viewProj,
                                       const FrustumPlanes& camFrustum,
                                       int viewW, int viewH,
                                       float zFar) {
    if (!engine.isMultiplayer()) return;

    const int otherIdx = 1 - viewerIdx;
    const QVector3D camPos    = engine.cameraPosition(viewerIdx);
    const QVector3D otherPos  = engine.playerPosition(otherIdx);
    const float simTime       = engine.simulationTime();
    const float fogScale      = engine.biomeVisuals().fogScale;
    const int camAboveInt     = engine.isCameraAboveWater(viewerIdx) ? 1 : 0;
    const CameraMode otherMode = engine.cameraMode(otherIdx);

    // P1 (otherIdx == 0) has a shimmering blue aura (visible only to P2);
    // P2 (otherIdx == 1) has a shimmering green aura (visible only to P1).
    const QVector3D auraColor = engine.playerAuraColor(otherIdx);
    const QVector3D auraShimmerColor = (otherIdx == 0)
                                           ? QVector3D(0.32f, 0.92f, 1.00f)
                                           : QVector3D(0.46f, 1.00f, 0.78f);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_rockTex);

    if (otherMode == CameraMode::FirstPerson) {
        if (m_auraSphereVAO == 0 || m_auraSphereIndexCount == 0) return;

        const float dist = (otherPos - camPos).length();
        const float sphereRadius = 1.15f + std::clamp(dist * 0.0045f, 0.0f, 1.35f);

        const QVector3D vel = engine.playerVelocity(otherIdx);
        const float speed = vel.length();
        const QVector3D velAxis = (speed > 0.25f) ? (vel / speed) : QVector3D(0.0f, 0.0f, 1.0f);
        const float stretch = std::clamp(speed / 28.0f, 0.0f, 0.55f);

        const float cullR = sphereRadius * (1.0f + stretch) * 1.15f;
        if (!camFrustum.intersectsSphere(otherPos, cullR)) return;

        glDisable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);

        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_sceneDepthTex);

        m_auraWispShader.bind();
        m_auraWispShader.setUniformValue("uRockTex", 0);
        m_auraWispShader.setUniformValue("uSceneDepthTex", 1);
        m_auraWispShader.setUniformValue("uViewProj", viewProj);
        m_auraWispShader.setUniformValue("uInvResolution", QVector2D(1.0f / viewW, 1.0f / viewH));
        m_auraWispShader.setUniformValue("uCamPos", camPos);
        m_auraWispShader.setUniformValue("uCenter", otherPos);
        m_auraWispShader.setUniformValue("uRadius", sphereRadius);
        m_auraWispShader.setUniformValue("uVelAxis", velAxis);
        m_auraWispShader.setUniformValue("uStretch", stretch);
        m_auraWispShader.setUniformValue("uAuraColor", auraColor);
        m_auraWispShader.setUniformValue("uAuraShimmerColor", auraShimmerColor);
        m_auraWispShader.setUniformValue("uTime", simTime);
        m_auraWispShader.setUniformValue("uFogScale", fogScale);
        m_auraWispShader.setUniformValue("uFarPlane", zFar);
        m_auraWispShader.setUniformValue("uCamAboveWater", camAboveInt);

        glBindVertexArray(m_auraSphereVAO);
        glDrawElements(GL_TRIANGLES, m_auraSphereIndexCount, GL_UNSIGNED_INT, nullptr);
        m_stats.drawnTriangles += static_cast<int>(m_auraSphereIndexCount / 3);

        glDisable(GL_CULL_FACE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        return;
    }

    // 3rd-person partner avatar: shimmering silhouette aura shell hugging the 3D model
    const FaunaAgent& av = engine.playerAvatar(otherIdx);
    const float cullR = std::max(av.boundingRadius * 2.2f, 3.0f);
    if (!camFrustum.intersectsSphere(otherPos, cullR)) return;

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);

    if (engine.isDiverCameraMode(otherIdx)) {
        const DiverMeshBuffers& diverBuf =
            (engine.activeDiverGender(otherIdx) == DiverGender::Female) ? m_diverFemaleBuf : m_diverMaleBuf;
        if (diverBuf.vao != 0 && diverBuf.indexCount > 0) {
            m_diverAuraShader.bind();
            m_diverAuraShader.setUniformValue("uRockTex", 0);
            m_diverAuraShader.setUniformValue("uViewProj", viewProj);
            m_diverAuraShader.setUniformValue("uCamPos", camPos);
            m_diverAuraShader.setUniformValue("uAuraExpand", 0.028f);
            m_diverAuraShader.setUniformValue("uAuraColor", auraColor);
            m_diverAuraShader.setUniformValue("uAuraShimmerColor", auraShimmerColor);
            m_diverAuraShader.setUniformValue("uTime", simTime);
            m_diverAuraShader.setUniformValue("uFogScale", fogScale);
            m_diverAuraShader.setUniformValue("uCamAboveWater", camAboveInt);
            m_diverAuraShader.setUniformValueArray("uBones", engine.diverSkinMatrices(otherIdx).data(), DIVER_MAX_BONES);

            glBindVertexArray(diverBuf.vao);
            glDrawElements(GL_TRIANGLES, diverBuf.indexCount, GL_UNSIGNED_INT, nullptr);
            m_stats.drawnTriangles += static_cast<int>(diverBuf.indexCount / 3);
        }
    } else {
        const FaunaLodBuffers* buf = nullptr;
        float baseExpand = 0.035f;
        if (otherMode == CameraMode::ThirdPersonFish) {
            buf = &m_fishLod0;
            baseExpand = 0.032f;
        } else if (otherMode == CameraMode::ThirdPersonManta) {
            buf = &m_mantaLod0;
            baseExpand = 0.045f;
        } else if (otherMode == CameraMode::ThirdPersonBathyscaphe) {
            buf = &m_bathyscapheLod0;
            baseExpand = 0.040f;
        }

        if (buf && buf->vao != 0 && buf->indexCount > 0) {
            const FaunaGpuInstance inst = packFaunaInstance(av);
            m_faunaAuraShader.bind();
            m_faunaAuraShader.setUniformValue("uRockTex", 0);
            m_faunaAuraShader.setUniformValue("uViewProj", viewProj);
            m_faunaAuraShader.setUniformValue("uCamPos", camPos);
            m_faunaAuraShader.setUniformValue("uTime", simTime);
            m_faunaAuraShader.setUniformValue("uAuraExpand", baseExpand);
            m_faunaAuraShader.setUniformValue("uInstPosScale", inst.posScale);
            m_faunaAuraShader.setUniformValue("uInstRotPhase", inst.rotPhase);
            m_faunaAuraShader.setUniformValue("uInstPitchTint", inst.pitchTint);
            m_faunaAuraShader.setUniformValue("uAuraColor", auraColor);
            m_faunaAuraShader.setUniformValue("uAuraShimmerColor", auraShimmerColor);
            m_faunaAuraShader.setUniformValue("uFogScale", fogScale);
            m_faunaAuraShader.setUniformValue("uCamAboveWater", camAboveInt);

            glBindVertexArray(buf->vao);
            glDrawElements(GL_TRIANGLES, buf->indexCount, GL_UNSIGNED_INT, nullptr);
            m_stats.drawnTriangles += static_cast<int>(buf->indexCount / 3);
        }
    }

    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

// ============================================================================
// MAIN RENDER ENTRYPOINT (SINGLE VIEW OR HORIZONTAL SPLIT-SCREEN)
// ============================================================================

void DeepDiveRender::render(const DeepDiveEngine& engine,
                            int physW, int physH,
                            GLuint targetFramebuffer,
                            bool forceSingleView) {
    physW = std::max(64, physW);
    physH = std::max(64, physH);

    const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    float realAdaptDt = 0.016f;
    if (m_lastAdaptTimeNs > 0) {
        realAdaptDt = std::clamp(static_cast<float>(nowNs - m_lastAdaptTimeNs) * 1e-9f, 0.001f, 0.1f);
    }
    m_lastAdaptTimeNs = nowNs;

    m_stats = {};
    m_stats.totalChunks = static_cast<int>(engine.world().chunks.size());

    const bool isSplitScreen = (!forceSingleView && engine.isMultiplayer());

    if (!isSplitScreen) {
        resizePostProcessBuffers(physW, physH);
        renderView(engine, 0, physW, physH, 0, 0, physW, physH,
                   targetFramebuffer, false, realAdaptDt);
        return;
    }

    // Horizontal split-screen: P1 on top half, P2 on bottom half, crisp divider between
    const int baseDivider = (physH >= 1400) ? 4 : 2;
    const int halfH       = std::max(64, (physH - baseDivider) / 2);
    const int topY        = physH - halfH;
    const int dividerH    = std::max(0, topY - halfH);

    resizePostProcessBuffers(physW, halfH);

    // Top half: Player 1
    renderView(engine, 0, physW, halfH, 0, topY, physW, halfH,
               targetFramebuffer, true, realAdaptDt);

    // Bottom half: Player 2
    renderView(engine, 1, physW, halfH, 0, 0, physW, halfH,
               targetFramebuffer, true, realAdaptDt);

    // Horizontal split divider strip
    if (dividerH > 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, targetFramebuffer);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, halfH, physW, dividerH);
        glClearColor(0.05f, 0.22f, 0.30f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
    }
}

// ============================================================================
// PER-PLAYER VIEW RENDER PIPELINE
// ============================================================================

void DeepDiveRender::renderView(const DeepDiveEngine& engine,
                                int viewerIdx,
                                int viewW, int viewH,
                                int dstX, int dstY, int dstW, int dstH,
                                GLuint targetFramebuffer,
                                bool isSplitScreen,
                                float realAdaptDt) {
    auto& viewState = m_viewStates[std::clamp(viewerIdx, 0, MAX_VIEWS - 1)];

    const WorldData& world     = engine.world();
    const BiomeVisuals visuals = engine.biomeVisuals();
    const QVector3D camPos     = engine.cameraPosition(viewerIdx);
    const QVector3D camForward = engine.cameraForward(viewerIdx);
    const FaunaAgent& whale    = engine.whale();
    const float simTime        = engine.simulationTime();
    const int lureCount        = engine.lureCount();
    const auto& lurePositions  = engine.lurePositions();
    const bool camAboveWater   = engine.isCameraAboveWater(viewerIdx);
    const int camAboveInt      = camAboveWater ? 1 : 0;

    // Prefer viewer's bathyscaphe headlight; otherwise show partner's active beam if present
    int lightOwner = viewerIdx;
    if (!engine.isHeadlightActive(viewerIdx) && engine.isMultiplayer()) {
        const int otherIdx = 1 - viewerIdx;
        if (engine.isHeadlightActive(otherIdx)) {
            lightOwner = otherIdx;
        }
    }
    const QVector3D headlightPos = engine.headlightPosition(lightOwner);
    const QVector3D headlightDir = engine.headlightDirection(lightOwner);
    const QVector3D headlightCol = engine.headlightColor(lightOwner);

    const bool useTess = (m_tessSupported && m_tessEnabled && m_gl4 != nullptr);
    const float maxTessF = static_cast<float>(std::max(1, m_maxTessLevel));

    constexpr float UNDERWATER_FAR_PLANE  = 460.0f;
    constexpr float ABOVE_WATER_FAR_PLANE = 1700.0f;
    const float zFar = camAboveWater ? ABOVE_WATER_FAR_PLANE : UNDERWATER_FAR_PLANE;

    QMatrix4x4 proj;
    const float aspect  = static_cast<float>(viewW) / static_cast<float>(viewH);
    const float baseFov = isSplitScreen ? 54.0f : 65.0f;
    const float fovY    = std::clamp(baseFov + engine.dynamicFovOffset(viewerIdx), 44.0f, 78.0f);
    proj.perspective(fovY, aspect, 0.25f, zFar);

    QMatrix4x4 view;
    view.lookAt(camPos, camPos + camForward, QVector3D(0.0f, 1.0f, 0.0f));
    const QMatrix4x4 viewProj = proj * view;
    const QMatrix4x4 invViewProj = viewProj.inverted();

    FrustumPlanes camFrustum;
    camFrustum.extractFromMatrix(viewProj);

    auto drawPropRange = [&](const MeshRange& range, bool countTris) {
        if (range.indexCount == 0) return;
        const void* offsetPtr = reinterpret_cast<const void*>(
            static_cast<uintptr_t>(range.indexOffset) * sizeof(uint32_t));
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(range.indexCount), GL_UNSIGNED_INT, offsetPtr);
        if (countTris) {
            m_stats.drawnTriangles += static_cast<int>(range.indexCount / 3);
        }
    };

    auto drawFaunaBatch = [&](const FaunaLodBuffers& buf, size_t instanceCount,
                              GLenum primitiveMode, bool countTris) {
        if (instanceCount == 0 || buf.indexCount == 0) return;
        const GLsizei clamped = static_cast<GLsizei>(std::min(instanceCount, static_cast<size_t>(buf.maxInstances)));
        glBindVertexArray(buf.vao);
        glDrawElementsInstanced(primitiveMode, buf.indexCount, GL_UNSIGNED_INT, nullptr, clamped);
        if (countTris) {
            m_stats.drawnTriangles += (buf.indexCount / 3) * clamped;
        }
    };

    auto drawDiverMesh = [&](const DiverMeshBuffers& buf, bool countTris) {
        if (buf.vao == 0 || buf.indexCount == 0) return;
        glBindVertexArray(buf.vao);
        glDrawElements(GL_TRIANGLES, buf.indexCount, GL_UNSIGNED_INT, nullptr);
        if (countTris) {
            m_stats.drawnTriangles += static_cast<int>(buf.indexCount / 3);
        }
    };

    // ========================================================================
    // PASS 0: Directional Shadow Map (kept non-tessellated for speed)
    // ========================================================================
    const float orthoHalfSize = 110.0f;
    const float texelWorldStep = (orthoHalfSize * 2.0f) / SHADOW_MAP_RES;
    const QVector3D shadowFocus(
        std::floor(camPos.x() / texelWorldStep) * texelWorldStep,
        0.0f,
        std::floor(camPos.z() / texelWorldStep) * texelWorldStep
        );

    QMatrix4x4 lightProj;
    lightProj.ortho(-orthoHalfSize, orthoHalfSize, -orthoHalfSize, orthoHalfSize, 1.0f, 270.0f);
    QMatrix4x4 lightView;
    lightView.lookAt(shadowFocus + visuals.sunDir * 125.0f, shadowFocus, QVector3D(0.0f, 0.0f, 1.0f));
    const QMatrix4x4 lightSpaceMatrix = lightProj * lightView;

    if (m_shadowsEnabled) {
        FrustumPlanes lightFrustum;
        lightFrustum.extractFromMatrix(lightSpaceMatrix);

        glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFBO);
        glViewport(0, 0, SHADOW_MAP_RES, SHADOW_MAP_RES);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glClear(GL_DEPTH_BUFFER_BIT);

        m_shadowEnvShader.bind();
        m_shadowEnvShader.setUniformValue("uLightSpaceMatrix", lightSpaceMatrix);
        m_shadowEnvShader.setUniformValue("uTime", simTime);

        std::vector<std::pair<int, float>> shadowChunks;
        shadowChunks.reserve(64);

        glBindVertexArray(m_terrainVAO);
        for (int i = 0; i < static_cast<int>(world.chunks.size()); ++i) {
            const auto& chunk = world.chunks[i];
            if (!lightFrustum.intersectsSphere(chunk.center, chunk.boundingRadius)) continue;

            const float d = distanceToAABB(camPos, chunk.minBounds, chunk.maxBounds);
            shadowChunks.emplace_back(i, d);

            const int sLod = (d < 85.0f) ? 0 : (d < 165.0f ? 1 : (d < 260.0f ? 2 : 3));
            const auto& range = chunk.terrainLodRanges[sLod];
            const void* idxPtr = reinterpret_cast<const void*>(
                static_cast<uintptr_t>(range.indexOffset) * sizeof(uint32_t));
            glDrawElementsBaseVertex(GL_TRIANGLES,
                                     static_cast<GLsizei>(range.indexCount),
                                     GL_UNSIGNED_INT, idxPtr,
                                     static_cast<GLint>(chunk.terrainBaseVertex));
        }

        glBindVertexArray(m_propVAO);
        for (const auto& [idx, d] : shadowChunks) {
            drawPropRange(world.chunks[idx].shipwreckRange, false);
        }

        gatherAndUploadInstProps(world, shadowChunks, viewerIdx, true);
        m_shadowInstPropShader.bind();
        m_shadowInstPropShader.setUniformValue("uLightSpaceMatrix", lightSpaceMatrix);
        m_shadowInstPropShader.setUniformValue("uTime", simTime);
        drawInstPropBatches(true, false);

        cullAndUploadFauna(engine, lightFrustum, viewerIdx, false);
        m_shadowFaunaShader.bind();
        m_shadowFaunaShader.setUniformValue("uLightSpaceMatrix", lightSpaceMatrix);
        m_shadowFaunaShader.setUniformValue("uTime", simTime);

        drawFaunaBatch(m_fishLod0,        m_visFishLod0.size(),        GL_TRIANGLES, false);
        drawFaunaBatch(m_fishLod1,        m_visFishLod1.size(),        GL_TRIANGLES, false);
        drawFaunaBatch(m_mantaLod0,       m_visMantaLod0.size(),       GL_TRIANGLES, false);
        drawFaunaBatch(m_mantaLod1,       m_visMantaLod1.size(),       GL_TRIANGLES, false);
        drawFaunaBatch(m_whaleLod0,       m_visWhaleLod0.size(),       GL_TRIANGLES, false);
        drawFaunaBatch(m_whaleLod1,       m_visWhaleLod1.size(),       GL_TRIANGLES, false);
        drawFaunaBatch(m_anglerLod0,      m_visAnglerLod0.size(),      GL_TRIANGLES, false);
        drawFaunaBatch(m_anglerLod1,      m_visAnglerLod1.size(),      GL_TRIANGLES, false);
        drawFaunaBatch(m_seagullLod0,     m_visSeagullLod0.size(),     GL_TRIANGLES, false);
        drawFaunaBatch(m_seagullLod1,     m_visSeagullLod1.size(),     GL_TRIANGLES, false);
        drawFaunaBatch(m_bathyscapheLod1, m_visBathyscapheLod0.size(), GL_TRIANGLES, false);
        drawFaunaBatch(m_crabLod0,        m_visCrabLod0.size(),        GL_TRIANGLES, false);

        bool shadowDiverBound = false;
        for (int pi = 0; pi < engine.playerCount(); ++pi) {
            if (!engine.isDiverCameraMode(pi)) continue;
            if (!shadowDiverBound) {
                m_shadowDiverShader.bind();
                m_shadowDiverShader.setUniformValue("uLightSpaceMatrix", lightSpaceMatrix);
                shadowDiverBound = true;
            }
            const DiverMeshBuffers& diverBuf =
                (engine.activeDiverGender(pi) == DiverGender::Female) ? m_diverFemaleBuf : m_diverMaleBuf;
            m_shadowDiverShader.setUniformValueArray("uBones", engine.diverSkinMatrices(pi).data(), DIVER_MAX_BONES);
            drawDiverMesh(diverBuf, false);
        }
    }

    // ========================================================================
    // PASS 1: Main Scene Render into MSAA HDR FBO
    // ========================================================================
    cullAndUploadFauna(engine, camFrustum, viewerIdx, true);

    glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFBO);
    glViewport(0, 0, viewW, viewH);
    glEnable(GL_MULTISAMPLE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (useTess) {
        m_gl4->glPatchParameteri(GL_PATCH_VERTICES, 3);
    }

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_rockTex);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, m_shadowDepthTex);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_3D, m_cloudShapeTex);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_3D, m_cloudDetailTex);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D, m_cloudWeatherTex);

    glDepthFunc(GL_LEQUAL);
    m_skyShader.bind();
    m_skyShader.setUniformValue("uCloudShapeTex", 4);
    m_skyShader.setUniformValue("uCloudDetailTex", 5);
    m_skyShader.setUniformValue("uCloudWeatherTex", 6);
    m_skyShader.setUniformValue("uInvViewProj", invViewProj);
    m_skyShader.setUniformValue("uCamPos", camPos);
    m_skyShader.setUniformValue("uSunDir", visuals.sunDir);
    m_skyShader.setUniformValue("uSunColor", visuals.sunColor);
    m_skyShader.setUniformValue("uWaterColorDeep", visuals.waterDeep);
    m_skyShader.setUniformValue("uWaterColorShallow", visuals.waterShallow);
    m_skyShader.setUniformValue("uWaterY", ProcMath::WATER_SURFACE_Y);
    m_skyShader.setUniformValue("uTime", simTime);
    m_skyShader.setUniformValue("uCamAboveWater", camAboveInt);
    glBindVertexArray(m_skyVAO);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    if (m_wireframeMode) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }

    auto bindCommonEnvUniforms = [&](QOpenGLShaderProgram& prog) {
        prog.bind();
        prog.setUniformValue("uRockTex", 0);
        prog.setUniformValue("uShadowMap", 3);
        prog.setUniformValue("uViewProj", viewProj);
        prog.setUniformValue("uLightSpaceMatrix", lightSpaceMatrix);
        prog.setUniformValue("uCamPos", camPos);
        prog.setUniformValue("uSunDir", visuals.sunDir);
        prog.setUniformValue("uSunColor", visuals.sunColor);
        prog.setUniformValue("uWaterColorDeep", visuals.waterDeep);
        prog.setUniformValue("uWaterColorShallow", visuals.waterShallow);
        prog.setUniformValue("uVibrance", visuals.vibrance);
        prog.setUniformValue("uFogScale", visuals.fogScale);
        prog.setUniformValue("uTime", simTime);
        prog.setUniformValue("uWaterY", ProcMath::WATER_SURFACE_Y);
        prog.setUniformValue("uCamAboveWater", camAboveInt);
        prog.setUniformValue("uFarPlane", zFar);
        prog.setUniformValue("uEnableShadows", m_shadowsEnabled ? 1 : 0);
        prog.setUniformValue("uLureCount", lureCount);
        if (lureCount > 0) {
            prog.setUniformValueArray("uLurePos", lurePositions.data(), lureCount);
        }
        prog.setUniformValue("uHeadlightPos", headlightPos);
        prog.setUniformValue("uHeadlightDir", headlightDir);
        prog.setUniformValue("uHeadlightColor", headlightCol);
    };

    glDepthFunc(GL_LESS);

    static constexpr float TERRAIN_LOD_THRESH[3] = {210.0f, 310.0f, 395.0f};

    std::vector<std::pair<int, float>> visibleChunks;
    visibleChunks.reserve(camAboveWater ? 256 : 128);

    const float chunkMaxDist = camAboveWater ? 1660.0f : UNDERWATER_FAR_PLANE;

    // 1.1. Seafloor & cliff walls (4-tier LOD; LOD0 uses hardware tessellation when enabled)
    for (int i = 0; i < static_cast<int>(world.chunks.size()); ++i) {
        const auto& chunk = world.chunks[i];
        if (!camFrustum.intersectsSphere(chunk.center, chunk.boundingRadius)) continue;

        const float d = distanceToAABB(camPos, chunk.minBounds, chunk.maxBounds);
        if (d > chunkMaxDist) continue;

        if (d > UNDERWATER_FAR_PLANE && chunk.maxBounds.y() < ProcMath::WATER_SURFACE_Y + 29.0f) {
            continue;
        }

        ChunkLodState& st = viewState.chunkLodStates[i];
        st.terrainLod = updateLodWithHysteresis(st.terrainLod, d, TERRAIN_LOD_THRESH, 3, 8.0f);

        m_stats.visibleChunks++;
        m_stats.lodCounts[st.terrainLod]++;
        visibleChunks.emplace_back(i, d);
    }

    auto drawTerrainChunk = [&](int idx, GLenum primitiveMode) {
        const auto& chunk = world.chunks[idx];
        const int lod = viewState.chunkLodStates[idx].terrainLod;
        const auto& range = chunk.terrainLodRanges[lod];
        const void* idxPtr = reinterpret_cast<const void*>(
            static_cast<uintptr_t>(range.indexOffset) * sizeof(uint32_t));
        glDrawElementsBaseVertex(primitiveMode,
                                 static_cast<GLsizei>(range.indexCount),
                                 GL_UNSIGNED_INT, idxPtr,
                                 static_cast<GLint>(chunk.terrainBaseVertex));
        m_stats.drawnTriangles += static_cast<int>(range.indexCount / 3);
    };

    glBindVertexArray(m_terrainVAO);
    if (useTess) {
        bindCommonEnvUniforms(m_envTessShader);
        m_envTessShader.setUniformValue("uMaxTessLevel", maxTessF);
        for (const auto& [idx, d] : visibleChunks) {
            if (viewState.chunkLodStates[idx].terrainLod == 0) {
                drawTerrainChunk(idx, GL_PATCHES);
            }
        }
    }

    bindCommonEnvUniforms(m_envShader);
    for (const auto& [idx, d] : visibleChunks) {
        if (!useTess || viewState.chunkLodStates[idx].terrainLod > 0) {
            drawTerrainChunk(idx, GL_TRIANGLES);
        }
    }

    // 1.2. Static unique props (shipwrecks with treasure chests & abyssal sea pens)
    glBindVertexArray(m_propVAO);
    for (const auto& [idx, d] : visibleChunks) {
        const auto& chunk = world.chunks[idx];
        ChunkLodState& st = viewState.chunkLodStates[idx];

        if (st.detailVisible && d > 192.0f)       st.detailVisible = false;
        else if (!st.detailVisible && d < 176.0f) st.detailVisible = true;
        if (st.detailVisible) drawPropRange(chunk.detailRange, true);

        if (d < 430.0f) drawPropRange(chunk.shipwreckRange, true);
    }

    // 1.3. Instanced environment props (LOD0 rocks & flora tessellated when enabled)
    gatherAndUploadInstProps(world, visibleChunks, viewerIdx, false);
    if (useTess) {
        bindCommonEnvUniforms(m_instPropTessShader);
        m_instPropTessShader.setUniformValue("uCarpetTint", visuals.carpetTint);
        m_instPropTessShader.setUniformValue("uKelpTint", visuals.kelpTint);
        m_instPropTessShader.setUniformValue("uMaxTessLevel", maxTessF);

        for (int a = 0; a < PROP_ARCHETYPE_COUNT; ++a) {
            if (isTessellatedPropArchetype(a)) {
                drawInstPropOne(m_propLod0[a], m_visPropsLod0[a].size(), GL_PATCHES, true);
            }
        }
    }

    bindCommonEnvUniforms(m_instPropShader);
    m_instPropShader.setUniformValue("uCarpetTint", visuals.carpetTint);
    m_instPropShader.setUniformValue("uKelpTint", visuals.kelpTint);
    drawInstPropBatches(false, true, useTess);

    // 1.4. Marine & aerial fauna, bathyscaphe & shoreline crabs
    if (useTess) {
        bindCommonEnvUniforms(m_faunaTessShader);
        m_faunaTessShader.setUniformValue("uMaxTessLevel", maxTessF);
        drawFaunaBatch(m_fishLod0,    m_visFishLod0.size(),    GL_PATCHES, true);
        drawFaunaBatch(m_mantaLod0,   m_visMantaLod0.size(),   GL_PATCHES, true);
        drawFaunaBatch(m_whaleLod0,   m_visWhaleLod0.size(),   GL_PATCHES, true);
        drawFaunaBatch(m_anglerLod0,  m_visAnglerLod0.size(),  GL_PATCHES, true);
        drawFaunaBatch(m_seagullLod0, m_visSeagullLod0.size(), GL_PATCHES, true);

        bindCommonEnvUniforms(m_faunaShader);
        drawFaunaBatch(m_fishLod1,        m_visFishLod1.size(),        GL_TRIANGLES, true);
        drawFaunaBatch(m_mantaLod1,       m_visMantaLod1.size(),       GL_TRIANGLES, true);
        drawFaunaBatch(m_whaleLod1,       m_visWhaleLod1.size(),       GL_TRIANGLES, true);
        drawFaunaBatch(m_anglerLod1,      m_visAnglerLod1.size(),      GL_TRIANGLES, true);
        drawFaunaBatch(m_seagullLod1,     m_visSeagullLod1.size(),     GL_TRIANGLES, true);
        drawFaunaBatch(m_bathyscapheLod0, m_visBathyscapheLod0.size(), GL_TRIANGLES, true);
        drawFaunaBatch(m_crabLod0,        m_visCrabLod0.size(),        GL_TRIANGLES, true);
        drawFaunaBatch(m_crabLod1,        m_visCrabLod1.size(),        GL_TRIANGLES, true);
    } else {
        bindCommonEnvUniforms(m_faunaShader);
        drawFaunaBatch(m_fishLod0,        m_visFishLod0.size(),        GL_TRIANGLES, true);
        drawFaunaBatch(m_fishLod1,        m_visFishLod1.size(),        GL_TRIANGLES, true);
        drawFaunaBatch(m_mantaLod0,       m_visMantaLod0.size(),       GL_TRIANGLES, true);
        drawFaunaBatch(m_mantaLod1,       m_visMantaLod1.size(),       GL_TRIANGLES, true);
        drawFaunaBatch(m_whaleLod0,       m_visWhaleLod0.size(),       GL_TRIANGLES, true);
        drawFaunaBatch(m_whaleLod1,       m_visWhaleLod1.size(),       GL_TRIANGLES, true);
        drawFaunaBatch(m_anglerLod0,      m_visAnglerLod0.size(),      GL_TRIANGLES, true);
        drawFaunaBatch(m_anglerLod1,      m_visAnglerLod1.size(),      GL_TRIANGLES, true);
        drawFaunaBatch(m_seagullLod0,     m_visSeagullLod0.size(),     GL_TRIANGLES, true);
        drawFaunaBatch(m_seagullLod1,     m_visSeagullLod1.size(),     GL_TRIANGLES, true);
        drawFaunaBatch(m_bathyscapheLod0, m_visBathyscapheLod0.size(), GL_TRIANGLES, true);
        drawFaunaBatch(m_crabLod0,        m_visCrabLod0.size(),        GL_TRIANGLES, true);
        drawFaunaBatch(m_crabLod1,        m_visCrabLod1.size(),        GL_TRIANGLES, true);
    }

    // 1.5. Procedural skeletal scuba divers (render all active diver players)
    bool diverShaderBound = false;
    for (int pi = 0; pi < engine.playerCount(); ++pi) {
        if (!engine.isDiverCameraMode(pi)) continue;
        if (!diverShaderBound) {
            bindCommonEnvUniforms(m_diverShader);
            diverShaderBound = true;
        }
        const DiverMeshBuffers& diverBuf =
            (engine.activeDiverGender(pi) == DiverGender::Female) ? m_diverFemaleBuf : m_diverMaleBuf;
        m_diverShader.setUniformValueArray("uBones", engine.diverSkinMatrices(pi).data(), DIVER_MAX_BONES);
        drawDiverMesh(diverBuf, true);
    }

    // Resolve scene depth for shoreline foam, shoal transparency, volumetric rays & partner mist wisp
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msaaFBO);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_resolveFBO);
    glBlitFramebuffer(0, 0, viewW, viewH, 0, 0, viewW, viewH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFBO);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_rockTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_sceneDepthTex);

    const QVector2D waterCenter(std::floor(camPos.x() * 2.0f) * 0.5f,
                                std::floor(camPos.z() * 2.0f) * 0.5f);
    QOpenGLShaderProgram& activeWaterShader = useTess ? m_waterTessShader : m_waterShader;
    activeWaterShader.bind();
    activeWaterShader.setUniformValue("uRockTex", 0);
    activeWaterShader.setUniformValue("uSceneDepthTex", 1);
    activeWaterShader.setUniformValue("uCloudWeatherTex", 6);
    activeWaterShader.setUniformValue("uInvResolution", QVector2D(1.0f / viewW, 1.0f / viewH));
    activeWaterShader.setUniformValue("uViewProj", viewProj);
    activeWaterShader.setUniformValue("uWaterCenter", waterCenter);
    activeWaterShader.setUniformValue("uWaterY", ProcMath::WATER_SURFACE_Y);
    activeWaterShader.setUniformValue("uCamPos", camPos);
    activeWaterShader.setUniformValue("uSunDir", visuals.sunDir);
    activeWaterShader.setUniformValue("uSunColor", visuals.sunColor);
    activeWaterShader.setUniformValue("uWaterColorDeep", visuals.waterDeep);
    activeWaterShader.setUniformValue("uWaterColorShallow", visuals.waterShallow);
    activeWaterShader.setUniformValue("uFogScale", visuals.fogScale);
    activeWaterShader.setUniformValue("uTime", simTime);
    activeWaterShader.setUniformValue("uCamAboveWater", camAboveInt);
    activeWaterShader.setUniformValue("uFarPlane", zFar);
    activeWaterShader.setUniformValue("uWhaleSurfA",
                                      QVector4D(whale.pos.x(), whale.pos.y(), whale.pos.z(), whale.scale));
    activeWaterShader.setUniformValue("uWhaleSurfB",
                                      QVector4D(std::sin(whale.yaw), std::cos(whale.yaw),
                                                std::sin(whale.pitch), std::cos(whale.pitch)));
    if (useTess) {
        activeWaterShader.setUniformValue("uMaxTessLevel", maxTessF);
    }
    glBindVertexArray(m_waterVAO);
    glDrawElements(useTess ? GL_PATCHES : GL_TRIANGLES, m_waterIndexCount, GL_UNSIGNED_INT, nullptr);
    m_stats.drawnTriangles += static_cast<int>(m_waterIndexCount / 3);

    if (m_wireframeMode) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }

    // Multiplayer partner aura: blue for P1 (seen by P2), green for P2 (seen by P1)
    if (isSplitScreen && engine.isMultiplayer()) {
        renderPartnerAura(engine, viewerIdx, viewProj, camFrustum, viewW, viewH, zFar);
    }

    // Underwater volumetric rays and bubble/plankton suspension (skipped while camera is in air)
    if (!camAboveWater) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glDepthMask(GL_FALSE);

        if (m_rayIndexCount > 0 && m_rayInstanceCount > 0) {
            glDisable(GL_DEPTH_TEST);
            glEnable(GL_CULL_FACE);
            glCullFace(GL_FRONT);

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, m_rockTex);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, m_sceneDepthTex);
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, m_shadowDepthTex);

            m_rayShader.bind();
            m_rayShader.setUniformValue("uRockTex", 0);
            m_rayShader.setUniformValue("uSceneDepthTex", 1);
            m_rayShader.setUniformValue("uShadowMap", 3);
            m_rayShader.setUniformValue("uViewProj", viewProj);
            m_rayShader.setUniformValue("uLightSpaceMatrix", lightSpaceMatrix);
            m_rayShader.setUniformValue("uInvResolution", QVector2D(1.0f / viewW, 1.0f / viewH));
            m_rayShader.setUniformValue("uCamPos", camPos);
            m_rayShader.setUniformValue("uSunDir", visuals.sunDir);
            m_rayShader.setUniformValue("uSunColor", visuals.sunColor);
            m_rayShader.setUniformValue("uWaterColorShallow", visuals.waterShallow);
            m_rayShader.setUniformValue("uFogScale", visuals.fogScale);
            m_rayShader.setUniformValue("uTime", simTime);
            m_rayShader.setUniformValue("uEnableShadows", m_shadowsEnabled ? 1 : 0);
            m_rayShader.setUniformValue("uFarPlane", zFar);

            glBindVertexArray(m_rayVAO);
            glDrawElementsInstanced(GL_TRIANGLES, m_rayIndexCount, GL_UNSIGNED_INT, nullptr, m_rayInstanceCount);

            glDisable(GL_CULL_FACE);
            glEnable(GL_DEPTH_TEST);
        }

        const auto& diverBubbles = engine.diverBubbleParticles();
        const size_t ambCount = world.particles.size();
        const size_t divCount = std::min(diverBubbles.size(),
                                         static_cast<size_t>(DeepDiveEngine::MAX_DIVER_BUBBLES));
        const size_t totalParticles = ambCount + divCount;

        if (totalParticles > 0 && m_particleVBO != 0) {
            glBindBuffer(GL_ARRAY_BUFFER, m_particleVBO);
            if (ambCount > 0) {
                if (viewerIdx == 0) {
                    glBufferSubData(GL_ARRAY_BUFFER, 0,
                                    ambCount * sizeof(Particle),
                                    world.particles.data());
                } else {
                    // Wrap ambient plankton/bubbles around P2's camera box so P2 has full suspension anywhere
                    static std::vector<Particle> wrappedParticles;
                    wrappedParticles = world.particles;
                    constexpr float BOX_SPAN_XZ = 160.0f;
                    constexpr float BOX_HALF_XZ = BOX_SPAN_XZ * 0.5f;
                    constexpr float BOX_SPAN_Y  = 56.0f;
                    constexpr float BOX_HALF_Y  = BOX_SPAN_Y * 0.5f;
                    const float yCenter = std::min(camPos.y(), ProcMath::WATER_SURFACE_Y - BOX_HALF_Y - 1.5f);
                    for (auto& pt : wrappedParticles) {
                        pt.pos.setX(wrapParticleCoord(pt.pos.x(), camPos.x(), BOX_SPAN_XZ, BOX_HALF_XZ));
                        pt.pos.setY(wrapParticleCoord(pt.pos.y(), yCenter,    BOX_SPAN_Y,  BOX_HALF_Y));
                        pt.pos.setZ(wrapParticleCoord(pt.pos.z(), camPos.z(), BOX_SPAN_XZ, BOX_HALF_XZ));
                    }
                    glBufferSubData(GL_ARRAY_BUFFER, 0,
                                    ambCount * sizeof(Particle),
                                    wrappedParticles.data());
                }
            }
            if (divCount > 0) {
                glBufferSubData(GL_ARRAY_BUFFER,
                                static_cast<GLintptr>(ambCount * sizeof(Particle)),
                                divCount * sizeof(Particle),
                                diverBubbles.data());
            }

            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            m_particleShader.bind();
            m_particleShader.setUniformValue("uViewProj", viewProj);
            m_particleShader.setUniformValue("uCamPos", camPos);
            m_particleShader.setUniformValue("uViewportHeight", static_cast<float>(viewH));
            m_particleShader.setUniformValue("uWaterY", ProcMath::WATER_SURFACE_Y);
            glBindVertexArray(m_particleVAO);
            glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(totalParticles));
        }

        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // 3D airborne spray droplets, breach fountains & surfacing whale blow spout
    const auto& sprayVerts = engine.sprayVertices();
    if (!sprayVerts.empty() && m_sprayVBO != 0 && m_sprayMaxVertices > 0) {
        const GLsizei sprayCount = static_cast<GLsizei>(
            std::min(sprayVerts.size(), static_cast<size_t>(m_sprayMaxVertices)));

        glBindBuffer(GL_ARRAY_BUFFER, m_sprayVBO);
        glBufferSubData(GL_ARRAY_BUFFER, 0,
                        static_cast<size_t>(sprayCount) * sizeof(SprayGpuVertex),
                        sprayVerts.data());

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_rockTex);

        m_sprayShader.bind();
        m_sprayShader.setUniformValue("uRockTex", 0);
        m_sprayShader.setUniformValue("uViewProj", viewProj);
        m_sprayShader.setUniformValue("uCamPos", camPos);
        m_sprayShader.setUniformValue("uSunDir", visuals.sunDir);
        m_sprayShader.setUniformValue("uViewportHeight", static_cast<float>(viewH));
        m_sprayShader.setUniformValue("uTime", simTime);
        m_sprayShader.setUniformValue("uWaterY", ProcMath::WATER_SURFACE_Y);
        m_sprayShader.setUniformValue("uFarPlane", zFar);

        glBindVertexArray(m_sprayVAO);
        glDrawArrays(GL_POINTS, 0, sprayCount);

        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // ========================================================================
    // PASS 2: Resolve MSAA + Per-View Auto-Exposure + HDR Bloom + Composite
    // ========================================================================
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msaaFBO);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_resolveFBO);
    glBlitFramebuffer(0, 0, viewW, viewH, 0, 0, viewW, viewH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBlitFramebuffer(0, 0, viewW, viewH, 0, 0, viewW, viewH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_sceneColorTex);
    glGenerateMipmap(GL_TEXTURE_2D);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBindVertexArray(m_skyVAO);

    // 2.1. Per-view 1x1 GPU Auto-Exposure
    const int curExpIdx  = m_exposureIdx[viewerIdx];
    const int nextExpIdx = 1 - curExpIdx;
    const float maxMip   = std::floor(std::log2(static_cast<float>(std::max(viewW, viewH))));
    const float lumaMip  = std::max(0.0f, maxMip - 4.0f);

    glBindFramebuffer(GL_FRAMEBUFFER, m_exposureFBO[viewerIdx][nextExpIdx]);
    glViewport(0, 0, 1, 1);
    m_autoExposureShader.bind();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_sceneColorTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_exposureTex[viewerIdx][curExpIdx]);
    m_autoExposureShader.setUniformValue("uSceneColorTex", 0);
    m_autoExposureShader.setUniformValue("uPrevExposureTex", 1);
    m_autoExposureShader.setUniformValue("uLumaMip", lumaMip);
    m_autoExposureShader.setUniformValue("uRealDt", realAdaptDt);
    m_autoExposureShader.setUniformValue("uCamAboveWater", camAboveInt);
    m_autoExposureShader.setUniformValue("uResetExposure", m_exposureInitialized[viewerIdx] ? 0 : 1);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    m_exposureIdx[viewerIdx] = nextExpIdx;
    m_exposureInitialized[viewerIdx] = true;

    // 2.2. Bloom: above water -> 5-cascade Karis HDR pyramid; underwater -> original scatter-blur
    if (m_postProcessEnabled) {
        if (camAboveWater) {
            m_hdrBloomDownShader.bind();
            m_hdrBloomDownShader.setUniformValue("uSourceTex", 0);
            m_hdrBloomDownShader.setUniformValue("uThreshold", 1.20f);
            m_hdrBloomDownShader.setUniformValue("uKnee", 0.45f);

            GLuint srcTex = m_sceneColorTex;
            int srcW = viewW;
            int srcH = viewH;
            for (int i = 0; i < HDR_BLOOM_MIPS; ++i) {
                glBindFramebuffer(GL_FRAMEBUFFER, m_hdrBloomFBO[i]);
                glViewport(0, 0, m_hdrBloomW[i], m_hdrBloomH[i]);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, srcTex);
                m_hdrBloomDownShader.setUniformValue("uTexelSize", QVector2D(1.0f / srcW, 1.0f / srcH));
                m_hdrBloomDownShader.setUniformValue("uFirstPass", (i == 0) ? 1 : 0);
                glDrawArrays(GL_TRIANGLES, 0, 6);

                srcTex = m_hdrBloomTex[i];
                srcW = m_hdrBloomW[i];
                srcH = m_hdrBloomH[i];
            }

            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
            m_hdrBloomUpShader.bind();
            m_hdrBloomUpShader.setUniformValue("uSourceTex", 0);
            m_hdrBloomUpShader.setUniformValue("uFilterRadius", 1.35f);

            for (int i = HDR_BLOOM_MIPS - 1; i > 0; --i) {
                glBindFramebuffer(GL_FRAMEBUFFER, m_hdrBloomFBO[i - 1]);
                glViewport(0, 0, m_hdrBloomW[i - 1], m_hdrBloomH[i - 1]);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, m_hdrBloomTex[i]);
                m_hdrBloomUpShader.setUniformValue("uTexelSize",
                                                   QVector2D(1.0f / m_hdrBloomW[i], 1.0f / m_hdrBloomH[i]));
                m_hdrBloomUpShader.setUniformValue("uLevelWeight", 0.78f);
                glDrawArrays(GL_TRIANGLES, 0, 6);
            }
            glDisable(GL_BLEND);
        } else {
            const int halfW = std::max(32, viewW / 2);
            const int halfH = std::max(32, viewH / 2);
            glViewport(0, 0, halfW, halfH);

            m_scatterBlurShader.bind();
            m_scatterBlurShader.setUniformValue("uSourceTex", 0);

            for (int iter = 0; iter < 2; ++iter) {
                glBindFramebuffer(GL_FRAMEBUFFER, m_bloomFBO[0]);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, (iter == 0) ? m_sceneColorTex : m_bloomTex[1]);
                m_scatterBlurShader.setUniformValue("uTexelStep", QVector2D(1.0f / halfW, 0.0f));
                m_scatterBlurShader.setUniformValue("uExtractBright", (iter == 0) ? 1 : 0);
                glDrawArrays(GL_TRIANGLES, 0, 6);

                glBindFramebuffer(GL_FRAMEBUFFER, m_bloomFBO[1]);
                glBindTexture(GL_TEXTURE_2D, m_bloomTex[0]);
                m_scatterBlurShader.setUniformValue("uTexelStep", QVector2D(0.0f, 1.0f / halfH));
                m_scatterBlurShader.setUniformValue("uExtractBright", 0);
                glDrawArrays(GL_TRIANGLES, 0, 6);
            }
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, targetFramebuffer);
    glViewport(dstX, dstY, dstW, dstH);

    const QVector4D sunClip = viewProj * QVector4D(camPos + visuals.sunDir * 100.0f, 1.0f);
    QVector3D sunScreen(0.5f, 0.85f, 0.0f);
    if (sunClip.w() > 0.001f) {
        const QVector2D ndc(sunClip.x() / sunClip.w(), sunClip.y() / sunClip.w());
        sunScreen.setX(ndc.x() * 0.5f + 0.5f);
        sunScreen.setY(ndc.y() * 0.5f + 0.5f);
        const float facing = QVector3D::dotProduct(camForward, visuals.sunDir);
        sunScreen.setZ(ProcMath::smoothstep(-0.15f, 0.65f, facing));
    }

    const float distToSurface = std::max(0.4f, ProcMath::WATER_SURFACE_Y - camPos.y());
    const float surfaceProximity = 1.0f - ProcMath::smoothstep(1.8f, 16.0f, distToSurface);

    m_postProcessShader.bind();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_sceneColorTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_sceneDepthTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, camAboveWater ? m_hdrBloomTex[0] : m_bloomTex[1]);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, m_rockTex);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, m_exposureTex[viewerIdx][m_exposureIdx[viewerIdx]]);

    m_postProcessShader.setUniformValue("uSceneColorTex", 0);
    m_postProcessShader.setUniformValue("uSceneDepthTex", 1);
    m_postProcessShader.setUniformValue("uBloomTex", 2);
    m_postProcessShader.setUniformValue("uRockTex", 3);
    m_postProcessShader.setUniformValue("uExposureTex", 4);
    m_postProcessShader.setUniformValue("uInvResolution", QVector2D(1.0f / viewW, 1.0f / viewH));
    m_postProcessShader.setUniformValue("uSunScreenPos", sunScreen);
    m_postProcessShader.setUniformValue("uWaterTint", visuals.waterShallow);
    m_postProcessShader.setUniformValue("uSurfaceProximity", surfaceProximity);
    m_postProcessShader.setUniformValue("uTime", simTime);
    m_postProcessShader.setUniformValue("uEnablePost", m_postProcessEnabled ? 1 : 0);
    m_postProcessShader.setUniformValue("uCamAboveWater", camAboveInt);
    m_postProcessShader.setUniformValue("uSplashAmount", engine.splashScreenAmount(viewerIdx));
    m_postProcessShader.setUniformValue("uLensWetness", engine.lensWetness(viewerIdx));
    m_postProcessShader.setUniformValue("uBulletTime", engine.bulletTimeFactor());
    m_postProcessShader.setUniformValue("uFarPlane", zFar);

    glDrawArrays(GL_TRIANGLES, 0, 6);

    m_postProcessShader.release();
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
}
