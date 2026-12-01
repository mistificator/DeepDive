#include "AmbientMusicSynth.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float PI     = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

inline float clamp01(float x) {
    return std::clamp(x, 0.0f, 1.0f);
}

inline float smoothAlpha(float dt, float tauSec) {
    return 1.0f - std::exp(-dt / std::max(1e-5f, tauSec));
}

inline void wrapPhase(float& ph) {
    if (ph >= TWO_PI) {
        ph = std::fmod(ph, TWO_PI);
    } else if (ph < 0.0f) {
        ph = std::fmod(ph, TWO_PI) + TWO_PI;
    }
}

// Детерминированный хэш SplitMix32 — гарантирует разные темы даже для близких сидов (seed += 17)
inline uint32_t splitMix32(uint32_t& state) {
    state += 0x9E3779B9u;
    uint32_t z = state;
    z = (z ^ (z >> 16u)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13u)) * 0xC2B2AE35u;
    return z ^ (z >> 16u);
}

inline float randFloat01(uint32_t& state) {
    return static_cast<float>(splitMix32(state) & 0x00FFFFFFu) / 16777215.0f;
}

inline int randRangeInt(uint32_t& state, int lo, int hi) {
    const uint32_t span = static_cast<uint32_t>(std::max(1, hi - lo + 1));
    return lo + static_cast<int>(splitMix32(state) % span);
}

// Мягкая треугольная волна из фазы [0..2pi]
inline float softTriangle(float phase) {
    const float u = phase * (1.0f / TWO_PI);
    const float tri = 4.0f * std::abs(u - 0.5f) - 1.0f;
    return tri * 0.85f + std::sin(phase) * 0.15f;
}

// Профили драматургии 10 разделов (по 60 с каждый = 10 минут полного цикла).
// Раздел 0 начинается тихо с баса, раздел 5 — кульминация, раздел 9 возвращается к тонике.
struct SectionProfile {
    float bassLevel;
    float padLevel;
    float melodyDensity;  // 0..1
    float shimmerDensity; // 0..1
    float filterOpen;     // 0..1
    bool  useAltMotif;
};

constexpr std::array<SectionProfile, 10> kSectionProfiles = {{
    // 0: 0..1 мин — Abyssal Awakening (глубокий бас, плавный выход пэда, первые редкие ноты)
    {0.92f, 0.55f, 0.30f, 0.08f, 0.28f, false},
    // 1: 1..2 мин — Drifting Currents (раскрытие основной темы)
    {0.95f, 0.82f, 0.62f, 0.25f, 0.48f, false},
    // 2: 2..3 мин — Luminous Horizon (светлое развитие, первые переливы шиммера)
    {0.88f, 0.94f, 0.78f, 0.55f, 0.70f, false},
    // 3: 3..4 мин — Sunken Vault (уход в тёмную гармоническую область, контрастный мотив)
    {1.05f, 0.86f, 0.52f, 0.22f, 0.38f, true},
    // 4: 4..5 мин — Tidal Swell (нарастание перед кульминацией)
    {1.02f, 0.98f, 0.82f, 0.62f, 0.72f, true},
    // 5: 5..6 мин — Deepest Heart (кульминация 10-минутной дуги)
    {1.08f, 1.05f, 0.94f, 0.85f, 0.92f, false},
    // 6: 6..7 мин — Weightless Suspension (невесомость, разреженный бас, эфирный верх)
    {0.68f, 0.92f, 0.58f, 0.72f, 0.64f, true},
    // 7: 7..8 мин — Return of the Current (возвращение глубокого баса и главной темы)
    {1.00f, 0.88f, 0.72f, 0.36f, 0.56f, false},
    // 8: 8..9 мин — Twilight Descent (постепенное угасание и умиротворение)
    {0.94f, 0.72f, 0.42f, 0.16f, 0.36f, false},
    // 9: 9..10 мин — Stillness & Return (мягкое смыкание в исходный бас-дрон раздела 0)
    {0.90f, 0.52f, 0.18f, 0.05f, 0.26f, false}
}};

} // namespace

// ============================================================================
// SVFilter
// ============================================================================

void AmbientMusicSynth::SVFilter::process(float in, float cutoffNorm, float q,
                                          float& outLow, float& outBand) {
    cutoffNorm = std::clamp(cutoffNorm, 0.0005f, 0.44f);
    q = std::clamp(q, 0.45f, 2.0f);

    if (!std::isfinite(low) || !std::isfinite(band)) {
        low = 0.0f;
        band = 0.0f;
    }

    low += cutoffNorm * band;
    const float high = in - low - q * band;
    band += cutoffNorm * high;

    if (std::abs(low) < 1e-20f)  low = 0.0f;
    if (std::abs(band) < 1e-20f) band = 0.0f;

    outLow = low;
    outBand = band;
}

// ============================================================================
// FdnReverb (4-канальный Hadamard FDN для объёмного подводного хвоста)
// ============================================================================

