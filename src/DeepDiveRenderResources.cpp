#include "DeepDiveRender.h"
#include "DeepDiveEngine.h"
#include "Noise.h"
#include "ShadersAtmosphere.h"
#include "ShadersDiver.h"
#include "ShadersFauna.h"
#include "ShadersGeometry.h"
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_0_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QVector2D>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <thread>

namespace {
constexpr float PI     = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

inline float cloudRemap(float v, float lo1, float hi1, float lo2, float hi2) {
    return lo2 + (v - lo1) * (hi2 - lo2) / std::max(hi1 - lo1, 1e-5f);
}

// 3D tileable gradient Perlin noise (C2 quintic fade, power-of-two period)
inline float tileablePerlin3D(float u, float v, float w, int period, uint32_t seed) {
    const float x = u * static_cast<float>(period);
    const float y = v * static_cast<float>(period);
    const float z = w * static_cast<float>(period);
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const int iz = static_cast<int>(std::floor(z));
    const float fx = x - std::floor(x);
    const float fy = y - std::floor(y);
    const float fz = z - std::floor(z);

    const float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    const float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
    const float uz = fz * fz * fz * (fz * (fz * 6.0f - 15.0f) + 10.0f);

    const int mask = period - 1;
    auto gradDot = [&](int dx, int dy, int dz) -> float {
        const uint32_t h = ProcMath::hashInt(
                               static_cast<uint32_t>((ix + dx) & mask),
                               static_cast<uint32_t>((iy + dy) & mask),
                               static_cast<uint32_t>((iz + dz) & mask), seed) & 15u;
        const float gx = fx - static_cast<float>(dx);
        const float gy = fy - static_cast<float>(dy);
        const float gz = fz - static_cast<float>(dz);
        const float a = (h < 8u) ? gx : gy;
        const float b = (h < 4u) ? gy : ((h == 12u || h == 14u) ? gx : gz);
        return ((h & 1u) ? -a : a) + ((h & 2u) ? -b : b);
    };

    const float nx00 = ProcMath::mix(gradDot(0, 0, 0), gradDot(1, 0, 0), ux);
    const float nx10 = ProcMath::mix(gradDot(0, 1, 0), gradDot(1, 1, 0), ux);
    const float nx01 = ProcMath::mix(gradDot(0, 0, 1), gradDot(1, 0, 1), ux);
    const float nx11 = ProcMath::mix(gradDot(0, 1, 1), gradDot(1, 1, 1), ux);

    const float nxy0 = ProcMath::mix(nx00, nx10, uy);
    const float nxy1 = ProcMath::mix(nx01, nx11, uy);
    return ProcMath::clamp(ProcMath::mix(nxy0, nxy1, uz) * 0.72f + 0.5f, 0.0f, 1.0f);
}

// 2D tileable inverted Worley noise (1 - F1): distinct rounded cumulus clusters
inline float tileableWorley2D(float u, float v, int period, uint32_t seed) {
    const float x = u * static_cast<float>(period);
    const float y = v * static_cast<float>(period);
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float fx = x - std::floor(x);
    const float fy = y - std::floor(y);

    const int mask = period - 1;
    float minD2 = 10.0f;

    for (int dy = -1; dy <= 1; ++dy) {
        const int cy = (iy + dy) & mask;
        for (int dx = -1; dx <= 1; ++dx) {
            const int cx = (ix + dx) & mask;
            const float rx = static_cast<float>(dx) + ProcMath::hash3(cx, cy, 3, seed) - fx;
            const float ry = static_cast<float>(dy) + ProcMath::hash3(cx, cy, 7, seed + 29u) - fy;
            const float d2 = rx * rx + ry * ry;
            if (d2 < minD2) minD2 = d2;
        }
    }
    return ProcMath::clamp(1.0f - std::sqrt(minD2), 0.0f, 1.0f);
}

// 3D tileable inverted Worley noise (1 - F1): billowing cauliflower lobes
inline float tileableWorley3D(float u, float v, float w, int period, uint32_t seed) {
    const float x = u * static_cast<float>(period);
    const float y = v * static_cast<float>(period);
    const float z = w * static_cast<float>(period);
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const int iz = static_cast<int>(std::floor(z));
    const float fx = x - std::floor(x);
    const float fy = y - std::floor(y);
    const float fz = z - std::floor(z);

    const int mask = period - 1;
    float minD2 = 10.0f;

    for (int dz = -1; dz <= 1; ++dz) {
        const int cz = (iz + dz) & mask;
        for (int dy = -1; dy <= 1; ++dy) {
            const int cy = (iy + dy) & mask;
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = (ix + dx) & mask;
                const float rx = static_cast<float>(dx) + ProcMath::hash3(cx, cy, cz, seed)       - fx;
                const float ry = static_cast<float>(dy) + ProcMath::hash3(cx, cy, cz, seed + 19u) - fy;
                const float rz = static_cast<float>(dz) + ProcMath::hash3(cx, cy, cz, seed + 43u) - fz;
                const float d2 = rx * rx + ry * ry + rz * rz;
                if (d2 < minD2) minD2 = d2;
            }
        }
    }
    return ProcMath::clamp(1.0f - std::sqrt(minD2), 0.0f, 1.0f);
}
} // namespace

// ============================================================================
// LIFECYCLE & GPU INITIALIZATION
// ============================================================================

void DeepDiveRender::initializeGLContext() {
    initializeOpenGLFunctions();
    glEnable(GL_MULTISAMPLE);
    glEnable(GL_PROGRAM_POINT_SIZE);

    m_gl4 = nullptr;
    m_gl4Ready = false;
    m_envTessReady = false;
    m_instPropTessReady = false;
    m_faunaTessReady = false;
    m_waterTessReady = false;
    m_tessSupported = false;
    m_tessEnabled = false;
    m_maxTessLevel = 0;

    if (QOpenGLContext* ctx = QOpenGLContext::currentContext()) {
        const QSurfaceFormat fmt = ctx->format();
        m_glMajorVersion = fmt.majorVersion();
        m_glMinorVersion = fmt.minorVersion();

        if (m_glMajorVersion >= 4) {
            m_gl4 = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_4_0_Core>(ctx);
            if (m_gl4 && m_gl4->initializeOpenGLFunctions()) {
                GLint maxTess = 0;
                glGetIntegerv(GL_MAX_TESS_GEN_LEVEL, &maxTess);
                glGetError();
                m_maxTessLevel = static_cast<int>(maxTess);
                m_gl4Ready = (m_maxTessLevel >= 4);
            } else {
                m_gl4 = nullptr;
            }
        }
    }
}

