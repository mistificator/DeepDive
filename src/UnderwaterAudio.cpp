#include "UnderwaterAudio.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float PI     = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

constexpr float kStartFadeInSec        = 0.75f;
constexpr float kResumeFadeInSec       = 0.42f;
constexpr float kPauseFadeOutSec       = 0.28f;
constexpr float kMusicMuteFadeSec      = 0.55f;
constexpr float kMusicSurfaceFadeOut   = 0.55f;
constexpr float kMusicSubmergeFadeIn   = 0.85f;
constexpr float kMusicBusLevel         = 0.78f;
constexpr float kDeviceSwitchFadeInSec = 0.18f;

constexpr int kDeviceDebounceMs    = 180;
constexpr int kAudioBufferUs       = 60000; // 60 мс буфер для стабильности без задержек
constexpr int kMaxOpenRetries      = 4;
constexpr std::array<int, kMaxOpenRetries> kRetryDelaysMs = {350, 700, 1500, 3000};

inline float smoothFadeCurve(float x) {
    const float t = std::clamp(x, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float smoothAlpha(float dt, float tauSec) {
    return 1.0f - std::exp(-dt / std::max(1e-6f, tauSec));
}

inline void wrapPhase(float& phase) {
    if (phase >= TWO_PI) {
        phase = std::fmod(phase, TWO_PI);
    }
}

QAudioFormat makeDefaultFormat() {
    QAudioFormat fmt;
    fmt.setSampleRate(48000);
    fmt.setChannelCount(2);
    fmt.setSampleFormat(QAudioFormat::Float);
    return fmt;
}
} // namespace

// ============================================================================
// UnderwaterSynthDevice
// ============================================================================

UnderwaterSynthDevice::UnderwaterSynthDevice(const QAudioFormat& format, QObject* parent)
    : QIODevice(parent) {
    reconfigure(format.isValid() ? format : makeDefaultFormat(), false);
}

void UnderwaterSynthDevice::reconfigure(const QAudioFormat& format, bool smoothDeviceFadeIn) {
    const QAudioFormat validFmt = format.isValid() ? format : makeDefaultFormat();
    const int newSampleRate = std::clamp(validFmt.sampleRate(), 8000, 384000);
    const bool sampleRateChanged = (newSampleRate != m_sampleRate) || m_delayBufL.empty();

    m_format = validFmt;
    m_sampleRate = newSampleRate;

    if (sampleRateChanged) {
        m_ambientMusic.prepare(m_sampleRate);
    }
    if (sampleRateChanged || smoothDeviceFadeIn) {
        resetFiltersAndDelayLines();
    }

    if (smoothDeviceFadeIn) {
        // Короткий мягкий fade-in на новом устройстве без щелчка в наушниках
        m_switchFadeRamp = 0.0f;
    } else {
        m_switchFadeRamp = 1.0f;
    }
}

void UnderwaterSynthDevice::resetFiltersAndDelayLines() {
    m_brownL = 0.0f;
    m_brownR = 0.0f;
    m_rumbleFilterL.reset();
    m_rumbleFilterR.reset();
    m_whooshFilterL.reset();
    m_whooshFilterR.reset();
    m_scubaInhaleFilterL.reset();
    m_scubaInhaleFilterR.reset();
    m_scubaExhaleFilterL.reset();
    m_scubaExhaleFilterR.reset();
    m_surfBodyFilterL.reset();
    m_surfBodyFilterR.reset();
    m_surfFoamFilterL.reset();
    m_surfFoamFilterR.reset();
    m_windFilterL.reset();
    m_windFilterR.reset();

    for (auto& g : m_seagulls) {
        g.formant.reset();
    }
    for (auto& sp : m_splashes) {
        sp.filterL.reset();
        sp.filterR.reset();
    }

    m_ambientMusic.resetEffects();

    // Буферы задержки для подводного эха (~390 мс левый, ~530 мс правый)
    const size_t delayLenL = std::max<size_t>(1, static_cast<size_t>(m_sampleRate * 0.39f));
    const size_t delayLenR = std::max<size_t>(1, static_cast<size_t>(m_sampleRate * 0.53f));
    m_delayBufL.assign(delayLenL, 0.0f);
    m_delayBufR.assign(delayLenR, 0.0f);
    m_delayIdxL = 0;
    m_delayIdxR = 0;
    m_delayLpL = 0.0f;
    m_delayLpR = 0.0f;
}

void UnderwaterSynthDevice::setParameters(float depthFactor, float swimSpeed, int biomeIndex,
                                          bool aboveWater, float timeScale) {
    m_depthFactor.store(std::clamp(depthFactor, 0.0f, 1.0f), std::memory_order_relaxed);
    m_swimSpeed.store(std::clamp(swimSpeed, 0.0f, 1.0f), std::memory_order_relaxed);
    m_biomeIndex.store(std::clamp(biomeIndex, 0, 2), std::memory_order_relaxed);
    m_aboveWater.store(aboveWater ? 1.0f : 0.0f, std::memory_order_relaxed);
    m_timeScale.store(std::clamp(timeScale, 0.2f, 1.0f), std::memory_order_relaxed);
}

void UnderwaterSynthDevice::setWorldSeed(uint32_t seed) {
    m_ambientMusic.setWorldSeed(seed);
}

void UnderwaterSynthDevice::setDiverBreathing(bool active, bool exhaling, float breathPhase) {
    m_diverActive.store(active ? 1.0f : 0.0f, std::memory_order_relaxed);
    m_diverExhaling.store(exhaling ? 1 : 0, std::memory_order_relaxed);
    m_diverBreathPhase.store(breathPhase, std::memory_order_relaxed);
}

void UnderwaterSynthDevice::setMasterVolume(float volume) {
    m_masterVolume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

void UnderwaterSynthDevice::setMusicMuted(bool muted) {
    m_musicMuted.store(muted, std::memory_order_relaxed);
}

void UnderwaterSynthDevice::setPaused(bool paused) {
    m_paused.store(paused, std::memory_order_relaxed);
}

void UnderwaterSynthDevice::triggerWhaleCall() {
    m_manualWhaleReq.store(true, std::memory_order_relaxed);
}

void UnderwaterSynthDevice::triggerSplash(bool exitingWater, float intensity) {
    m_splashReqIntensity.store(std::clamp(intensity, 0.2f, 1.0f), std::memory_order_relaxed);
    m_splashReqType.store(exitingWater ? 1 : 2, std::memory_order_release);
}

float UnderwaterSynthDevice::nextRandom01() {
    m_rngState ^= m_rngState << 13u;
    m_rngState ^= m_rngState >> 17u;
    m_rngState ^= m_rngState << 5u;
    return static_cast<float>(m_rngState & 0x00FFFFFFu) / 16777215.0f;
}

void UnderwaterSynthDevice::BiquadSVF::process(float input, float cutoffNorm, float q,
                                               float& outLow, float& outBand, float* outHigh) {
    cutoffNorm = std::clamp(cutoffNorm, 0.001f, 0.46f);
    q = std::max(q, 0.35f);

    if (!std::isfinite(low) || !std::isfinite(band)) {
        low = 0.0f;
        band = 0.0f;
    }

    low += cutoffNorm * band;
    const float high = input - low - q * band;
    band += cutoffNorm * high;

    // Подавление субнормальных чисел (denormals) для стабильного CPU на тихих фрагментах
    if (std::abs(low) < 1e-20f) low = 0.0f;
    if (std::abs(band) < 1e-20f) band = 0.0f;

    outLow = low;
    outBand = band;
    if (outHigh) *outHigh = high;
}

void UnderwaterSynthDevice::spawnBubble(float swimSpeed) {
    for (auto& b : m_bubbles) {
        if (!b.active) {
            b.active = true;
            b.phase = 0.0f;
            b.freq = 220.0f + nextRandom01() * 340.0f;
            b.chirpRate = 9.0f + nextRandom01() * 14.0f;
            b.env = 1.0f;
            const float durationSec = 0.035f + nextRandom01() * 0.055f;
            b.decay = std::exp(-4.5f / (durationSec * static_cast<float>(m_sampleRate)));
            b.pan = 0.15f + nextRandom01() * 0.70f;
            b.gain = (0.045f + nextRandom01() * 0.055f) * (1.0f + swimSpeed * 0.5f);
            break;
        }
    }
}

void UnderwaterSynthDevice::startWhaleCall() {
    m_whale.active = true;
    m_whale.age = 0.0f;
    m_whale.duration = 3.2f + nextRandom01() * 2.4f;
    m_whale.phase1 = 0.0f;
    m_whale.phase2 = 0.0f;
    m_whale.phase3 = 0.0f;
    m_whale.vibratoPhase = 0.0f;
    m_whale.contourType = static_cast<int>(nextRandom01() * 3.0f) % 3;

    const float basePitch = 135.0f + nextRandom01() * 115.0f;
    m_whale.startFreq = basePitch;
    m_whale.midFreq   = basePitch * (1.28f + nextRandom01() * 0.35f);
    m_whale.endFreq   = basePitch * (0.68f + nextRandom01() * 0.20f);
    m_whale.pan       = 0.15f + nextRandom01() * 0.70f;
}

void UnderwaterSynthDevice::startSeagullCall() {
    for (auto& g : m_seagulls) {
        if (!g.active) {
            g.active = true;
            g.age = 0.0f;
            g.pauseTimer = 0.0f;
            g.syllablesLeft = 1 + (static_cast<int>(nextRandom01() * 3.0f) % 3); // 1..3 слога
            g.duration = (g.syllablesLeft == 1)
                             ? (0.48f + nextRandom01() * 0.28f)
                             : (0.24f + nextRandom01() * 0.14f);
            g.phase = 0.0f;
            g.raspPhase = 0.0f;
            g.startFreq = 1950.0f + nextRandom01() * 580.0f;
            g.endFreq   = g.startFreq * (0.62f + nextRandom01() * 0.12f);
            g.pan       = 0.10f + nextRandom01() * 0.80f;
            g.gain      = 0.085f + nextRandom01() * 0.060f;
            g.formant.reset();
            break;
        }
    }
}

void UnderwaterSynthDevice::startSplash(bool exitingWater, float intensity) {
    // Выбираем свободный слот, либо переиспользуем самый старый всплеск
    SplashVoice* slot = &m_splashes[0];
    for (auto& s : m_splashes) {
        if (!s.active) {
            slot = &s;
            break;
        }
        if (s.age > slot->age) {
            slot = &s;
        }
    }

    slot->active = true;
    slot->exitingWater = exitingWater;
    slot->age = 0.0f;
    slot->duration = exitingWater ? (0.72f + intensity * 0.28f) : (0.82f + intensity * 0.32f);
    slot->intensity = std::clamp(intensity, 0.25f, 1.0f);
    slot->thumpPhase = 0.0f;
    slot->filterL.reset();
    slot->filterR.reset();

    // При приводнении сразу порождаем вихрь подводных пузырьков
    if (!exitingWater) {
        const int burst = 3 + static_cast<int>(intensity * 4.0f);
        for (int i = 0; i < burst; ++i) {
            spawnBubble(0.95f);
        }
    }
}

void UnderwaterSynthDevice::fillSilence(char* dst, int frames, int frameBytes,
                                        QAudioFormat::SampleFormat fmt) {
    if (frames <= 0 || frameBytes <= 0) return;
    const size_t totalBytes = static_cast<size_t>(frames) * static_cast<size_t>(frameBytes);
    const int fillByte = (fmt == QAudioFormat::UInt8) ? 0x80 : 0x00;
    std::memset(dst, fillByte, totalBytes);
}

void UnderwaterSynthDevice::writeFrame(char* dst, float left, float right,
                                       int channels, QAudioFormat::SampleFormat fmt) {
    const float clampedL = std::clamp(left, -1.0f, 1.0f);
    const float clampedR = std::clamp(right, -1.0f, 1.0f);
    const float mono = 0.5f * (clampedL + clampedR);

    switch (fmt) {
    case QAudioFormat::Float: {
        if (channels == 1) {
            std::memcpy(dst, &mono, sizeof(float));
        } else {
            std::memcpy(dst, &clampedL, sizeof(float));
            std::memcpy(dst + sizeof(float), &clampedR, sizeof(float));
        }
        break;
    }
    case QAudioFormat::Int32: {
        // 2147483520.0 (а не INT32_MAX) исключает переполнение при округлении
        constexpr double kInt32Scale = 2147483520.0;
        if (channels == 1) {
            const qint32 s = static_cast<qint32>(std::llround(static_cast<double>(mono) * kInt32Scale));
            std::memcpy(dst, &s, sizeof(qint32));
        } else {
            const qint32 sL = static_cast<qint32>(std::llround(static_cast<double>(clampedL) * kInt32Scale));
            const qint32 sR = static_cast<qint32>(std::llround(static_cast<double>(clampedR) * kInt32Scale));
            std::memcpy(dst, &sL, sizeof(qint32));
            std::memcpy(dst + sizeof(qint32), &sR, sizeof(qint32));
        }
        break;
    }
    case QAudioFormat::Int16: {
        constexpr float kInt16Scale = 32760.0f;
        if (channels == 1) {
            const qint16 s = static_cast<qint16>(std::lround(mono * kInt16Scale));
            std::memcpy(dst, &s, sizeof(qint16));
        } else {
            const qint16 sL = static_cast<qint16>(std::lround(clampedL * kInt16Scale));
            const qint16 sR = static_cast<qint16>(std::lround(clampedR * kInt16Scale));
            std::memcpy(dst, &sL, sizeof(qint16));
            std::memcpy(dst + sizeof(qint16), &sR, sizeof(qint16));
        }
        break;
    }
    case QAudioFormat::UInt8: {
        auto toU8 = [](float v) -> quint8 {
            return static_cast<quint8>(std::clamp(std::lround((v * 0.5f + 0.5f) * 255.0f), 0L, 255L));
        };
        if (channels == 1) {
            const quint8 s = toU8(mono);
            std::memcpy(dst, &s, sizeof(quint8));
        } else {
            const quint8 sL = toU8(clampedL);
            const quint8 sR = toU8(clampedR);
            std::memcpy(dst, &sL, sizeof(quint8));
            std::memcpy(dst + sizeof(quint8), &sR, sizeof(quint8));
        }
        break;
    }
    default:
        break;
    }
}

void UnderwaterSynthDevice::renderUnderwaterSample(const StepCoeffs& c, float whiteL, float whiteR,
                                                   float uwMix, const float* chord, float legacyPadGain,
                                                   float targetDiverActive, bool diverExhalingNow,
                                                   float diverBreathPh,
                                                   float& outL, float& outR) {
    // Инвариантный к частоте дискретизации броуновский шум (одинаковые АЧХ и громкость на 44.1..192 кГц)
    m_brownL += c.brownAlpha * (whiteL * c.brownNoiseGain - m_brownL);
    m_brownR += c.brownAlpha * (whiteR * c.brownNoiseGain - m_brownR);

    const float waveLfoL = 0.5f + 0.5f * std::sin(static_cast<float>(m_dspTime * 0.55));
    const float waveLfoR = 0.5f + 0.5f * std::cos(static_cast<float>(m_dspTime * 0.43 + 1.2));

    const float rumbleCutoffHz = (65.0f + (1.0f - m_smoothDepth) * 95.0f) + waveLfoL * 45.0f;
    const float rumbleCutNorm  = TWO_PI * rumbleCutoffHz * c.invSampleRate;

    float rumLowL = 0.0f, rumBandL = 0.0f;
    float rumLowR = 0.0f, rumBandR = 0.0f;
    m_rumbleFilterL.process(m_brownL * 2.8f, rumbleCutNorm, 0.65f, rumLowL, rumBandL);
    m_rumbleFilterR.process(m_brownR * 2.8f, rumbleCutNorm * (0.9f + 0.2f * waveLfoR), 0.65f, rumLowR, rumBandR);

    const float whooshHz = 160.0f + m_smoothSpeed * 320.0f;
    const float whooshCutNorm = TWO_PI * whooshHz * c.invSampleRate;
    float whLowL = 0.0f, whBandL = 0.0f;
    float whLowR = 0.0f, whBandR = 0.0f;
    m_whooshFilterL.process(whiteL, whooshCutNorm, 0.45f, whLowL, whBandL);
    m_whooshFilterR.process(whiteR, whooshCutNorm, 0.45f, whLowR, whBandR);

    const float swimGain = m_smoothSpeed * 0.16f;
    float uwDryL = rumLowL * 0.38f + (whBandL * 0.7f + whLowL * 0.3f) * swimGain;
    float uwDryR = rumLowR * 0.38f + (whBandR * 0.7f + whLowR * 0.3f) * swimGain;

    float fxSendL = 0.0f;
    float fxSendR = 0.0f;

    // Дыхание через регулятор акваланга (мягкий вдох клапана + пузырящийся выдох в такт DiverAnimator)
    m_smoothDiverActive += (targetDiverActive - m_smoothDiverActive) * c.scubaAlpha;
    const float bNorm = std::clamp(diverBreathPh / TWO_PI, 0.0f, 1.0f);
    float targetInhale = 0.0f;
    float targetExhale = 0.0f;
    if (m_smoothDiverActive > 0.01f && uwMix > 0.25f) {
        if (bNorm < 0.40f) {
            targetInhale = std::sin((bNorm / 0.40f) * PI);
        } else if (diverExhalingNow) {
            const float uEx = std::clamp((bNorm - 0.40f) / 0.432f, 0.0f, 1.0f);
            targetExhale = std::sin(uEx * PI);
        }
    }
    m_smoothInhaleEnv += (targetInhale - m_smoothInhaleEnv) * c.scubaAlpha;
    m_smoothExhaleEnv += (targetExhale - m_smoothExhaleEnv) * c.scubaAlpha;

    if (m_smoothDiverActive > 0.25f && uwMix > 0.30f) {
        if (diverExhalingNow && !m_prevDiverExhale) {
            for (int k = 0; k < 3; ++k) {
                spawnBubble(0.85f);
            }
        }
        if (m_smoothExhaleEnv > 0.08f) {
            const float scubaBubbleRate = 18.0f * m_smoothExhaleEnv * m_smoothDiverActive;
            if (nextRandom01() < scubaBubbleRate * c.dt) {
                spawnBubble(0.75f);
            }
        }
    }
    m_prevDiverExhale = diverExhalingNow && (m_smoothDiverActive > 0.25f);

    if (m_smoothDiverActive > 0.005f) {
        // Вдох через вторую ступень (приглушённый шип воздуха сквозь клапан)
        const float inhCut = TWO_PI * (980.0f + m_smoothInhaleEnv * 520.0f) * c.invSampleRate;
        float inLowL = 0.0f, inBandL = 0.0f, inLowR = 0.0f, inBandR = 0.0f;
        m_scubaInhaleFilterL.process(whiteL, inhCut, 0.58f, inLowL, inBandL);
        m_scubaInhaleFilterR.process(whiteR, inhCut * 1.03f, 0.58f, inLowR, inBandR);
        const float inhGain = 0.044f * m_smoothInhaleEnv * m_smoothDiverActive;

        // Выдох в дефлекторы (мягкий бурлящий поток низких и средних частот)
        const float exhFlutter = 0.72f + 0.28f * std::sin(static_cast<float>(m_dspTime * 34.0));
        const float exhCut = TWO_PI * (240.0f + m_smoothExhaleEnv * 210.0f) * c.invSampleRate;
        float exLowL = 0.0f, exBandL = 0.0f, exLowR = 0.0f, exBandR = 0.0f;
        m_scubaExhaleFilterL.process(whiteL, exhCut, 0.65f, exLowL, exBandL);
        m_scubaExhaleFilterR.process(whiteR, exhCut * 0.96f, 0.65f, exLowR, exBandR);
        const float exhGain = 0.072f * m_smoothExhaleEnv * exhFlutter * m_smoothDiverActive;

        const float scubaL = (inBandL * 0.85f + inLowL * 0.15f) * inhGain
                             + (exLowL * 0.45f + exBandL * 0.65f) * exhGain;
        const float scubaR = (inBandR * 0.85f + inLowR * 0.15f) * inhGain
                             + (exLowR * 0.45f + exBandR * 0.65f) * exhGain;
        uwDryL  += scubaL;
        uwDryR  += scubaR;
        fxSendL += scubaL * 0.35f;
        fxSendR += scubaR * 0.35f;
    }

    // Полифонические пузырьки (спавнятся только под водой)
    if (uwMix > 0.25f) {
        const float bubbleRatePerSec = (1.6f + m_smoothSpeed * 5.5f) * uwMix;
        if (nextRandom01() < bubbleRatePerSec * c.dt) {
            spawnBubble(m_smoothSpeed);
        }
    }

    for (auto& b : m_bubbles) {
        if (!b.active) continue;
        b.env *= b.decay;
        if (b.env < 0.0008f) {
            b.active = false;
            continue;
        }
        const float currentFreq = b.freq * (1.0f + (1.0f - b.env) * b.chirpRate * 0.08f);
        b.phase += TWO_PI * currentFreq * c.dt;
        wrapPhase(b.phase);

        const float attack = std::min(1.0f, (1.0f - b.env) * 14.0f);
        const float sig = (std::sin(b.phase) + 0.25f * std::sin(b.phase * 2.0f)) * b.env * attack * b.gain;

        uwDryL  += sig * (1.0f - b.pan);
        uwDryR  += sig * b.pan;
        fxSendL += sig * (1.0f - b.pan) * 0.65f;
        fxSendR += sig * b.pan * 0.65f;
    }

    // Пение китов (приглушённо продолжается под водой)
    m_nextWhaleTimer -= c.dt;
    if (m_nextWhaleTimer <= 0.0f && !m_whale.active) {
        startWhaleCall();
        m_nextWhaleTimer = 11.0f + nextRandom01() * 11.0f;
    }

    if (m_whale.active) {
        m_whale.age += c.dt;
        const float u = m_whale.age / m_whale.duration;
        if (u >= 1.0f) {
            m_whale.active = false;
        } else {
            float env = std::sin(u * PI);
            env = env * env * std::min(1.0f, u * 5.0f);

            float pitch = m_whale.startFreq;
            if (m_whale.contourType == 0) {
                pitch = m_whale.startFreq + (m_whale.endFreq - m_whale.startFreq) * std::pow(u, 0.7f);
            } else if (m_whale.contourType == 1) {
                const float arch = std::sin(u * PI);
                pitch = m_whale.startFreq * (1.0f - arch) + m_whale.midFreq * arch;
            } else {
                pitch = m_whale.startFreq + std::sin(u * TWO_PI * 1.5f) * 45.0f - u * 35.0f;
            }

            m_whale.vibratoPhase += TWO_PI * 4.8f * c.dt;
            wrapPhase(m_whale.vibratoPhase);
            pitch += std::sin(m_whale.vibratoPhase) * 3.5f * u;

            m_whale.phase1 += TWO_PI * pitch * c.dt;
            m_whale.phase2 += TWO_PI * (pitch * 2.003f) * c.dt;
            m_whale.phase3 += TWO_PI * (pitch * 3.01f) * c.dt;
            wrapPhase(m_whale.phase1);
            wrapPhase(m_whale.phase2);
            wrapPhase(m_whale.phase3);

            const float mod = std::sin(m_whale.phase2) * (0.45f + 0.35f * std::sin(u * PI));
            const float whaleSig = (std::sin(m_whale.phase1 + mod) * 0.65f
                                    + std::sin(m_whale.phase2) * 0.25f
                                    + std::sin(m_whale.phase3) * 0.10f) * env * 0.14f;

            uwDryL  += whaleSig * (1.0f - m_whale.pan) * 0.5f;
            uwDryR  += whaleSig * m_whale.pan * 0.5f;
            fxSendL += whaleSig * (1.0f - m_whale.pan) * 1.15f;
            fxSendR += whaleSig * m_whale.pan * 1.15f;
        }
    }

    // Биолюминесцентный гармонический пэд (возвращает прежний подводный фон при отключённой музыке)
    float padL = 0.0f, padR = 0.0f;
    if (legacyPadGain > 0.0001f) {
        for (int i = 0; i < 4; ++i) {
            m_padPhases[i] += TWO_PI * chord[i] * c.dt;
            wrapPhase(m_padPhases[i]);
            const float lfo = 0.55f + 0.45f * std::sin(static_cast<float>(m_dspTime * (0.17 + i * 0.07) + i * 1.5));
            const float voice = std::sin(m_padPhases[i]) * lfo * 0.016f * legacyPadGain;
            if (i % 2 == 0) {
                padL += voice * 0.8f;
                padR += voice * 0.4f;
            } else {
                padL += voice * 0.4f;
                padR += voice * 0.8f;
            }
        }
        fxSendL += padL;
        fxSendR += padR;
    }

    // Подводная стерео-реверберация каньона (Ping-Pong Delay с sample-rate-инвариантным ФНЧ)
    const float delayedL = m_delayBufL[m_delayIdxL];
    const float delayedR = m_delayBufR[m_delayIdxR];

    m_delayLpL += c.delayLpAlpha * (delayedL - m_delayLpL);
    m_delayLpR += c.delayLpAlpha * (delayedR - m_delayLpR);

    m_delayBufL[m_delayIdxL] = fxSendL + m_delayLpR * 0.56f;
    m_delayBufR[m_delayIdxR] = fxSendR + m_delayLpL * 0.56f;

    if (++m_delayIdxL >= m_delayBufL.size()) m_delayIdxL = 0;
    if (++m_delayIdxR >= m_delayBufR.size()) m_delayIdxR = 0;

    outL = uwDryL + padL + m_delayLpL * 0.65f;
    outR = uwDryR + padR + m_delayLpR * 0.65f;
}

void UnderwaterSynthDevice::renderAirSample(const StepCoeffs& c, float whiteL, float whiteR,
                                            float airMix, float& outL, float& outR) {
    m_surfWavePhase += c.dt * (0.45f + 0.55f * m_smoothTimeScale);

    const float swellL = 0.5f + 0.5f * std::sin(static_cast<float>(m_surfWavePhase * 0.85));
    const float swellR = 0.5f + 0.5f * std::sin(static_cast<float>(m_surfWavePhase * 0.71 + 1.65));
    const float surfEnvL = 0.38f + 0.62f * (swellL * swellL);
    const float surfEnvR = 0.38f + 0.62f * (swellR * swellR);

    // 1. Тело океанских волн (тёплый средне-низкий прибой)
    const float surfBodyCutL = TWO_PI * (240.0f + surfEnvL * 320.0f) * c.invSampleRate;
    const float surfBodyCutR = TWO_PI * (240.0f + surfEnvR * 320.0f) * c.invSampleRate;
    float sbLowL = 0.0f, sbBandL = 0.0f;
    float sbLowR = 0.0f, sbBandR = 0.0f;
    m_surfBodyFilterL.process(whiteL, surfBodyCutL, 0.85f, sbLowL, sbBandL);
    m_surfBodyFilterR.process(whiteR, surfBodyCutR, 0.85f, sbLowR, sbBandR);

    // 2. Чистое шипение пенных гребней и наката волн
    const float surfFoamCutL = TWO_PI * (1250.0f + surfEnvL * 1450.0f) * c.invSampleRate;
    const float surfFoamCutR = TWO_PI * (1250.0f + surfEnvR * 1450.0f) * c.invSampleRate;
    float sfLowL = 0.0f, sfBandL = 0.0f, sfHighL = 0.0f;
    float sfLowR = 0.0f, sfBandR = 0.0f, sfHighR = 0.0f;
    m_surfFoamFilterL.process(whiteL, surfFoamCutL, 0.72f, sfLowL, sfBandL, &sfHighL);
    m_surfFoamFilterR.process(whiteR, surfFoamCutR, 0.72f, sfLowR, sfBandR, &sfHighR);

    // 3. Свежий морской бриз / свист воздуха в полёте
    const float windGust = 0.60f + 0.40f * std::sin(static_cast<float>(m_dspTime * 0.37));
    const float windCut = TWO_PI * (620.0f + m_smoothSpeed * 1150.0f + windGust * 380.0f) * c.invSampleRate;
    float wdLowL = 0.0f, wdBandL = 0.0f, wdHighL = 0.0f;
    float wdLowR = 0.0f, wdBandR = 0.0f, wdHighR = 0.0f;
    m_windFilterL.process(whiteL, windCut, 0.58f, wdLowL, wdBandL, &wdHighL);
    m_windFilterR.process(whiteR, windCut * 1.07f, 0.58f, wdLowR, wdBandR, &wdHighR);

    const float windGain = 0.055f + m_smoothSpeed * 0.095f;
    float airBusL = (sbLowL * 0.24f + sbBandL * 0.16f) * surfEnvL
                    + (sfBandL * 0.14f + sfHighL * 0.045f) * (0.45f + 0.55f * surfEnvL)
                    + (wdBandL * 0.80f + wdHighL * 0.18f) * windGain;
    float airBusR = (sbLowR * 0.24f + sbBandR * 0.16f) * surfEnvR
                    + (sfBandR * 0.14f + sfHighR * 0.045f) * (0.45f + 0.55f * surfEnvR)
                    + (wdBandR * 0.80f + wdHighR * 0.18f) * windGain;

    // 4. Крики чаек (2 голоса, активны над водой)
    if (airMix > 0.15f) {
        m_nextGullTimer -= c.dt;
        if (m_nextGullTimer <= 0.0f) {
            startSeagullCall();
            m_nextGullTimer = 1.9f + nextRandom01() * 3.4f;
        }
    }

    for (auto& g : m_seagulls) {
        if (!g.active) continue;

        if (g.pauseTimer > 0.0f) {
            g.pauseTimer -= c.dt;
            continue;
        }

        g.age += c.dt;
        const float u = g.age / g.duration;
        if (u >= 1.0f) {
            --g.syllablesLeft;
            if (g.syllablesLeft > 0) {
                g.age = 0.0f;
                g.pauseTimer = 0.09f + nextRandom01() * 0.10f;
                g.duration = 0.22f + nextRandom01() * 0.16f;
                g.startFreq *= (0.94f + nextRandom01() * 0.06f);
                g.endFreq   *= (0.94f + nextRandom01() * 0.06f);
            } else {
                g.active = false;
            }
            continue;
        }

        float freq;
        if (u < 0.18f) {
            const float r = u / 0.18f;
            freq = g.startFreq * (0.90f + 0.22f * std::sin(r * PI * 0.5f));
        } else {
            const float d = (u - 0.18f) / 0.82f;
            freq = g.startFreq * 1.12f + (g.endFreq - g.startFreq * 1.12f) * std::pow(d, 0.82f);
        }

        g.raspPhase += TWO_PI * 58.0f * c.dt;
        wrapPhase(g.raspPhase);
        const float rasp = std::sin(g.raspPhase);
        const float pitchFactor = 0.93f + 0.07f * m_smoothTimeScale;
        const float instFreq = freq * pitchFactor * (1.0f + 0.022f * rasp);

        g.phase += TWO_PI * instFreq * c.dt;
        wrapPhase(g.phase);

        const float rawBird = std::sin(g.phase) * 0.52f
                              + std::sin(g.phase * 2.0f) * 0.34f
                              + std::sin(g.phase * 3.0f) * 0.18f
                              + std::sin(g.phase * 4.0f) * 0.08f;

        float gullLow = 0.0f, gullBand = 0.0f;
        const float formCut = TWO_PI * std::clamp(instFreq * 1.18f, 1400.0f, 3300.0f) * c.invSampleRate;
        g.formant.process(rawBird * (1.0f + 0.16f * rasp), formCut, 0.52f, gullLow, gullBand);

        const float attack = std::min(1.0f, u * 14.0f);
        const float release = std::pow(std::max(0.0f, 1.0f - u), 1.35f);
        const float gullSig = (gullBand * 0.82f + rawBird * 0.18f) * attack * release * g.gain;

        airBusL += gullSig * (1.0f - g.pan);
        airBusR += gullSig * g.pan;
    }

    outL = airBusL;
    outR = airBusR;
}

void UnderwaterSynthDevice::renderSplashesSample(const StepCoeffs& c, float whiteL, float whiteR,
                                                 float& outL, float& outR) {
    float splashBusL = 0.0f;
    float splashBusR = 0.0f;

    const float splashStepDt = c.dt * (0.68f + 0.32f * m_smoothTimeScale);
    for (auto& sp : m_splashes) {
        if (!sp.active) continue;
        sp.age += splashStepDt;
        const float u = sp.age / sp.duration;
        if (u >= 1.0f) {
            sp.active = false;
            continue;
        }

        const float attack = std::min(1.0f, sp.age * 95.0f);
        if (sp.exitingWater) {
            // Выныривание: яркий срыв водной плёнки + каскад шипящих брызг
            const float sprayEnv = attack * std::exp(-u * 4.4f);
            const float cutHz = 2600.0f * (1.0f - 0.62f * u) + 550.0f;
            const float cutNorm = TWO_PI * cutHz * c.invSampleRate;
            float lL = 0.0f, bL = 0.0f, hL = 0.0f;
            float lR = 0.0f, bR = 0.0f, hR = 0.0f;
            sp.filterL.process(whiteL, cutNorm, 0.62f, lL, bL, &hL);
            sp.filterR.process(whiteR, cutNorm * 1.06f, 0.62f, lR, bR, &hR);

            const float popEnv = attack * std::exp(-sp.age * 24.0f);
            const float popFreq = 115.0f + std::min(sp.age * 1600.0f, 175.0f);
            sp.thumpPhase += TWO_PI * popFreq * c.dt;
            wrapPhase(sp.thumpPhase);
            const float popSig = std::sin(sp.thumpPhase) * popEnv * 0.24f;

            const float gain = sp.intensity * 0.52f;
            splashBusL += ((bL * 0.65f + hL * 0.38f + lL * 0.15f) * sprayEnv + popSig) * gain;
            splashBusR += ((bR * 0.65f + hR * 0.38f + lR * 0.15f) * sprayEnv + popSig) * gain;
        } else {
            // Приводнение: тяжёлый басовый удар о воду + плотный пенный шлейф
            const float foamEnv = attack * std::exp(-u * 3.8f);
            const float cutHz = 1150.0f * std::exp(-u * 2.2f) + 190.0f;
            const float cutNorm = TWO_PI * cutHz * c.invSampleRate;
            float lL = 0.0f, bL = 0.0f;
            float lR = 0.0f, bR = 0.0f;
            sp.filterL.process(whiteL, cutNorm, 0.58f, lL, bL);
            sp.filterR.process(whiteR, cutNorm * 0.94f, 0.58f, lR, bR);

            const float thumpEnv = attack * std::exp(-sp.age * 11.5f);
            const float thumpFreq = 48.0f + 125.0f * std::exp(-sp.age * 16.0f);
            sp.thumpPhase += TWO_PI * thumpFreq * c.dt;
            wrapPhase(sp.thumpPhase);
            const float thumpSig = std::sin(sp.thumpPhase) * thumpEnv * 0.55f;

            const float gain = sp.intensity * 0.58f;
            splashBusL += ((lL * 0.55f + bL * 0.48f) * foamEnv + thumpSig) * gain;
            splashBusR += ((lR * 0.55f + bR * 0.48f) * foamEnv + thumpSig) * gain;
        }
    }

    outL = splashBusL;
    outR = splashBusR;
}

qint64 UnderwaterSynthDevice::writeData(const char* /*data*/, qint64 /*len*/) {
    return 0;
}

qint64 UnderwaterSynthDevice::bytesAvailable() const {
    return 65536 + QIODevice::bytesAvailable();
}

qint64 UnderwaterSynthDevice::readData(char* data, qint64 maxlen) {
    if (!data || maxlen <= 0) return 0;

    const int channels = m_format.channelCount();
    const int bytesPerSample = m_format.bytesPerSample();
    if (channels <= 0 || bytesPerSample <= 0) return 0;

    const int frameBytes = channels * bytesPerSample;
    const int framesToRender = static_cast<int>(maxlen / frameBytes);
    if (framesToRender <= 0) return 0;

    const QAudioFormat::SampleFormat sampleFmt = m_format.sampleFormat();
    const qint64 totalBytes = static_cast<qint64>(framesToRender) * frameBytes;

    // Заполняем весь буфер тишиной заранее — исключает шум в каналах 2..N (surround / внешние ЦАП)
    // и гарантирует чистоту при раннем выходе в паузе.
    fillSilence(data, framesToRender, frameBytes, sampleFmt);

    const bool isPaused     = m_paused.load(std::memory_order_relaxed);
    const bool isMusicMuted = m_musicMuted.load(std::memory_order_relaxed);

    // Если пауза активна и затухание уже завершено — полностью замораживаем DSP
    if (isPaused && m_pauseRamp <= 0.0f) {
        m_manualWhaleReq.store(false, std::memory_order_relaxed);
        m_splashReqType.store(0, std::memory_order_relaxed);
        return totalBytes;
    }

    const float targetDepth       = m_depthFactor.load(std::memory_order_relaxed);
    const float targetSpeed       = m_swimSpeed.load(std::memory_order_relaxed);
    const int   biomeIdx          = m_biomeIndex.load(std::memory_order_relaxed);
    const float targetAir         = m_aboveWater.load(std::memory_order_relaxed);
    const float targetTimeScale   = m_timeScale.load(std::memory_order_relaxed);
    const float targetDiverActive = m_diverActive.load(std::memory_order_relaxed);
    const bool  diverExhalingNow  = (m_diverExhaling.load(std::memory_order_relaxed) != 0);
    const float diverBreathPh     = m_diverBreathPhase.load(std::memory_order_relaxed);
    const float targetMasterVol   = m_masterVolume.load(std::memory_order_relaxed);

    // При самом первом выходе из паузы синхронизируем стартовое положение вода/воздух для музыки
    if (!m_hasFadedInOnce && m_pauseRamp <= 0.0f && !isPaused) {
        m_musicUwRamp = (targetAir > 0.5f) ? 0.0f : 1.0f;
    }

    if (isPaused) {
        m_manualWhaleReq.store(false, std::memory_order_relaxed);
        m_splashReqType.store(0, std::memory_order_relaxed);
    } else {
        if (m_manualWhaleReq.exchange(false, std::memory_order_relaxed)) {
            startWhaleCall();
        }

        const int splashReq = m_splashReqType.exchange(0, std::memory_order_acquire);
        if (splashReq != 0) {
            const float splashInt = m_splashReqIntensity.load(std::memory_order_relaxed);
            startSplash(splashReq == 1, splashInt);
        }
    }

    StepCoeffs c;
    c.invSampleRate  = 1.0f / static_cast<float>(m_sampleRate);
    c.dt             = c.invSampleRate;
    c.depthAlpha     = smoothAlpha(c.dt, 0.042f);
    c.speedAlpha     = smoothAlpha(c.dt, 0.026f);
    c.volAlpha       = smoothAlpha(c.dt, 0.050f);
    c.airAlpha       = smoothAlpha(c.dt, 0.035f);
    c.timeScaleAlpha = smoothAlpha(c.dt, 0.080f);
    c.scubaAlpha     = smoothAlpha(c.dt, 0.055f);
    c.brownAlpha     = smoothAlpha(c.dt, 0.000823f);
    c.brownNoiseGain = std::sqrt(static_cast<float>(m_sampleRate) / 48000.0f);
    c.delayLpAlpha   = smoothAlpha(c.dt, 0.000163f);

    // Аккорды биолюминесцентного пэда для трёх биомов (Гц) — звучат в режиме отключённой музыки
    static const float biomeChords[3][4] = {
        {110.0f, 164.81f, 220.0f, 246.94f}, // Изумрудный риф (A2 Asus2)
        {98.0f,  146.83f, 220.0f, 293.66f}, // Фиолетовый грот (G2 / Dsus4)
        {73.42f, 110.0f,  146.83f, 164.81f} // Глубоководная бездна (D2 тёмный квинтаккорд)
    };
    const float* chord = biomeChords[std::clamp(biomeIdx, 0, 2)];

    const bool targetAboveWater = (targetAir > 0.5f);
    char* outPtr = data;

    for (int f = 0; f < framesToRender; ++f) {
        // Плавная огибающая запуска/паузы и заморозка DSP в момент выхода в ноль
        if (isPaused) {
            m_pauseRamp = std::max(0.0f, m_pauseRamp - c.dt / kPauseFadeOutSec);
            if (m_pauseRamp <= 0.0f) {
                break; // Хвост буфера уже заполнен тишиной
            }
        } else if (m_pauseRamp < 1.0f) {
            const float fadeInSec = m_hasFadedInOnce ? kResumeFadeInSec : kStartFadeInSec;
            m_pauseRamp = std::min(1.0f, m_pauseRamp + c.dt / fadeInSec);
            if (m_pauseRamp >= 1.0f) {
                m_hasFadedInOnce = true;
            }
        }

        // Плавная огибающая включения/отключения фоновой музыки (кнопка M)
        if (isMusicMuted) {
            m_musicMuteRamp = std::max(0.0f, m_musicMuteRamp - c.dt / kMusicMuteFadeSec);
        } else if (m_musicMuteRamp < 1.0f) {
            m_musicMuteRamp = std::min(1.0f, m_musicMuteRamp + c.dt / kMusicMuteFadeSec);
        }

        // Плавное исчезновение музыки над водой и возврат при погружении
        if (targetAboveWater) {
            m_musicUwRamp = std::max(0.0f, m_musicUwRamp - c.dt / kMusicSurfaceFadeOut);
        } else if (m_musicUwRamp < 1.0f) {
            m_musicUwRamp = std::min(1.0f, m_musicUwRamp + c.dt / kMusicSubmergeFadeIn);
        }

        // Плавный вход после горячей смены звукового устройства
        if (m_switchFadeRamp < 1.0f) {
            m_switchFadeRamp = std::min(1.0f, m_switchFadeRamp + c.dt / kDeviceSwitchFadeInSec);
        }

        m_dspTime += c.dt;

        m_smoothDepth     += (targetDepth     - m_smoothDepth)     * c.depthAlpha;
        m_smoothSpeed     += (targetSpeed     - m_smoothSpeed)     * c.speedAlpha;
        m_smoothVol       += (targetMasterVol - m_smoothVol)       * c.volAlpha;
        m_smoothAir       += (targetAir       - m_smoothAir)       * c.airAlpha;
        m_smoothTimeScale += (targetTimeScale - m_smoothTimeScale) * c.timeScaleAlpha;

        const float airMix = std::clamp(m_smoothAir, 0.0f, 1.0f);
        const float uwMix  = 1.0f - airMix;

        // В момент выхода в воздух гарантируем скорый крик чайки (даже при коротком прыжке)
        const bool nowAbove = (airMix > 0.45f);
        if (nowAbove && !m_wasAboveWater) {
            m_nextGullTimer = std::min(m_nextGullTimer, 0.16f + nextRandom01() * 0.34f);
        }
        m_wasAboveWater = nowAbove;

        const float whiteL = nextRandom01() * 2.0f - 1.0f;
        const float whiteR = nextRandom01() * 2.0f - 1.0f;

        float underwaterBusL = 0.0f, underwaterBusR = 0.0f;
        float airBusL = 0.0f, airBusR = 0.0f;
        float splashBusL = 0.0f, splashBusR = 0.0f;
        float musicL = 0.0f, musicR = 0.0f;

        const float musicMuteCurve = smoothFadeCurve(m_musicMuteRamp);
        const float legacyPadGain  = 1.0f - musicMuteCurve;

        renderUnderwaterSample(c, whiteL, whiteR, uwMix, chord, legacyPadGain,
                               targetDiverActive, diverExhalingNow, diverBreathPh,
                               underwaterBusL, underwaterBusR);
        renderAirSample(c, whiteL, whiteR, airMix, airBusL, airBusR);
        renderSplashesSample(c, whiteL, whiteR, splashBusL, splashBusR);

        // Музыка всегда незаметно продолжает идти, даже когда мы над водой или она заглушена
        m_ambientMusic.processFrame(c.dt, biomeIdx, m_smoothDepth, musicL, musicR);

        const float musicGain = kMusicBusLevel
                                * musicMuteCurve
                                * smoothFadeCurve(m_musicUwRamp);

        const float finalGain = m_smoothVol
                                * smoothFadeCurve(m_pauseRamp)
                                * smoothFadeCurve(m_switchFadeRamp);

        const float mixL = std::tanh((underwaterBusL * uwMix + musicL * musicGain
                                      + airBusL * airMix + splashBusL) * finalGain);
        const float mixR = std::tanh((underwaterBusR * uwMix + musicR * musicGain
                                      + airBusR * airMix + splashBusR) * finalGain);

        writeFrame(outPtr, mixL, mixR, channels, sampleFmt);
        outPtr += frameBytes;
    }

    return totalBytes;
}

// ============================================================================
// UnderwaterAudioEngine
// ============================================================================

UnderwaterAudioEngine::UnderwaterAudioEngine(QObject* parent, bool startPaused)
    : QObject(parent), m_paused(startPaused) {
    // Создаём синтезатор сразу, чтобы сохранять параметры даже при отсутствии вывода на старте
    m_synthDevice = new UnderwaterSynthDevice(makeDefaultFormat(), this);
    m_synthDevice->setPaused(m_paused);
    m_synthDevice->setMusicMuted(m_musicMuted);
    m_synthDevice->setMasterVolume(m_volume);

    m_deviceSyncTimer.setSingleShot(true);
    connect(&m_deviceSyncTimer, &QTimer::timeout, this, [this]() {
        syncAudioOutput(false);
    });

    m_retryTimer.setSingleShot(true);
    connect(&m_retryTimer, &QTimer::timeout, this, [this]() {
        syncAudioOutput(true);
    });

    // Горячее переключение при подключении/отключении наушников, ЦАП или смене устройства в ОС
    connect(&m_mediaDevices, &QMediaDevices::audioOutputsChanged, this, [this]() {
        scheduleDeviceSync(kDeviceDebounceMs);
    });

    syncAudioOutput(true);
}

UnderwaterAudioEngine::~UnderwaterAudioEngine() {
    m_deviceSyncTimer.stop();
    m_retryTimer.stop();
    m_mediaDevices.disconnect(this);
    teardownSink();
}

QString UnderwaterAudioEngine::activeDeviceName() const {
    return m_activeDevice.isNull() ? QString() : m_activeDevice.description();
}

bool UnderwaterAudioEngine::isSupportedSampleFormat(QAudioFormat::SampleFormat fmt) {
    return fmt == QAudioFormat::Float ||
           fmt == QAudioFormat::Int32 ||
           fmt == QAudioFormat::Int16 ||
           fmt == QAudioFormat::UInt8;
}

QAudioFormat UnderwaterAudioEngine::chooseBestFormat(const QAudioDevice& device) {
    if (device.isNull()) return {};

    const QAudioFormat pref = device.preferredFormat();

    // Подбираем частоту: сначала нативную частоту устройства (меньше ресэмплинга ОС и проблем на CoreAudio/BT),
    // затем стандартные 48 кГц и 44.1 кГц.
    std::vector<int> rates;
    auto pushUniqueRate = [&](int r) {
        if (r >= 8000 && r <= 384000 &&
            std::find(rates.begin(), rates.end(), r) == rates.end()) {
            rates.push_back(r);
        }
    };
    pushUniqueRate(pref.sampleRate());
    pushUniqueRate(48000);
    pushUniqueRate(44100);

    std::vector<int> channelCounts;
    auto pushUniqueCh = [&](int ch) {
        if (ch >= 1 && ch <= 16 &&
            std::find(channelCounts.begin(), channelCounts.end(), ch) == channelCounts.end()) {
            channelCounts.push_back(ch);
        }
    };
    pushUniqueCh(2);
    pushUniqueCh(pref.channelCount());
    pushUniqueCh(1);

    constexpr std::array<QAudioFormat::SampleFormat, 4> sampleFormats = {
        QAudioFormat::Float,
        QAudioFormat::Int32,
        QAudioFormat::Int16,
        QAudioFormat::UInt8
    };

    for (int ch : channelCounts) {
        for (int rate : rates) {
            for (QAudioFormat::SampleFormat sf : sampleFormats) {
                QAudioFormat cand;
                cand.setSampleRate(rate);
                cand.setChannelCount(ch);
                cand.setSampleFormat(sf);
                if (device.isFormatSupported(cand)) {
                    return cand;
                }
            }
        }
    }

    if (pref.isValid() && isSupportedSampleFormat(pref.sampleFormat())) {
        return pref;
    }
    return {};
}

void UnderwaterAudioEngine::scheduleDeviceSync(int delayMs) {
    m_deviceSyncTimer.start(std::max(0, delayMs));
}

bool UnderwaterAudioEngine::isSinkHealthy() const {
    if (!m_audioSink) return false;
    const QAudio::State st = m_audioSink->state();
    const QAudio::Error err = m_audioSink->error();
    if (st == QAudio::StoppedState) return false;
    if (err != QAudio::NoError && err != QAudio::UnderrunError) return false;
    return true;
}

void UnderwaterAudioEngine::teardownSink() {
    if (m_audioSink) {
        m_audioSink->disconnect(this);
        m_audioSink->stop();
        delete m_audioSink;
        m_audioSink = nullptr;
    }
    if (m_synthDevice && m_synthDevice->isOpen()) {
        m_synthDevice->close();
    }
}

void UnderwaterAudioEngine::syncAudioOutput(bool forceRebuild) {
    const QAudioDevice newDefault = QMediaDevices::defaultAudioOutput();

    // Все устройства вывода отключены (например, вынули единственные наушники)
    if (newDefault.isNull()) {
        m_retryTimer.stop();
        m_retryCount = 0;
        const bool wasActive = !m_activeDeviceId.isEmpty() || (m_audioSink != nullptr);
        teardownSink();
        m_activeDevice = QAudioDevice{};
        m_activeDeviceId.clear();
        m_activeFormat = QAudioFormat{};
        if (wasActive) {
            emit audioOutputChanged(QString());
        }
        return;
    }

    const QAudioFormat desiredFormat = chooseBestFormat(newDefault);
    const bool sameDevice = (!m_activeDeviceId.isEmpty() && newDefault.id() == m_activeDeviceId);
    const bool sameFormat = (desiredFormat.isValid() && desiredFormat == m_activeFormat);

    // Если системное устройство по умолчанию, его формат и текущий sink не менялись — не прерываем звук
    if (!forceRebuild && sameDevice && sameFormat && isSinkHealthy()) {
        return;
    }

    if (!openSinkForDevice(newDefault)) {
        if (m_retryCount < kMaxOpenRetries) {
            const int delayMs = kRetryDelaysMs[static_cast<size_t>(m_retryCount)];
            ++m_retryCount;
            m_retryTimer.start(delayMs);
        }
    }
}

bool UnderwaterAudioEngine::openSinkForDevice(const QAudioDevice& device) {
    const QAudioFormat fmt = chooseBestFormat(device);
    if (!fmt.isValid()) {
        teardownSink();
        return false;
    }

    const bool switchingFromActive = !m_activeDeviceId.isEmpty();

    teardownSink();
    m_synthDevice->reconfigure(fmt, switchingFromActive);
    if (!m_synthDevice->open(QIODevice::ReadOnly)) {
        return false;
    }

    m_audioSink = new QAudioSink(device, fmt, this);
    const qint64 bufBytes = fmt.bytesForDuration(kAudioBufferUs);
    if (bufBytes > 0) {
        m_audioSink->setBufferSize(static_cast<qsizetype>(bufBytes));
    }

    connect(m_audioSink, &QAudioSink::stateChanged,
            this, &UnderwaterAudioEngine::onSinkStateChanged);

    m_audioSink->start(m_synthDevice);

    const QAudio::Error err = m_audioSink->error();
    if (err != QAudio::NoError && err != QAudio::UnderrunError) {
        teardownSink();
        return false;
    }

    const bool deviceChanged = (m_activeDeviceId != device.id());
    m_activeDevice = device;
    m_activeDeviceId = device.id();
    m_activeFormat = fmt;
    m_retryCount = 0;
    m_retryTimer.stop();

    if (deviceChanged) {
        emit audioOutputChanged(m_activeDevice.description());
    }
    return true;
}

void UnderwaterAudioEngine::onSinkStateChanged(QAudio::State state) {
    if (!m_audioSink) return;
    const QAudio::Error err = m_audioSink->error();

    // Восстановление при обрыве потока (выдернули USB/Bluetooth гарнитуру, выход из сна, смена режима драйвера)
    if (state == QAudio::StoppedState ||
        (err != QAudio::NoError && err != QAudio::UnderrunError)) {
        scheduleDeviceSync(150);
    }
}

void UnderwaterAudioEngine::updateState(float camY, float swimSpeed, int biomeIndex,
                                        bool aboveWater, float timeScale) {
    if (!m_synthDevice) return;
    // Нормализуем глубину: 0.0 у поверхности (+28), 1.0 в глубоких каньонах (-24)
    const float depthFactor = std::clamp((28.0f - camY) / 52.0f, 0.0f, 1.0f);
    const float normSpeed   = std::clamp(swimSpeed / 16.0f, 0.0f, 1.0f);
    m_synthDevice->setParameters(depthFactor, normSpeed, biomeIndex, aboveWater, timeScale);
}

void UnderwaterAudioEngine::setWorldSeed(uint32_t seed) {
    if (m_synthDevice) m_synthDevice->setWorldSeed(seed);
}

void UnderwaterAudioEngine::setDiverBreathing(bool active, bool exhaling, float breathPhase) {
    if (m_synthDevice) m_synthDevice->setDiverBreathing(active, exhaling, breathPhase);
}

void UnderwaterAudioEngine::setPaused(bool paused) {
    if (m_paused == paused) return;
    m_paused = paused;
    if (m_synthDevice) m_synthDevice->setPaused(m_paused);
}

void UnderwaterAudioEngine::toggleMusicMute() {
    m_musicMuted = !m_musicMuted;
    if (m_synthDevice) m_synthDevice->setMusicMuted(m_musicMuted);
}

void UnderwaterAudioEngine::adjustVolume(float delta) {
    m_volume = std::clamp(m_volume + delta, 0.0f, 1.0f);
    if (m_synthDevice) m_synthDevice->setMasterVolume(m_volume);
}

void UnderwaterAudioEngine::triggerWhaleCall() {
    if (m_synthDevice) m_synthDevice->triggerWhaleCall();
}

void UnderwaterAudioEngine::triggerSplash(bool exitingWater, float intensity) {
    if (m_synthDevice) m_synthDevice->triggerSplash(exitingWater, intensity);
}