void AmbientMusicSynth::FdnReverb::prepare(int sr) {
    sampleRate = std::clamp(sr, 8000, 384000);
    // Взаимно простые пропорции задержек (~61, 83, 113, 149 мс) исключают резонансный звон
    constexpr std::array<float, kLines> kDelaySec = {0.0613f, 0.0829f, 0.1127f, 0.1489f};
    for (int i = 0; i < kLines; ++i) {
        const size_t len = std::max<size_t>(32, static_cast<size_t>(sampleRate * kDelaySec[i]));
        buffers[i].assign(len, 0.0f);
        writeIdx[i] = 0;
        lpState[i] = 0.0f;
    }
    modPhase = 0.0f;
}

void AmbientMusicSynth::FdnReverb::clear() {
    for (int i = 0; i < kLines; ++i) {
        std::fill(buffers[i].begin(), buffers[i].end(), 0.0f);
        writeIdx[i] = 0;
        lpState[i] = 0.0f;
    }
    modPhase = 0.0f;
}

void AmbientMusicSynth::FdnReverb::process(float inL, float inR, float feedback, float lpAlpha,
                                           float& outL, float& outR) {
    if (buffers[0].empty()) {
        outL = 0.0f;
        outR = 0.0f;
        return;
    }

    modPhase += TWO_PI * 0.23f / static_cast<float>(sampleRate);
    wrapPhase(modPhase);
    const float modS = std::sin(modPhase);

    std::array<float, kLines> d{};
    for (int i = 0; i < kLines; ++i) {
        const size_t len = buffers[i].size();
        // Лёгкая хорус-модуляция чтения на 0 и 2 линиях убирает статичность хвоста
        float readOffset = 0.0f;
        if (i == 0) readOffset = 10.0f + 7.0f * modS;
        else if (i == 2) readOffset = 10.0f - 7.0f * modS;

        if (readOffset > 0.0f && len > 24) {
            const int whole = static_cast<int>(readOffset);
            const float frac = readOffset - static_cast<float>(whole);
            const size_t idxA = (writeIdx[i] + len - static_cast<size_t>(whole)) % len;
            const size_t idxB = (idxA + len - 1) % len;
            d[i] = buffers[i][idxA] * (1.0f - frac) + buffers[i][idxB] * frac;
        } else {
            d[i] = buffers[i][writeIdx[i]];
        }

        // Тёплое затухание ВЧ в обратной связи
        lpState[i] += lpAlpha * (d[i] - lpState[i]);
        if (std::abs(lpState[i]) < 1e-20f) lpState[i] = 0.0f;
    }

    // Ортогональная матрица Адамара 4x4 (энергосберегающее диффузное смешивание)
    const float x0 = lpState[0];
    const float x1 = lpState[1];
    const float x2 = lpState[2];
    const float x3 = lpState[3];

    const float h0 = 0.5f * (x0 + x1 + x2 + x3) * feedback;
    const float h1 = 0.5f * (x0 - x1 + x2 - x3) * feedback;
    const float h2 = 0.5f * (x0 + x1 - x2 - x3) * feedback;
    const float h3 = 0.5f * (x0 - x1 - x2 + x3) * feedback;

    buffers[0][writeIdx[0]] = h0 + inL * 0.55f;
    buffers[1][writeIdx[1]] = h1 + inR * 0.55f;
    buffers[2][writeIdx[2]] = h2 - inL * 0.45f;
    buffers[3][writeIdx[3]] = h3 - inR * 0.45f;

    for (int i = 0; i < kLines; ++i) {
        if (++writeIdx[i] >= buffers[i].size()) {
            writeIdx[i] = 0;
        }
    }

    outL = 0.5f * (x0 + x2 - x1 * 0.35f);
    outR = 0.5f * (x1 + x3 - x2 * 0.35f);
}

// ============================================================================
// MusicSlot
// ============================================================================

void AmbientMusicSynth::MusicSlot::initForSeed(uint32_t seed, int initialBiome) {
    score = AmbientMusicSynth::buildScoreForSeed(seed);
    musicTime = 0.0;
    lastStepIndex = -1;
    lastChordDegree = -1;
    lastPadBiome = initialBiome;

    const float rootHz = AmbientMusicSynth::midiToFreq(static_cast<float>(score.rootMidi));
    bassTargetFreq = rootHz;
    bassCurrentFreq = rootHz;
    bassSubPhase = 0.0f;
    bassBodyPhaseL = 0.0f;
    bassBodyPhaseR = 0.37f;
    bassFifthPhase = 0.0f;
    bassBreathPhase = 0.0f;

    for (auto& ps : padSlots) {
        ps.active = false;
        ps.targetActive = false;
        ps.gain = 0.0f;
    }
    for (auto& mv : melodyVoices) {
        mv.active = false;
    }
    for (auto& sv : shimmerVoices) {
        sv.active = false;
    }
    resetFilters();
}

void AmbientMusicSynth::MusicSlot::resetFilters() {
    bassFilterL.reset();
    bassFilterR.reset();
    padFilterL.reset();
    padFilterR.reset();
}

// ============================================================================
// AmbientMusicSynth
// ============================================================================