bool DeepDiveRender::linkTessProgram(QOpenGLShaderProgram& prog,
                                     const char* vertSrc,
                                     const char* tcsSrc,
                                     const char* tesSrc,
                                     const char* fragSrc) {
    prog.removeAllShaders();
    const bool ok =
        prog.addShaderFromSourceCode(QOpenGLShader::Vertex, vertSrc) &&
        prog.addShaderFromSourceCode(QOpenGLShader::TessellationControl, tcsSrc) &&
        prog.addShaderFromSourceCode(QOpenGLShader::TessellationEvaluation, tesSrc) &&
        prog.addShaderFromSourceCode(QOpenGLShader::Fragment, fragSrc) &&
        prog.link();
    if (!ok) {
        prog.removeAllShaders();
    }
    return ok;
}

void DeepDiveRender::initBaseResources(const std::vector<AdapterCapability>& adapters) {
    queryOpenGLCapabilities(adapters);
    createShadowMapBuffer();

    const float skyQuad[] = {
        -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f
    };
    glGenVertexArrays(1, &m_skyVAO);
    glGenBuffers(1, &m_skyVBO);
    glBindVertexArray(m_skyVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_skyVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(skyQuad), skyQuad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glBindVertexArray(0);

    glGenVertexArrays(1, &m_terrainVAO);
    glGenBuffers(1, &m_terrainVBO);
    glGenBuffers(1, &m_terrainEBO);

    glGenVertexArrays(1, &m_propVAO);
    glGenBuffers(1, &m_propVBO);
    glGenBuffers(1, &m_propEBO);

    glGenVertexArrays(1, &m_rayVAO);
    glGenBuffers(1, &m_rayVBO);
    glGenBuffers(1, &m_rayEBO);
    glGenBuffers(1, &m_rayInstVBO);

    glGenVertexArrays(1, &m_particleVAO);
    glGenBuffers(1, &m_particleVBO);

    // Dynamic vertex buffer for 3D airborne breach spray, splashdown crowns & whale blow spout
    m_sprayMaxVertices = DeepDiveEngine::MAX_SPRAY_PARTICLES;
    glGenVertexArrays(1, &m_sprayVAO);
    glGenBuffers(1, &m_sprayVBO);
    glBindVertexArray(m_sprayVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_sprayVBO);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<size_t>(m_sprayMaxVertices) * sizeof(SprayGpuVertex),
                 nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SprayGpuVertex),
                          reinterpret_cast<void*>(offsetof(SprayGpuVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SprayGpuVertex),
                          reinterpret_cast<void*>(offsetof(SprayGpuVertex, colorSize)));
    glBindVertexArray(0);
}

void DeepDiveRender::compileShadowShaders() {
    m_shadowEnvShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::ShadowEnvVert);
    m_shadowEnvShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::ShadowDepthFrag);
    m_shadowEnvShader.link();

    m_shadowInstPropShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::ShadowInstPropVert);
    m_shadowInstPropShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::ShadowDepthFrag);
    m_shadowInstPropShader.link();

    m_shadowFaunaShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::ShadowFaunaVert);
    m_shadowFaunaShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::ShadowDepthFrag);
    m_shadowFaunaShader.link();

    m_shadowDiverShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::ShadowDiverVert);
    m_shadowDiverShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::ShadowDepthFrag);
    m_shadowDiverShader.link();
}

void DeepDiveRender::compileEnvironmentShaders() {
    m_envShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::EnvironmentVert);
    m_envShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::EnvironmentFrag);
    m_envShader.link();

    m_instPropShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::InstPropVert);
    m_instPropShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::EnvironmentFrag);
    m_instPropShader.link();

    m_faunaShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::FaunaVert);
    m_faunaShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::FaunaFrag);
    m_faunaShader.link();

    m_diverShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::DiverVert);
    m_diverShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::DiverFrag);
    m_diverShader.link();

    if (m_gl4Ready) {
        m_envTessReady = linkTessProgram(
            m_envTessShader,
            Shaders::EnvTessVert,
            Shaders::EnvTessControl,
            Shaders::EnvTessEval,
            Shaders::EnvironmentFrag400);

        m_instPropTessReady = linkTessProgram(
            m_instPropTessShader,
            Shaders::InstPropTessVert,
            Shaders::InstPropTessControl,
            Shaders::InstPropTessEval,
            Shaders::EnvironmentFrag400);

        m_faunaTessReady = linkTessProgram(
            m_faunaTessShader,
            Shaders::FaunaTessVert,
            Shaders::FaunaTessControl,
            Shaders::FaunaTessEval,
            Shaders::FaunaFrag400);
    }
}

void DeepDiveRender::compileWaterAndLightShaders() {
    m_waterShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::WaterSurfaceVert);
    m_waterShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::WaterSurfaceFrag);
    m_waterShader.link();

    m_skyShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::SkyboxVert);
    m_skyShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::SkyboxFrag);
    m_skyShader.link();

    m_rayShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::TranslucentVert);
    m_rayShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::TranslucentFrag);
    m_rayShader.link();

    // Multiplayer partner aura shaders (3rd-person shimmering shell & 1st-person volumetric mist wisp)
    m_diverAuraShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::DiverAuraVert);
    m_diverAuraShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::AuraShellFrag);
    m_diverAuraShader.link();

    m_faunaAuraShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::FaunaAuraVert);
    m_faunaAuraShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::AuraShellFrag);
    m_faunaAuraShader.link();

    m_auraWispShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::AuraWispVert);
    m_auraWispShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::AuraWispFrag);
    m_auraWispShader.link();

    if (m_gl4Ready) {
        m_waterTessReady = linkTessProgram(
            m_waterTessShader,
            Shaders::WaterTessVert,
            Shaders::WaterTessControl,
            Shaders::WaterTessEval,
            Shaders::WaterSurfaceFrag400);

        // Enable hardware tessellation by default once all GL 4.0 tess stages link cleanly
        m_tessSupported = m_envTessReady && m_instPropTessReady && m_faunaTessReady && m_waterTessReady;
        m_tessEnabled = m_tessSupported;
    }
}