AmbientMusicSynth::AmbientMusicSynth() {
    prepare(48000);
    m_slots[0].initForSeed(42u, 0);
}

void AmbientMusicSynth::prepare(int sampleRate) {
    m_sampleRate = std::clamp(sampleRate, 8000, 384000);
    m_invSampleRate = 1.0f / static_cast<float>(m_sampleRate);
    m_reverb.prepare(m_sampleRate);
    m_slots[0].resetFilters();
    m_slots[1].resetFilters();
    m_ctrlCounter = 0;
}

void AmbientMusicSynth::resetEffects() {
    m_reverb.clear();
    m_slots[0].resetFilters();
    m_slots[1].resetFilters();
}

void AmbientMusicSynth::setWorldSeed(uint32_t seed) {
    m_pendingSeed.store(seed, std::memory_order_relaxed);
    m_seedGen.fetch_add(1u, std::memory_order_release);
}

AmbientMusicSynth::SeedScore AmbientMusicSynth::buildScoreForSeed(uint32_t seed) {
    uint32_t rng = seed ^ 0x517CC1B7u;
    if (rng == 0u) rng = 0x12345678u;

    SeedScore s;
    s.seed = seed;
    // Базовая тоника C2 (36) .. G2 (43): суб-октава попадает в глубокий диапазон ~32.7..49 Гц
    s.rootMidi = randRangeInt(rng, 36, 43);
    s.timbreWarmth = randFloat01(rng);
    s.fmColor = randFloat01(rng);
    s.bassPulseRate = 0.09f + randFloat01(rng) * 0.09f;

    // Курируемые гармонические шаблоны (ступени 0..6) — благозвучны во всех трёх ладах биомов
    static constexpr std::array<std::array<int, 4>, 8> kTemplates = {{
        {0, 5, 3, 4},
        {0, 3, 5, 6},
        {0, 6, 5, 3},
        {0, 2, 5, 4},
        {5, 3, 0, 4},
        {3, 5, 6, 0},
        {0, 4, 5, 3},
        {2, 5, 3, 6}
    }};

    for (int sec = 0; sec < kSectionsCount; ++sec) {
        const int tmpl = randRangeInt(rng, 0, static_cast<int>(kTemplates.size()) - 1);
        s.sectionChords[sec] = kTemplates[tmpl];

        // Небольшая сид-мутация третьей ступени для разнообразия разделов
        if (sec >= 2 && sec <= 7 && randFloat01(rng) < 0.45f) {
            constexpr std::array<int, 5> kCandidates = {0, 2, 3, 5, 6};
            s.sectionChords[sec][2] = kCandidates[randRangeInt(rng, 0, 4)];
        }
    }

    // Раздел 0 всегда начинается на устойчивой тонике, а раздел 9 возвращается к тонике (бесшовный цикл)
    s.sectionChords[0][0] = 0;
    s.sectionChords[0][1] = 0;
    s.sectionChords[9][2] = 5;
    s.sectionChords[9][3] = 0;

    // Генерируем плавный основной и контрастный 8-шаговые мотивы (ступенчатые интервалы без скачков)
    auto buildMotif = [&](std::array<int, 8>& degs, std::array<bool, 8>& mask) {
        int cur = randRangeInt(rng, 0, 4);
        for (int i = 0; i < 8; ++i) {
            const int step = randRangeInt(rng, -2, 2);
            cur = std::clamp(cur + step, 0, 8);
            degs[i] = cur;
            // Примерно половина шагов звучит, остальные — созерцательные паузы
            mask[i] = (i == 0) || (randFloat01(rng) < 0.56f);
        }
        // Гарантируем минимум 3 ноты в мотиве
        mask[3] = true;
        mask[6] = (randFloat01(rng) < 0.7f);
    };

    buildMotif(s.mainMotifDegrees, s.mainMotifMask);
    buildMotif(s.altMotifDegrees, s.altMotifMask);

    return s;
}

int AmbientMusicSynth::scaleDegreeToSemitones(int degree, int biomeIndex) {
    // 0: Риф — светлый дорийский лад
    // 1: Фиолетовый грот — эолийский/мистический лад
    // 2: Глубоководная бездна — тёмный фригийский лад
    static constexpr int kScales[3][7] = {
        {0, 2, 3, 5, 7, 9, 10}, // Dorian
        {0, 2, 3, 5, 7, 8, 10}, // Aeolian
        {0, 1, 3, 5, 7, 8, 10}  // Phrygian
    };

    const int b = std::clamp(biomeIndex, 0, 2);
    int oct = 0;
    int idx = degree;
    while (idx < 0) {
        idx += 7;
        --oct;
    }
    while (idx >= 7) {
        idx -= 7;
        ++oct;
    }
    return oct * 12 + kScales[b][idx];
}

float AmbientMusicSynth::midiToFreq(float midiNote) {
    return 440.0f * std::pow(2.0f, (midiNote - 69.0f) * (1.0f / 12.0f));
}

void AmbientMusicSynth::checkPendingSeed() {
    const uint32_t gen = m_seedGen.load(std::memory_order_acquire);
    if (gen == m_appliedSeedGen) return;

    m_appliedSeedGen = gen;
    const uint32_t nextSeed = m_pendingSeed.load(std::memory_order_relaxed);
    if (nextSeed == m_currentSeed && m_hasRendered) {
        return;
    }
    m_currentSeed = nextSeed;

    // Определяем доминирующий биом для стартового аккорда нового мира
    int initBiome = 0;
    if (m_biomeWeights[1] > m_biomeWeights[initBiome]) initBiome = 1;
    if (m_biomeWeights[2] > m_biomeWeights[initBiome]) initBiome = 2;

    if (!m_hasRendered) {
        // Первый запуск мира — чистый старт с t = 0 без кроссфейда со старой темой
        m_slots[m_activeSlot].initForSeed(nextSeed, initBiome);
        m_seedXfadeActive = false;
        m_seedXfade = 1.0f;
    } else {
        // Регенерация мира — плавно переходим на новую композицию с t = 0
        const int nextSlot = 1 - m_activeSlot;
        m_slots[nextSlot].initForSeed(nextSeed, initBiome);
        m_seedXfadeActive = true;
        m_seedXfade = 0.0f;
    }
}

void AmbientMusicSynth::triggerPadChord(MusicSlot& slot, int chordDegree, int biomeIndex) {
    // Помечаем текущие активные аккорды на плавное затухание
    int bestSlot = 0;
    float lowestGain = 2.0f;
    for (int i = 0; i < static_cast<int>(slot.padSlots.size()); ++i) {
        auto& ps = slot.padSlots[i];
        ps.targetActive = false;
        if (!ps.active) {
            bestSlot = i;
            lowestGain = -1.0f;
            break;
        }
        if (ps.gain < lowestGain) {
            lowestGain = ps.gain;
            bestSlot = i;
        }
    }

    auto& dst = slot.padSlots[bestSlot];
    const int b = std::clamp(biomeIndex, 0, 2);
    const int baseMidi = slot.score.rootMidi + 12; // Регистр пэда на октаву выше баса

    // Войсинг аккорда адаптируется под характер биома
    std::array<int, 5> degOffsets{};
    if (b == 0) {
        // Риф: открытый add9 / дорийская 6-я
        degOffsets = {0, 4, 7, 8, 12};
    } else if (b == 1) {
        // Фиолетовый грот: зависший sus4 / 11-я ступень
        degOffsets = {0, 3, 4, 7, 10};
    } else {
        // Бездна: широкий сумрачный квинтаккорд с глубоким низом и минорной терцией
        degOffsets = {-7, 0, 4, 7, 9};
    }

    for (int v = 0; v < 5; ++v) {
        const int semi = scaleDegreeToSemitones(chordDegree + degOffsets[v], b);
        dst.freqs[v] = midiToFreq(static_cast<float>(baseMidi + semi));
        if (!dst.active) {
            dst.phases[v] = static_cast<float>(v) * 1.13f;
            dst.detunePhases[v] = static_cast<float>(v) * 2.17f;
        }
    }

    dst.active = true;
    dst.targetActive = true;
    if (lowestGain < 0.0f) {
        dst.gain = 0.0f;
    }

    // Плавно обновляем цель суб-баса
    const int bassSemi = scaleDegreeToSemitones(chordDegree, b);
    slot.bassTargetFreq = midiToFreq(static_cast<float>(slot.score.rootMidi + bassSemi));
    slot.lastChordDegree = chordDegree;
    slot.lastPadBiome = b;
}