void DeepDiveRender::compilePostProcessShaders() {
    m_particleShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::ParticleVert);
    m_particleShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::ParticleFrag);
    m_particleShader.link();

    m_sprayShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::SprayVert);
    m_sprayShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::SprayFrag);
    m_sprayShader.link();

    m_scatterBlurShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::PostQuadVert);
    m_scatterBlurShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::ScatterBlurFrag);
    m_scatterBlurShader.link();

    m_hdrBloomDownShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::PostQuadVert);
    m_hdrBloomDownShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::HdrBloomDownFrag);
    m_hdrBloomDownShader.link();

    m_hdrBloomUpShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::PostQuadVert);
    m_hdrBloomUpShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::HdrBloomUpFrag);
    m_hdrBloomUpShader.link();

    m_autoExposureShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::PostQuadVert);
    m_autoExposureShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::AutoExposureFrag);
    m_autoExposureShader.link();

    m_postProcessShader.addShaderFromSourceCode(QOpenGLShader::Vertex, Shaders::PostQuadVert);
    m_postProcessShader.addShaderFromSourceCode(QOpenGLShader::Fragment, Shaders::PostProcessFrag);
    m_postProcessShader.link();
}

void DeepDiveRender::initRenderBuffers(int physW, int physH) {
    createWaterSurfaceMesh();
    createAuraSphereMesh();
    createCloudNoiseTextures();
    initDiverMeshes();
    resizePostProcessBuffers(physW, physH);
}

void DeepDiveRender::refreshGpuCapabilities(const std::vector<AdapterCapability>& adapters) {
    queryOpenGLCapabilities(adapters);
}

void DeepDiveRender::cleanup() {
    m_gl4 = nullptr;
    m_gl4Ready = false;
    m_envTessReady = false;
    m_instPropTessReady = false;
    m_faunaTessReady = false;
    m_waterTessReady = false;
    m_tessSupported = false;
    m_tessEnabled = false;

    destroyPostProcessBuffers();

    if (m_shadowFBO) { glDeleteFramebuffers(1, &m_shadowFBO); m_shadowFBO = 0; }
    if (m_shadowDepthTex) { glDeleteTextures(1, &m_shadowDepthTex); m_shadowDepthTex = 0; }
    if (m_rockTex) { glDeleteTextures(1, &m_rockTex); m_rockTex = 0; }
    if (m_cloudShapeTex)   { glDeleteTextures(1, &m_cloudShapeTex);   m_cloudShapeTex = 0; }
    if (m_cloudDetailTex)  { glDeleteTextures(1, &m_cloudDetailTex);  m_cloudDetailTex = 0; }
    if (m_cloudWeatherTex) { glDeleteTextures(1, &m_cloudWeatherTex); m_cloudWeatherTex = 0; }

    if (m_terrainVAO) { glDeleteVertexArrays(1, &m_terrainVAO); m_terrainVAO = 0; }
    if (m_terrainVBO) { glDeleteBuffers(1, &m_terrainVBO); m_terrainVBO = 0; }
    if (m_terrainEBO) { glDeleteBuffers(1, &m_terrainEBO); m_terrainEBO = 0; }

    if (m_propVAO) { glDeleteVertexArrays(1, &m_propVAO); m_propVAO = 0; }
    if (m_propVBO) { glDeleteBuffers(1, &m_propVBO); m_propVBO = 0; }
    if (m_propEBO) { glDeleteBuffers(1, &m_propEBO); m_propEBO = 0; }

    for (int i = 0; i < PROP_ARCHETYPE_COUNT; ++i) {
        deletePropLodBuffers(m_propLod0[i]);
        deletePropLodBuffers(m_propLod1[i]);
    }

    deleteFaunaLodBuffers(m_fishLod0);
    deleteFaunaLodBuffers(m_fishLod1);
    deleteFaunaLodBuffers(m_mantaLod0);
    deleteFaunaLodBuffers(m_mantaLod1);
    deleteFaunaLodBuffers(m_whaleLod0);
    deleteFaunaLodBuffers(m_whaleLod1);
    deleteFaunaLodBuffers(m_anglerLod0);
    deleteFaunaLodBuffers(m_anglerLod1);
    deleteFaunaLodBuffers(m_seagullLod0);
    deleteFaunaLodBuffers(m_seagullLod1);
    deleteFaunaLodBuffers(m_bathyscapheLod0);
    deleteFaunaLodBuffers(m_bathyscapheLod1);
    deleteFaunaLodBuffers(m_crabLod0);
    deleteFaunaLodBuffers(m_crabLod1);

    deleteDiverMeshBuffers(m_diverMaleBuf);
    deleteDiverMeshBuffers(m_diverFemaleBuf);

    if (m_waterVAO) { glDeleteVertexArrays(1, &m_waterVAO); m_waterVAO = 0; }
    if (m_waterVBO) { glDeleteBuffers(1, &m_waterVBO); m_waterVBO = 0; }
    if (m_waterEBO) { glDeleteBuffers(1, &m_waterEBO); m_waterEBO = 0; }

    if (m_auraSphereVAO) { glDeleteVertexArrays(1, &m_auraSphereVAO); m_auraSphereVAO = 0; }
    if (m_auraSphereVBO) { glDeleteBuffers(1, &m_auraSphereVBO); m_auraSphereVBO = 0; }
    if (m_auraSphereEBO) { glDeleteBuffers(1, &m_auraSphereEBO); m_auraSphereEBO = 0; }
    m_auraSphereIndexCount = 0;

    if (m_skyVAO) { glDeleteVertexArrays(1, &m_skyVAO); m_skyVAO = 0; }
    if (m_skyVBO) { glDeleteBuffers(1, &m_skyVBO); m_skyVBO = 0; }

    if (m_rayVAO) { glDeleteVertexArrays(1, &m_rayVAO); m_rayVAO = 0; }
    if (m_rayVBO) { glDeleteBuffers(1, &m_rayVBO); m_rayVBO = 0; }
    if (m_rayEBO) { glDeleteBuffers(1, &m_rayEBO); m_rayEBO = 0; }
    if (m_rayInstVBO) { glDeleteBuffers(1, &m_rayInstVBO); m_rayInstVBO = 0; }

    if (m_particleVAO) { glDeleteVertexArrays(1, &m_particleVAO); m_particleVAO = 0; }
    if (m_particleVBO) { glDeleteBuffers(1, &m_particleVBO); m_particleVBO = 0; }

    if (m_sprayVAO) { glDeleteVertexArrays(1, &m_sprayVAO); m_sprayVAO = 0; }
    if (m_sprayVBO) { glDeleteBuffers(1, &m_sprayVBO); m_sprayVBO = 0; }
    m_sprayMaxVertices = 0;
}