void AmbientMusicSynth::triggerMelodyNote(MusicSlot& slot, int chordDegree, int degreeOffset,
                                          int biomeIndex, int sectionIdx,
                                          float accent, bool isShimmer) {
    const int b = std::clamp(biomeIndex, 0, 2);

    auto pickVoice = [](auto& pool) -> MelodyVoice& {
        MelodyVoice* chosen = &pool[0];
        float oldestScore = -1.0f;
        for (auto& v : pool) {
            if (!v.active) return v;
            const float progress = v.age / std::max(0.1f, v.attackSec + v.holdSec + v.releaseSec);
            if (progress > oldestScore) {
                oldestScore = progress;
                chosen = &v;
            }
        }
        return *chosen;
    };

    MelodyVoice& voice = isShimmer ? pickVoice(slot.shimmerVoices) : pickVoice(slot.melodyVoices);

    // Регистр мелодии мягко зависит от биома: Риф выше, Бездна глубже
    int octaveShift = isShimmer ? 36 : 24;
    if (!isShimmer && b == 2) {
        octaveShift = 12; // В бездне мелодия поёт на октаву глубже
    } else if (!isShimmer && b == 0 && (sectionIdx == 2 || sectionIdx == 5)) {
        octaveShift = 24;
    }

    const int deg = chordDegree + degreeOffset;
    const int semi = scaleDegreeToSemitones(deg, b);
    const float midi = std::clamp(static_cast<float>(slot.score.rootMidi + octaveShift + semi),
                                  48.0f, isShimmer ? 93.0f : 84.0f);

    uint32_t noteHash = slot.score.seed ^ static_cast<uint32_t>(slot.lastStepIndex * 2654435761u)
                        ^ (isShimmer ? 0xA5A5u : 0x5A5Au);
    const float r0 = randFloat01(noteHash);
    const float r1 = randFloat01(noteHash);

    voice.active = true;
    voice.age = 0.0f;
    voice.freq = midiToFreq(midi);
    voice.carrierPhase = 0.0f;
    voice.modPhase = 0.0f;
    voice.subPhase = 0.0f;

    if (isShimmer) {
        voice.attackSec  = 2.2f + r0 * 1.6f;
        voice.holdSec    = 0.8f + r1 * 1.2f;
        voice.releaseSec = 6.0f + r0 * 3.5f;
        voice.fmRatio    = 3.0f;
        voice.fmIndex    = 0.35f + 0.30f * slot.score.fmColor;
        voice.gain       = accent * (0.45f + 0.35f * r1);
        voice.pan        = 0.15f + r0 * 0.70f;
        voice.shimmerMix = 1.0f;
    } else {
        voice.attackSec  = (b == 2 ? 1.8f : 1.1f) + r0 * 1.2f;
        voice.holdSec    = 0.7f + r1 * 1.3f;
        voice.releaseSec = (b == 2 ? 6.5f : 5.0f) + r0 * 3.2f;
        // Тембр мелодии по биому: кристальный FM-колокол в рифе, бархатный в гроте, тёмный полый в бездне
        voice.fmRatio    = (b == 0) ? 2.0f : ((b == 1) ? 3.0f : 1.5f);
        voice.fmIndex    = ((b == 0) ? 0.85f : ((b == 1) ? 0.55f : 0.38f))
                        * (0.75f + 0.50f * slot.score.fmColor);
        voice.gain       = accent * (0.72f + 0.28f * r1);
        voice.pan        = 0.22f + r0 * 0.56f;
        voice.shimmerMix = 0.0f;
    }
}

void AmbientMusicSynth::advanceSequencer(MusicSlot& slot, int biomeIndex) {
    const int stepIdx = static_cast<int>(slot.musicTime / kStepDurationSec) % kTotalSteps;
    const int sectionIdx = std::clamp(stepIdx / kStepsPerSection, 0, kSectionsCount - 1);
    const int stepInSection = stepIdx % kStepsPerSection;

    // Смена аккорда каждые 4 такта (8 шагов по 2 с = 16 с), в конце раздела 9 — выход на тонику
    const int chordPos = std::clamp(stepInSection / 8, 0, 3);
    const int chordDegree = slot.score.sectionChords[sectionIdx][chordPos];

    const bool stepChanged = (stepIdx != slot.lastStepIndex);
    const bool biomeChanged = (slot.lastPadBiome != biomeIndex);

    if (stepChanged || biomeChanged || slot.lastChordDegree < 0) {
        if (chordDegree != slot.lastChordDegree || biomeChanged) {
            triggerPadChord(slot, chordDegree, biomeIndex);
        }
    }

    if (!stepChanged) return;
    slot.lastStepIndex = stepIdx;

    const auto& prof = kSectionProfiles[sectionIdx];
    const auto& motifDeg = prof.useAltMotif ? slot.score.altMotifDegrees : slot.score.mainMotifDegrees;
    const auto& motifMask = prof.useAltMotif ? slot.score.altMotifMask : slot.score.mainMotifMask;

    // Детерминированное решение о появлении мелодической фразы на текущем шаге
    uint32_t stepRng = slot.score.seed ^ static_cast<uint32_t>((stepIdx + 1) * 747796405u + 2891336453u);
    const float rollMel = randFloat01(stepRng);
    const float rollShim = randFloat01(stepRng);

    // В самом начале мира (первые 8 секунд, шаги 0..3) звучит только глубокий бас и вход пэда,
    // чтобы тема раскрывалась постепенно и величественно.
    const bool allowMelody = (stepIdx >= 4) && (stepIdx < kTotalSteps - 4);

    // В бездне мелодия становится чуть более разреженной и созерцательной
    const float biomeMelMult = (biomeIndex == 2) ? 0.72f : ((biomeIndex == 1) ? 0.90f : 1.0f);
    const float effectiveMelChance = prof.melodyDensity * biomeMelMult;

    const int motifPos = stepIdx % 8;
    // Ноты появляются не чаще чем через шаг (каждые 4+ секунды), сохраняя неспешный темп
    if (allowMelody && (stepIdx % 2 == 0) && motifMask[motifPos] && rollMel < effectiveMelChance) {
        const float accent = 0.65f + 0.35f * prof.melodyDensity;
        triggerMelodyNote(slot, chordDegree, motifDeg[motifPos], biomeIndex, sectionIdx, accent, false);
    }

    // Редкие эфирные обертоны-шиммеры (сильнее в Рифе и Гроте, почти отсутствуют в Бездне)
    const float biomeShimMult = (biomeIndex == 2) ? 0.25f : ((biomeIndex == 1) ? 0.85f : 1.0f);
    if (allowMelody && (stepIdx % 3 == 1) && rollShim < prof.shimmerDensity * biomeShimMult * 0.55f) {
        const int shimDeg = (motifDeg[(motifPos + 2) % 8] % 5) + 2;
        triggerMelodyNote(slot, chordDegree, shimDeg, biomeIndex, sectionIdx, 0.75f, true);
    }
}

void AmbientMusicSynth::updateControlRate(float ctrlDt, int biomeIndex, float depthFactor) {
    const int b = std::clamp(biomeIndex, 0, 2);
    const float biomeAlpha = smoothAlpha(ctrlDt, 1.85f);
    for (int i = 0; i < 3; ++i) {
        const float target = (i == b) ? 1.0f : 0.0f;
        m_biomeWeights[i] += (target - m_biomeWeights[i]) * biomeAlpha;
    }

    m_smoothDepth += (clamp01(depthFactor) - m_smoothDepth) * smoothAlpha(ctrlDt, 0.9f);
    m_padLfoPhase += TWO_PI * 0.055f * ctrlDt;
    wrapPhase(m_padLfoPhase);

    const float wReef   = m_biomeWeights[0];
    const float wGrotto = m_biomeWeights[1];
    const float wAbyss  = m_biomeWeights[2];

    // Плавный профиль текущего раздела 10-минутной формы
    const auto& activeSlot = m_slots[m_activeSlot];
    const float exactSec = static_cast<float>(activeSlot.musicTime / 60.0);
    const int secA = static_cast<int>(exactSec) % kSectionsCount;
    const int secB = (secA + 1) % kSectionsCount;
    const float secFrac = exactSec - std::floor(exactSec);
    // Плавный переход параметров раздела в последние 12 секунд каждого 60-секундного блока
    const float blend = clamp01((secFrac - 0.80f) / 0.20f);
    const float smoothBlend = blend * blend * (3.0f - 2.0f * blend);

    const auto& pA = kSectionProfiles[secA];
    const auto& pB = kSectionProfiles[secB];
    const float secBass   = pA.bassLevel  + (pB.bassLevel  - pA.bassLevel)  * smoothBlend;
    const float secPad    = pA.padLevel   + (pB.padLevel   - pA.padLevel)   * smoothBlend;
    const float secFilter = pA.filterOpen + (pB.filterOpen - pA.filterOpen) * smoothBlend;

    const float warmth = activeSlot.score.timbreWarmth;
    const float padLfo = 0.5f + 0.5f * std::sin(m_padLfoPhase);

    // Срезы фильтров зависят от биома, глубины и драматургии раздела
    const float depthDarken = 1.0f - 0.28f * m_smoothDepth;
    const float bassHz = (135.0f * wReef + 120.0f * wGrotto + 102.0f * wAbyss)
                         * (0.85f + 0.35f * secFilter + 0.15f * warmth) * depthDarken;
    const float padHz  = (980.0f * wReef + 760.0f * wGrotto + 460.0f * wAbyss)
                        * (0.68f + 0.45f * secFilter + 0.18f * padLfo) * depthDarken;

    m_bassCutNorm = std::clamp(TWO_PI * bassHz * m_invSampleRate, 0.002f, 0.35f);
    m_padCutNorm  = std::clamp(TWO_PI * padHz  * m_invSampleRate, 0.004f, 0.40f);

    // Аранжировка громкостей слоёв по биому
    m_bassGain    = (0.28f * wReef + 0.31f * wGrotto + 0.38f * wAbyss) * secBass * (0.92f + 0.14f * m_smoothDepth);
    m_padGain     = (0.16f * wReef + 0.19f * wGrotto + 0.14f * wAbyss) * secPad;
    m_melodyGain  = (0.17f * wReef + 0.15f * wGrotto + 0.14f * wAbyss);
    m_shimmerGain = (0.075f * wReef + 0.065f * wGrotto + 0.025f * wAbyss);

    // Настройки реверберации: светлее в Рифе, максимально глубоко и густо в Гроте и Бездне
    m_reverbFeedback = 0.79f * wReef + 0.845f * wGrotto + 0.835f * wAbyss;
    const float revDampHz = (2400.0f * wReef + 1750.0f * wGrotto + 1050.0f * wAbyss) * depthDarken;
    m_reverbLpAlpha = smoothAlpha(m_invSampleRate, 1.0f / (TWO_PI * std::max(250.0f, revDampHz)));
    m_reverbWet     = 0.42f * wReef + 0.52f * wGrotto + 0.48f * wAbyss;

    // Продвигаем секвенсор активного (и при кроссфейде — второго) слота
    advanceSequencer(m_slots[m_activeSlot], b);
    if (m_seedXfadeActive) {
        advanceSequencer(m_slots[1 - m_activeSlot], b);
    }
}