void DeepDiveRender::queryOpenGLCapabilities(const std::vector<AdapterCapability>& adapters) {
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* vendor   = reinterpret_cast<const char*>(glGetString(GL_VENDOR));

    GLint maxSamples = 1;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    m_activeSamples = std::min(8, static_cast<int>(maxSamples));

    constexpr GLenum GL_GPU_MEM_TOTAL_NVX = 0x9048;
    GLint totalMemKB = 0;
    glGetIntegerv(GL_GPU_MEM_TOTAL_NVX, &totalMemKB);
    glGetError();

    QString vramStr;
    if (totalMemKB > 0) {
        vramStr = QString(" (%1 MB VRAM)").arg(totalMemKB / 1024);
    } else if (!adapters.empty()) {
        vramStr = QString(" (%1 MB VRAM)").arg(adapters.front().dedicatedVramMB);
    }

    m_glRendererInfo = QString("%1 [%2]%3")
                           .arg(renderer ? renderer : "Unknown GPU")
                           .arg(vendor ? vendor : "Unknown Vendor")
                           .arg(vramStr);
}

// ============================================================================
// PROCEDURAL TEXTURES, WATER MESH, AURA PROXY SPHERE & FRAMEBUFFERS
// ============================================================================

void DeepDiveRender::createShadowMapBuffer() {
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    glGenFramebuffers(1, &m_shadowFBO);
    glGenTextures(1, &m_shadowDepthTex);
    glBindTexture(GL_TEXTURE_2D, m_shadowDepthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24,
                 SHADOW_MAP_RES, SHADOW_MAP_RES, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    const float borderColor[] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

    glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_shadowDepthTex, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
}

void DeepDiveRender::createWaterSurfaceMesh() {
    constexpr int RINGS = 88;
    constexpr int SECTORS = 96;
    constexpr float RADIUS = 1650.0f;

    std::vector<QVector2D> verts;
    verts.reserve(1 + RINGS * SECTORS);
    verts.emplace_back(0.0f, 0.0f);

    for (int r = 1; r <= RINGS; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(RINGS);
        const float rad = RADIUS * std::pow(t, 2.75f);
        for (int s = 0; s < SECTORS; ++s) {
            const float ang = (TWO_PI * static_cast<float>(s)) / static_cast<float>(SECTORS);
            verts.emplace_back(std::cos(ang) * rad, std::sin(ang) * rad);
        }
    }

    std::vector<uint32_t> inds;
    inds.reserve(SECTORS * 3 + (RINGS - 1) * SECTORS * 6);

    for (int s = 0; s < SECTORS; ++s) {
        const uint32_t i1 = 1 + static_cast<uint32_t>(s);
        const uint32_t i2 = 1 + static_cast<uint32_t>((s + 1) % SECTORS);
        inds.insert(inds.end(), {0u, i1, i2});
    }

    for (int r = 1; r < RINGS; ++r) {
        const uint32_t ringA = 1 + static_cast<uint32_t>((r - 1) * SECTORS);
        const uint32_t ringB = 1 + static_cast<uint32_t>(r * SECTORS);
        for (int s = 0; s < SECTORS; ++s) {
            const uint32_t sNext = static_cast<uint32_t>((s + 1) % SECTORS);
            const uint32_t a0 = ringA + s;
            const uint32_t a1 = ringA + sNext;
            const uint32_t b0 = ringB + s;
            const uint32_t b1 = ringB + sNext;
            inds.insert(inds.end(), {a0, b0, a1, a1, b0, b1});
        }
    }

    m_waterIndexCount = static_cast<GLsizei>(inds.size());

    glGenVertexArrays(1, &m_waterVAO);
    glGenBuffers(1, &m_waterVBO);
    glGenBuffers(1, &m_waterEBO);

    glBindVertexArray(m_waterVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_waterVBO);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(QVector2D), verts.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_waterEBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, inds.size() * sizeof(uint32_t), inds.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(QVector2D), nullptr);
    glBindVertexArray(0);
}