void AmbientMusicSynth::renderSlotSample(MusicSlot& slot, float dt,
                                         float& dryL, float& dryR,
                                         float& revSendL, float& revSendR) {
    // ------------------------------------------------------------------------
    // 1. Глубокий синтетический бас («звук глубин»)
    // ------------------------------------------------------------------------
    const float bassGlideAlpha = smoothAlpha(dt, 0.48f);
    slot.bassCurrentFreq += (slot.bassTargetFreq - slot.bassCurrentFreq) * bassGlideAlpha;

    slot.bassBreathPhase += TWO_PI * slot.score.bassPulseRate * dt;
    wrapPhase(slot.bassBreathPhase);
    const float breath = 0.78f + 0.22f * std::sin(slot.bassBreathPhase);

    // Суб-октава удерживается не ниже 28 Гц для читаемой физической глубины
    const float subFreq = std::max(28.0f, slot.bassCurrentFreq * 0.5f);
    const float bodyFreqL = slot.bassCurrentFreq * 0.9965f;
    const float bodyFreqR = slot.bassCurrentFreq * 1.0035f;
    const float fifthFreq = slot.bassCurrentFreq * 1.4983f;

    slot.bassSubPhase   += TWO_PI * subFreq   * dt;
    slot.bassBodyPhaseL += TWO_PI * bodyFreqL * dt;
    slot.bassBodyPhaseR += TWO_PI * bodyFreqR * dt;
    slot.bassFifthPhase += TWO_PI * fifthFreq * dt;
    wrapPhase(slot.bassSubPhase);
    wrapPhase(slot.bassBodyPhaseL);
    wrapPhase(slot.bassBodyPhaseR);
    wrapPhase(slot.bassFifthPhase);

    const float subSine = std::sin(slot.bassSubPhase);
    const float bodyL   = softTriangle(slot.bassBodyPhaseL);
    const float bodyR   = softTriangle(slot.bassBodyPhaseR);
    const float fifth   = std::sin(slot.bassFifthPhase) * 0.22f;

    const float rawBassL = subSine * 0.74f + bodyL * 0.44f + fifth;
    const float rawBassR = subSine * 0.74f + bodyR * 0.44f + fifth;

    float bLowL = 0.0f, bBandL = 0.0f;
    float bLowR = 0.0f, bBandR = 0.0f;
    slot.bassFilterL.process(rawBassL, m_bassCutNorm, 0.78f, bLowL, bBandL);
    slot.bassFilterR.process(rawBassR, m_bassCutNorm * 1.02f, 0.78f, bLowR, bBandR);

    // Мягкая тёплая сатурация добавляет 2-ю/3-ю гармоники, чтобы бас ощущался на любых колонках
    const float bassDrive = 1.45f + 0.45f * m_biomeWeights[2];
    const float bassL = std::tanh(bLowL * bassDrive) * (m_bassGain * breath);
    const float bassR = std::tanh(bLowR * bassDrive) * (m_bassGain * breath);

    // ------------------------------------------------------------------------
    // 2. Текстурный океанический пэд (4-слотовый бесшовный кроссфейд аккордов)
    // ------------------------------------------------------------------------
    float padSumL = 0.0f;
    float padSumR = 0.0f;
    const float padFadeStep = dt / kPadFadeSec;

    for (auto& ps : slot.padSlots) {
        if (!ps.active) continue;

        if (ps.targetActive) {
            ps.gain = std::min(1.0f, ps.gain + padFadeStep);
        } else {
            ps.gain = std::max(0.0f, ps.gain - padFadeStep);
            if (ps.gain <= 0.0f) {
                ps.active = false;
                continue;
            }
        }

        const float env = ps.gain * ps.gain * (3.0f - 2.0f * ps.gain);
        float chordL = 0.0f;
        float chordR = 0.0f;

        for (int v = 0; v < 5; ++v) {
            const float f = ps.freqs[v];
            ps.phases[v]       += TWO_PI * f * dt;
            ps.detunePhases[v] += TWO_PI * (f * (1.0f + 0.0028f * (v % 2 == 0 ? 1.0f : -1.0f))) * dt;
            wrapPhase(ps.phases[v]);
            wrapPhase(ps.detunePhases[v]);

            const float voiceA = std::sin(ps.phases[v]) * 0.65f + softTriangle(ps.detunePhases[v]) * 0.35f;
            const float pan = 0.20f + 0.15f * static_cast<float>(v);
            chordL += voiceA * (1.0f - pan);
            chordR += voiceA * pan;
        }

        padSumL += chordL * env * 0.24f;
        padSumR += chordR * env * 0.24f;
    }

    float pLowL = 0.0f, pBandL = 0.0f;
    float pLowR = 0.0f, pBandR = 0.0f;
    slot.padFilterL.process(padSumL, m_padCutNorm, 0.72f, pLowL, pBandL);
    slot.padFilterR.process(padSumR, m_padCutNorm * 1.03f, 0.72f, pLowR, pBandR);

    const float padL = (pLowL * 0.88f + pBandL * 0.14f) * m_padGain;
    const float padR = (pLowR * 0.88f + pBandR * 0.14f) * m_padGain;

    // ------------------------------------------------------------------------
    // 3. Неспешная развивающаяся мелодия + эфирный шиммер
    // ------------------------------------------------------------------------
    float melL = 0.0f, melR = 0.0f;
    float shimL = 0.0f, shimR = 0.0f;

    auto processVoicePool = [&](auto& pool, float poolGain, float& accL, float& accR) {
        for (auto& v : pool) {
            if (!v.active) continue;
            v.age += dt;

            const float totalDur = v.attackSec + v.holdSec + v.releaseSec;
            if (v.age >= totalDur) {
                v.active = false;
                continue;
            }

            float env = 1.0f;
            if (v.age < v.attackSec) {
                const float u = v.age / std::max(0.01f, v.attackSec);
                env = u * u * (3.0f - 2.0f * u);
            } else if (v.age > v.attackSec + v.holdSec) {
                const float u = (v.age - v.attackSec - v.holdSec) / std::max(0.01f, v.releaseSec);
                const float inv = clamp01(1.0f - u);
                env = inv * inv;
            }

            // Лёгкое живое вибрато после атаки
            const float vib = 1.0f + 0.0022f * std::sin(v.age * 4.2f) * clamp01(v.age * 0.5f);
            const float instFreq = v.freq * vib;

            v.carrierPhase += TWO_PI * instFreq * dt;
            v.modPhase     += TWO_PI * (instFreq * v.fmRatio) * dt;
            v.subPhase     += TWO_PI * (instFreq * 0.5f) * dt;
            wrapPhase(v.carrierPhase);
            wrapPhase(v.modPhase);
            wrapPhase(v.subPhase);

            // Мягкий FM-обертон ярче на атаке и постепенно растворяется в чистый синус
            const float modAmt = v.fmIndex * (0.28f + 0.72f * env);
            const float sig = (std::sin(v.carrierPhase + std::sin(v.modPhase) * modAmt) * 0.78f
                               + std::sin(v.subPhase) * 0.22f)
                              * env * v.gain * poolGain;

            accL += sig * (1.0f - v.pan);
            accR += sig * v.pan;
        }
    };

    processVoicePool(slot.melodyVoices, m_melodyGain, melL, melR);
    processVoicePool(slot.shimmerVoices, m_shimmerGain, shimL, shimR);

    dryL = bassL + padL * 0.72f + melL * 0.55f + shimL * 0.35f;
    dryR = bassR + padR * 0.72f + melR * 0.55f + shimR * 0.35f;

    // Бас почти не шлём в ревербератор, чтобы низ оставался чистым и собранным
    revSendL = bassL * 0.10f + padL * 0.85f + melL * 1.15f + shimL * 1.35f;
    revSendR = bassR * 0.10f + padR * 0.85f + melR * 1.15f + shimR * 1.35f;
}

void AmbientMusicSynth::processFrame(float dt, int biomeIndex, float depthFactor,
                                     float& outL, float& outR) {
    checkPendingSeed();
    m_hasRendered = true;

    if (m_ctrlCounter <= 0) {
        const float ctrlDt = dt * static_cast<float>(kControlInterval);
        updateControlRate(ctrlDt, biomeIndex, depthFactor);
        m_ctrlCounter = kControlInterval;
    }
    --m_ctrlCounter;

    // Непрерывный 10-минутный музыкальный таймер (тикает даже над водой)
    auto advanceTime = [dt](double& t) {
        t += static_cast<double>(dt);
        if (t >= kLoopDurationSec) {
            t = std::fmod(t, kLoopDurationSec);
        }
    };

    advanceTime(m_slots[m_activeSlot].musicTime);

    float dryL = 0.0f, dryR = 0.0f;
    float sendL = 0.0f, sendR = 0.0f;

    renderSlotSample(m_slots[m_activeSlot], dt, dryL, dryR, sendL, sendR);

    if (m_seedXfadeActive) {
        const int nextSlot = 1 - m_activeSlot;
        advanceTime(m_slots[nextSlot].musicTime);

        m_seedXfade = std::min(1.0f, m_seedXfade + dt / kSeedCrossfadeSec);
        // Equal-power кроссфейд между старой и новой темой при регенерации мира
        const float angle = m_seedXfade * (PI * 0.5f);
        const float gOld = std::cos(angle);
        const float gNew = std::sin(angle);

        float nextDryL = 0.0f, nextDryR = 0.0f;
        float nextSendL = 0.0f, nextSendR = 0.0f;
        renderSlotSample(m_slots[nextSlot], dt, nextDryL, nextDryR, nextSendL, nextSendR);

        dryL  = dryL  * gOld + nextDryL  * gNew;
        dryR  = dryR  * gOld + nextDryR  * gNew;
        sendL = sendL * gOld + nextSendL * gNew;
        sendR = sendR * gOld + nextSendR * gNew;

        if (m_seedXfade >= 1.0f) {
            m_activeSlot = nextSlot;
            m_seedXfadeActive = false;
        }
    }

    float wetL = 0.0f, wetR = 0.0f;
    m_reverb.process(sendL, sendR, m_reverbFeedback, m_reverbLpAlpha, wetL, wetR);

    outL = dryL + wetL * m_reverbWet;
    outR = dryR + wetR * m_reverbWet;
}