void DeepDiveRender::createAuraSphereMesh() {
    // Outward-facing CCW unit sphere for 1st-person volumetric partner mist wisp
    constexpr int RINGS   = 16;
    constexpr int SECTORS = 24;

    std::vector<QVector3D> verts;
    verts.reserve((RINGS + 1) * SECTORS);

    for (int r = 0; r <= RINGS; ++r) {
        const float phi = PI * static_cast<float>(r) / static_cast<float>(RINGS);
        const float sp  = std::sin(phi);
        const float cp  = std::cos(phi);
        for (int s = 0; s < SECTORS; ++s) {
            const float theta = TWO_PI * static_cast<float>(s) / static_cast<float>(SECTORS);
            verts.emplace_back(sp * std::cos(theta), cp, sp * std::sin(theta));
        }
    }

    std::vector<uint32_t> inds;
    inds.reserve(RINGS * SECTORS * 6);

    for (int r = 0; r < RINGS; ++r) {
        const uint32_t ringA = static_cast<uint32_t>(r * SECTORS);
        const uint32_t ringB = static_cast<uint32_t>((r + 1) * SECTORS);
        for (int s = 0; s < SECTORS; ++s) {
            const uint32_t sNext = static_cast<uint32_t>((s + 1) % SECTORS);
            const uint32_t a0 = ringA + static_cast<uint32_t>(s);
            const uint32_t a1 = ringA + sNext;
            const uint32_t b0 = ringB + static_cast<uint32_t>(s);
            const uint32_t b1 = ringB + sNext;
            if (r > 0) {
                inds.insert(inds.end(), {a0, a1, b0});
            }
            if (r < RINGS - 1) {
                inds.insert(inds.end(), {a1, b1, b0});
            }
        }
    }

    m_auraSphereIndexCount = static_cast<GLsizei>(inds.size());

    if (m_auraSphereVAO == 0) {
        glGenVertexArrays(1, &m_auraSphereVAO);
        glGenBuffers(1, &m_auraSphereVBO);
        glGenBuffers(1, &m_auraSphereEBO);
    }

    glBindVertexArray(m_auraSphereVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_auraSphereVBO);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(QVector3D), verts.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_auraSphereEBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, inds.size() * sizeof(uint32_t), inds.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(QVector3D), nullptr);
    glBindVertexArray(0);
}

void DeepDiveRender::createCloudNoiseTextures() {
    const unsigned int numThreads = std::max(1u, std::thread::hardware_concurrency());

    // 1. Low-frequency 3D Base Shape Texture (64^3 RGBA8)
    {
        constexpr int N = 64;
        std::vector<uint8_t> vol(static_cast<size_t>(N) * N * N * 4);
        std::vector<std::thread> workers;
        workers.reserve(numThreads);

        for (unsigned int t = 0; t < numThreads; ++t) {
            const int zStart = (t * N) / numThreads;
            const int zEnd   = ((t + 1) * N) / numThreads;
            workers.emplace_back([&, zStart, zEnd]() {
                for (int z = zStart; z < zEnd; ++z) {
                    const float w = (static_cast<float>(z) + 0.5f) / N;
                    for (int y = 0; y < N; ++y) {
                        const float v = (static_cast<float>(y) + 0.5f) / N;
                        for (int x = 0; x < N; ++x) {
                            const float u = (static_cast<float>(x) + 0.5f) / N;

                            const float pFbm = tileablePerlin3D(u, v, w,  4, 6101u) * 0.55f
                                               + tileablePerlin3D(u, v, w,  8, 6133u) * 0.30f
                                               + tileablePerlin3D(u, v, w, 16, 6173u) * 0.15f;

                            const float w4  = ProcMath::clamp(cloudRemap(tileableWorley3D(u, v, w,  4, 6203u), 0.18f, 0.85f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const float w8  = ProcMath::clamp(cloudRemap(tileableWorley3D(u, v, w,  8, 6247u), 0.18f, 0.85f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const float w16 = ProcMath::clamp(cloudRemap(tileableWorley3D(u, v, w, 16, 6287u), 0.18f, 0.85f, 0.0f, 1.0f), 0.0f, 1.0f);

                            const float wFbm = w4 * 0.625f + w8 * 0.25f + w16 * 0.125f;
                            const float perlinWorley = ProcMath::clamp(
                                cloudRemap(pFbm, (1.0f - wFbm) * 0.32f, 0.86f, 0.0f, 1.0f), 0.0f, 1.0f);

                            const size_t idx = (static_cast<size_t>(z) * N * N + static_cast<size_t>(y) * N + x) * 4;
                            vol[idx + 0] = static_cast<uint8_t>(perlinWorley * 255.0f);
                            vol[idx + 1] = static_cast<uint8_t>(w4  * 255.0f);
                            vol[idx + 2] = static_cast<uint8_t>(w8  * 255.0f);
                            vol[idx + 3] = static_cast<uint8_t>(w16 * 255.0f);
                        }
                    }
                }
            });
        }
        for (auto& th : workers) th.join();

        if (m_cloudShapeTex == 0) glGenTextures(1, &m_cloudShapeTex);
        glBindTexture(GL_TEXTURE_3D, m_cloudShapeTex);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, N, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, vol.data());
        glGenerateMipmap(GL_TEXTURE_3D);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    // 2. High-frequency 3D Detail Erosion Texture (32^3 RGBA8)
    {
        constexpr int N = 32;
        std::vector<uint8_t> vol(static_cast<size_t>(N) * N * N * 4);
        std::vector<std::thread> workers;
        workers.reserve(numThreads);

        for (unsigned int t = 0; t < numThreads; ++t) {
            const int zStart = (t * N) / numThreads;
            const int zEnd   = ((t + 1) * N) / numThreads;
            workers.emplace_back([&, zStart, zEnd]() {
                for (int z = zStart; z < zEnd; ++z) {
                    const float w = (static_cast<float>(z) + 0.5f) / N;
                    for (int y = 0; y < N; ++y) {
                        const float v = (static_cast<float>(y) + 0.5f) / N;
                        for (int x = 0; x < N; ++x) {
                            const float u = (static_cast<float>(x) + 0.5f) / N;
                            const float d4  = ProcMath::clamp(cloudRemap(tileableWorley3D(u, v, w,  4, 6421u), 0.18f, 0.85f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const float d8  = ProcMath::clamp(cloudRemap(tileableWorley3D(u, v, w,  8, 6469u), 0.18f, 0.85f, 0.0f, 1.0f), 0.0f, 1.0f);
                            const float d16 = ProcMath::clamp(cloudRemap(tileableWorley3D(u, v, w, 16, 6521u), 0.18f, 0.85f, 0.0f, 1.0f), 0.0f, 1.0f);

                            const size_t idx = (static_cast<size_t>(z) * N * N + static_cast<size_t>(y) * N + x) * 4;
                            vol[idx + 0] = static_cast<uint8_t>(d4  * 255.0f);
                            vol[idx + 1] = static_cast<uint8_t>(d8  * 255.0f);
                            vol[idx + 2] = static_cast<uint8_t>(d16 * 255.0f);
                            vol[idx + 3] = 255u;
                        }
                    }
                }
            });
        }
        for (auto& th : workers) th.join();

        if (m_cloudDetailTex == 0) glGenTextures(1, &m_cloudDetailTex);
        glBindTexture(GL_TEXTURE_3D, m_cloudDetailTex);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, N, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, vol.data());
        glGenerateMipmap(GL_TEXTURE_3D);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    // 3. 2D Tileable Weather Map (256^2 RGBA8)
    {
        constexpr int N = 256;
        std::vector<uint8_t> map(static_cast<size_t>(N) * N * 4);
        std::vector<std::thread> workers;
        workers.reserve(numThreads);

        for (unsigned int t = 0; t < numThreads; ++t) {
            const int yStart = (t * N) / numThreads;
            const int yEnd   = ((t + 1) * N) / numThreads;
            workers.emplace_back([&, yStart, yEnd]() {
                for (int y = yStart; y < yEnd; ++y) {
                    const float v = (static_cast<float>(y) + 0.5f) / N;
                    for (int x = 0; x < N; ++x) {
                        const float u = (static_cast<float>(x) + 0.5f) / N;

                        const float wu = ProcMath::fract(u + (tileablePerlin3D(u, v, 0.1f, 4, 7001u) - 0.5f) * 0.12f + 1.0f);
                        const float wv = ProcMath::fract(v + (tileablePerlin3D(u, v, 0.7f, 4, 7013u) - 0.5f) * 0.12f + 1.0f);

                        const float pMacro = tileablePerlin3D(wu, wv, 0.25f, 4, 7103u) * 0.65f
                                             + tileablePerlin3D(wu, wv, 0.25f, 8, 7127u) * 0.35f;
                        const float wCell  = tileableWorley2D(wu, wv, 8,  7187u) * 0.68f
                                            + tileableWorley2D(wu, wv, 16, 7193u) * 0.32f;
                        const float covRaw = pMacro * 0.44f + wCell * 0.56f;
                        const float coverage = ProcMath::smoothstep(0.55f, 0.80f, covRaw);

                        const float typeNoise = tileablePerlin3D(wu, wv, 0.65f, 4, 7211u) * 0.55f
                                                + tileableWorley2D(wu, wv, 8, 7237u) * 0.45f;
                        const float cloudType = ProcMath::clamp(coverage * 0.62f + typeNoise * 0.42f, 0.15f, 1.0f);

                        const float cu = ProcMath::fract(u + (tileablePerlin3D(u, v, 0.3f, 8, 7307u) - 0.5f) * 0.20f + 1.0f);
                        const float cv = ProcMath::fract(v + (tileablePerlin3D(u, v, 0.8f, 4, 7321u) - 0.5f) * 0.10f + 1.0f);
                        const float cirrusRaw = tileablePerlin3D(cu, cv, 0.5f,  8, 7333u) * 0.55f
                                                + tileablePerlin3D(cu, cv, 0.5f, 16, 7349u) * 0.30f
                                                + tileablePerlin3D(cu, cv, 0.5f, 32, 7369u) * 0.15f;
                        const float cirrus = ProcMath::smoothstep(0.66f, 0.88f, cirrusRaw);

                        const float moisture = 0.72f + 0.28f * tileablePerlin3D(wu, wv, 0.9f, 8, 7411u);

                        const size_t idx = (static_cast<size_t>(y) * N + x) * 4;
                        map[idx + 0] = static_cast<uint8_t>(ProcMath::clamp(coverage,  0.0f, 1.0f) * 255.0f);
                        map[idx + 1] = static_cast<uint8_t>(ProcMath::clamp(cloudType, 0.0f, 1.0f) * 255.0f);
                        map[idx + 2] = static_cast<uint8_t>(ProcMath::clamp(cirrus,    0.0f, 1.0f) * 255.0f);
                        map[idx + 3] = static_cast<uint8_t>(ProcMath::clamp(moisture,  0.0f, 1.0f) * 255.0f);
                    }
                }
            });
        }
        for (auto& th : workers) th.join();

        if (m_cloudWeatherTex == 0) glGenTextures(1, &m_cloudWeatherTex);
        glBindTexture(GL_TEXTURE_2D, m_cloudWeatherTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, map.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    glBindTexture(GL_TEXTURE_3D, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

std::vector<uint8_t> DeepDiveRender::generateRockTextureData(int size) {
    const int N = size;
    std::vector<float> heightMap(static_cast<size_t>(N) * N);
    std::vector<float> cavityMap(static_cast<size_t>(N) * N);

    const unsigned int numThreads = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> workers;
    workers.reserve(numThreads);

    for (unsigned int t = 0; t < numThreads; ++t) {
        const int yStart = (t * N) / numThreads;
        const int yEnd   = ((t + 1) * N) / numThreads;
        workers.emplace_back([&, yStart, yEnd]() {
            for (int y = yStart; y < yEnd; ++y) {
                const float v = static_cast<float>(y) / N;
                for (int x = 0; x < N; ++x) {
                    const float u = static_cast<float>(x) / N;

                    const float wU = (ProcMath::tileableNoise2D(u, v, 4, 113u) - 0.5f) * 0.14f
                                     + (ProcMath::tileableNoise2D(u, v, 8, 127u) - 0.5f) * 0.06f;
                    const float wV = (ProcMath::tileableNoise2D(u, v, 4, 131u) - 0.5f) * 0.14f
                                     + (ProcMath::tileableNoise2D(u, v, 8, 137u) - 0.5f) * 0.06f;
                    const float wu = ProcMath::fract(u + wU + 1.0f);
                    const float wv = ProcMath::fract(v + wV + 1.0f);

                    float fbmVal = 0.0f;
                    fbmVal += 0.30f * ProcMath::tileableNoise2D(wu, wv, 8,   101u);
                    fbmVal += 0.24f * ProcMath::tileableNoise2D(wu, wv, 16,  202u);
                    fbmVal += 0.18f * ProcMath::tileableNoise2D(u,  v,  32,  303u);
                    fbmVal += 0.13f * ProcMath::tileableNoise2D(u,  v,  64,  404u);
                    fbmVal += 0.09f * ProcMath::tileableNoise2D(u,  v,  128, 505u);
                    fbmVal += 0.06f * ProcMath::tileableNoise2D(u,  v,  256, 606u);

                    const float grain = ProcMath::tileableNoise2D(wu, wv, 12, 653u) * 0.65f
                                        + ProcMath::tileableNoise2D(u,  v,  48, 677u) * 0.35f;

                    const float vor1 = ProcMath::tileableVoronoi2D(wu, wv, 4,  707u);
                    const float vor2 = ProcMath::tileableVoronoi2D(wu, wv, 12, 808u);
                    const float vor3 = ProcMath::tileableVoronoi2D(wu, wv, 32, 909u);
                    const float crackMain = ProcMath::smoothstep(0.015f, 0.14f, vor1);
                    const float crackMed  = ProcMath::smoothstep(0.015f, 0.16f, vor2);
                    const float crackFine = ProcMath::smoothstep(0.02f,  0.18f, vor3);

                    const float cavity = ProcMath::clamp(crackMain * 0.52f + crackMed * 0.30f + crackFine * 0.18f, 0.0f, 1.0f);
                    const float h = ProcMath::clamp(fbmVal * 0.56f + grain * 0.16f + cavity * 0.28f, 0.0f, 1.0f);

                    const size_t idx = static_cast<size_t>(y) * N + x;
                    heightMap[idx] = h;
                    cavityMap[idx] = cavity;
                }
            }
        });
    }
    for (auto& th : workers) th.join();

    std::vector<uint8_t> rgba(static_cast<size_t>(N) * N * 4);
    const int mask = N - 1;
    const float normalStrength = 8.2f;

    for (int y = 0; y < N; ++y) {
        const int yU = (y - 1) & mask;
        const int yD = (y + 1) & mask;
        for (int x = 0; x < N; ++x) {
            const int xL = (x - 1) & mask;
            const int xR = (x + 1) & mask;

            const float hTL = heightMap[static_cast<size_t>(yU) * N + xL];
            const float hT  = heightMap[static_cast<size_t>(yU) * N + x ];
            const float hTR = heightMap[static_cast<size_t>(yU) * N + xR];
            const float hL  = heightMap[static_cast<size_t>(y ) * N + xL];
            const float hR  = heightMap[static_cast<size_t>(y ) * N + xR];
            const float hBL = heightMap[static_cast<size_t>(yD) * N + xL];
            const float hB  = heightMap[static_cast<size_t>(yD) * N + x ];
            const float hBR = heightMap[static_cast<size_t>(yD) * N + xR];

            const float dx = ((hTL + 2.0f * hL + hBL) - (hTR + 2.0f * hR + hBR)) * 0.25f;
            const float dy = ((hTL + 2.0f * hT + hTR) - (hBL + 2.0f * hB + hBR)) * 0.25f;

            QVector3D norm(dx * normalStrength, dy * normalStrength, 1.0f);
            norm.normalize();

            const size_t pIdx = static_cast<size_t>(y) * N + x;
            const size_t idx  = pIdx * 4;
            rgba[idx + 0] = static_cast<uint8_t>(ProcMath::clamp(norm.x() * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
            rgba[idx + 1] = static_cast<uint8_t>(ProcMath::clamp(norm.y() * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
            rgba[idx + 2] = static_cast<uint8_t>(cavityMap[pIdx] * 255.0f);
            rgba[idx + 3] = static_cast<uint8_t>(heightMap[pIdx] * 255.0f);
        }
    }

    return rgba;
}

void DeepDiveRender::uploadRockTexture(const std::vector<uint8_t>& rgba, int size) {
    if (m_rockTex == 0) {
        glGenTextures(1, &m_rockTex);
    }
    glBindTexture(GL_TEXTURE_2D, m_rockTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    constexpr GLenum GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT_VAL = 0x84FF;
    constexpr GLenum GL_TEXTURE_MAX_ANISOTROPY_EXT_VAL = 0x84FE;
    GLfloat maxAniso = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT_VAL, &maxAniso);
    if (maxAniso > 1.0f) {
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT_VAL, std::min(maxAniso, 16.0f));
    }
}

void DeepDiveRender::destroyPostProcessBuffers() {
    if (m_msaaFBO) glDeleteFramebuffers(1, &m_msaaFBO);
    if (m_msaaColorRBO) glDeleteRenderbuffers(1, &m_msaaColorRBO);
    if (m_msaaDepthRBO) glDeleteRenderbuffers(1, &m_msaaDepthRBO);

    if (m_resolveFBO) glDeleteFramebuffers(1, &m_resolveFBO);
    if (m_sceneColorTex) glDeleteTextures(1, &m_sceneColorTex);
    if (m_sceneDepthTex) glDeleteTextures(1, &m_sceneDepthTex);

    if (m_bloomFBO[0]) glDeleteFramebuffers(2, m_bloomFBO);
    if (m_bloomTex[0]) glDeleteTextures(2, m_bloomTex);

    if (m_hdrBloomFBO[0]) glDeleteFramebuffers(HDR_BLOOM_MIPS, m_hdrBloomFBO);
    if (m_hdrBloomTex[0]) glDeleteTextures(HDR_BLOOM_MIPS, m_hdrBloomTex);

    for (int v = 0; v < MAX_VIEWS; ++v) {
        if (m_exposureFBO[v][0]) glDeleteFramebuffers(2, m_exposureFBO[v]);
        if (m_exposureTex[v][0]) glDeleteTextures(2, m_exposureTex[v]);
        m_exposureFBO[v][0] = m_exposureFBO[v][1] = 0;
        m_exposureTex[v][0] = m_exposureTex[v][1] = 0;
        m_exposureIdx[v] = 0;
        m_exposureInitialized[v] = false;
    }

    m_msaaFBO = m_msaaColorRBO = m_msaaDepthRBO = 0;
    m_resolveFBO = m_sceneColorTex = m_sceneDepthTex = 0;
    m_bloomFBO[0] = m_bloomFBO[1] = m_bloomTex[0] = m_bloomTex[1] = 0;
    for (int i = 0; i < HDR_BLOOM_MIPS; ++i) {
        m_hdrBloomFBO[i] = m_hdrBloomTex[i] = 0;
        m_hdrBloomW[i] = m_hdrBloomH[i] = 0;
    }
    m_fbWidth = m_fbHeight = 0;
}

void DeepDiveRender::resize(int physW, int physH) {
    resizePostProcessBuffers(physW, physH);
}

void DeepDiveRender::resizePostProcessBuffers(int physW, int physH) {
    physW = std::max(64, physW);
    physH = std::max(64, physH);
    if (physW == m_fbWidth && physH == m_fbHeight && m_msaaFBO != 0) return;

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    destroyPostProcessBuffers();
    m_fbWidth = physW;
    m_fbHeight = physH;

    glGenFramebuffers(1, &m_msaaFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFBO);

    glGenRenderbuffers(1, &m_msaaColorRBO);
    glBindRenderbuffer(GL_RENDERBUFFER, m_msaaColorRBO);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_activeSamples, GL_RGBA16F, physW, physH);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_msaaColorRBO);

    glGenRenderbuffers(1, &m_msaaDepthRBO);
    glBindRenderbuffer(GL_RENDERBUFFER, m_msaaDepthRBO);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, m_activeSamples, GL_DEPTH_COMPONENT24, physW, physH);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_msaaDepthRBO);

    glGenFramebuffers(1, &m_resolveFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, m_resolveFBO);

    glGenTextures(1, &m_sceneColorTex);
    glBindTexture(GL_TEXTURE_2D, m_sceneColorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, physW, physH, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_2D);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_sceneColorTex, 0);

    glGenTextures(1, &m_sceneDepthTex);
    glBindTexture(GL_TEXTURE_2D, m_sceneDepthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, physW, physH, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_sceneDepthTex, 0);

    // Underwater half-res scatter blur buffers
    const int halfW = std::max(32, physW / 2);
    const int halfH = std::max(32, physH / 2);
    glGenFramebuffers(2, m_bloomFBO);
    glGenTextures(2, m_bloomTex);
    for (int i = 0; i < 2; ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_bloomFBO[i]);
        glBindTexture(GL_TEXTURE_2D, m_bloomTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, halfW, halfH, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_bloomTex[i], 0);
    }

    // Above-water 5-cascade HDR bloom pyramid
    glGenFramebuffers(HDR_BLOOM_MIPS, m_hdrBloomFBO);
    glGenTextures(HDR_BLOOM_MIPS, m_hdrBloomTex);
    int mipW = physW;
    int mipH = physH;
    for (int i = 0; i < HDR_BLOOM_MIPS; ++i) {
        mipW = std::max(8, mipW / 2);
        mipH = std::max(8, mipH / 2);
        m_hdrBloomW[i] = mipW;
        m_hdrBloomH[i] = mipH;

        glBindFramebuffer(GL_FRAMEBUFFER, m_hdrBloomFBO[i]);
        glBindTexture(GL_TEXTURE_2D, m_hdrBloomTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, mipW, mipH, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_hdrBloomTex[i], 0);
    }

    // Independent per-view 1x1 GPU ping-pong auto-exposure textures
    for (int v = 0; v < MAX_VIEWS; ++v) {
        glGenFramebuffers(2, m_exposureFBO[v]);
        glGenTextures(2, m_exposureTex[v]);
        for (int i = 0; i < 2; ++i) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_exposureFBO[v][i]);
            glBindTexture(GL_TEXTURE_2D, m_exposureTex[v][i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_exposureTex[v][i], 0);
        }
        m_exposureIdx[v] = 0;
        m_exposureInitialized[v] = false;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
}

// ============================================================================
// PROCEDURAL DIVER MESH BUFFERS (64-BONE SKELETAL SKINNING)
// ============================================================================

void DeepDiveRender::initDiverMeshes() {
    const DiverMeshData maleMesh   = DiverMeshGenerator::generate(DiverGender::Male);
    const DiverMeshData femaleMesh = DiverMeshGenerator::generate(DiverGender::Female);
    setupDiverMeshBuffers(m_diverMaleBuf,   maleMesh);
    setupDiverMeshBuffers(m_diverFemaleBuf, femaleMesh);
}

void DeepDiveRender::setupDiverMeshBuffers(DiverMeshBuffers& buf, const DiverMeshData& mesh) {
    if (buf.vao == 0) {
        glGenVertexArrays(1, &buf.vao);
        glGenBuffers(1, &buf.vbo);
        glGenBuffers(1, &buf.ebo);
    }

    buf.indexCount = static_cast<GLsizei>(mesh.indices.size());

    glBindVertexArray(buf.vao);

    glBindBuffer(GL_ARRAY_BUFFER, buf.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 mesh.vertices.size() * sizeof(DiverVertex),
                 mesh.vertices.empty() ? nullptr : mesh.vertices.data(),
                 GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buf.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 mesh.indices.size() * sizeof(uint32_t),
                 mesh.indices.empty() ? nullptr : mesh.indices.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DiverVertex),
                          reinterpret_cast<void*>(offsetof(DiverVertex, pos)));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(DiverVertex),
                          reinterpret_cast<void*>(offsetof(DiverVertex, normal)));

    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(DiverVertex),
                          reinterpret_cast<void*>(offsetof(DiverVertex, color)));

    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(DiverVertex),
                          reinterpret_cast<void*>(offsetof(DiverVertex, materialId)));

    // Integer attribute (uvec4 aBoneIds) MUST use glVertexAttribIPointer
    glEnableVertexAttribArray(4);
    glVertexAttribIPointer(4, 4, GL_UNSIGNED_BYTE, sizeof(DiverVertex),
                           reinterpret_cast<void*>(offsetof(DiverVertex, boneIds)));

    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(DiverVertex),
                          reinterpret_cast<void*>(offsetof(DiverVertex, boneWeights)));

    glBindVertexArray(0);
}

void DeepDiveRender::deleteDiverMeshBuffers(DiverMeshBuffers& buf) {
    if (buf.vao) glDeleteVertexArrays(1, &buf.vao);
    if (buf.vbo) glDeleteBuffers(1, &buf.vbo);
    if (buf.ebo) glDeleteBuffers(1, &buf.ebo);
    buf = {};
}
