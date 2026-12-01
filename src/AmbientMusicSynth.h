#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

class AmbientMusicSynth {
public:
    AmbientMusicSynth();

    // Вызывается при инициализации или смене частоты дискретизации устройства
    void prepare(int sampleRate);

    // Сброс фильтров и линий задержки ревербератора (например, при горячей смене устройства)
    void resetEffects();

    // Потокобезопасная смена сида мира (GUI -> audio thread).
    // Если музыка уже звучала, выполняется плавный кроссфейд к новой теме с t = 0.
    void setWorldSeed(uint32_t seed);

    // Генерация одного стерео-сэмпла (вызывается в аудиопотоке без аллокаций и блокировок).
    // biomeIndex: 0 = Reef, 1 = Purple Grotto, 2 = Abyssal Trench.
    // depthFactor: 0.0 (у поверхности) .. 1.0 (глубоководный каньон).
    void processFrame(float dt, int biomeIndex, float depthFactor,
                      float& outL, float& outR);

private:
    static constexpr double kLoopDurationSec   = 600.0; // 10 минут (150 тактов по 4 с)
    static constexpr double kStepDurationSec   = 2.0;   // Полтакта (300 шагов в цикле)
    static constexpr int    kTotalSteps        = 300;
    static constexpr int    kSectionsCount     = 10;
    static constexpr int    kStepsPerSection   = 30;    // 15 тактов = 60 с на раздел
    static constexpr int    kControlInterval   = 32;    // Обновление медленных LFO/коэффициентов
    static constexpr float  kSeedCrossfadeSec  = 3.2f;
    static constexpr float  kPadFadeSec        = 3.4f;

    struct SVFilter {
        float low  = 0.0f;
        float band = 0.0f;
        void reset() {
            low = 0.0f;
            band = 0.0f;
        }
        void process(float in, float cutoffNorm, float q, float& outLow, float& outBand);
    };

    struct SeedScore {
        uint32_t seed = 42u;
        int   rootMidi = 38;            // D2 (базовая тоника C2..G2)
        float timbreWarmth = 0.5f;      // 0..1: яркость/теплота фильтров мира
        float fmColor = 0.5f;           // 0..1: стеклянный/бархатный оттенок мелодии
        float bassPulseRate = 0.14f;    // Гц: скорость медленного дыхания суб-баса
        std::array<std::array<int, 4>, kSectionsCount> sectionChords{};
        std::array<int, 8>  mainMotifDegrees{};
        std::array<bool, 8> mainMotifMask{};
        std::array<int, 8>  altMotifDegrees{};
        std::array<bool, 8> altMotifMask{};
    };

    struct PadChordSlot {
        bool  active = false;
        bool  targetActive = false;
        float gain = 0.0f;
        std::array<float, 5> freqs{110.0f, 165.0f, 220.0f, 247.0f, 330.0f};
        std::array<float, 5> phases{0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        std::array<float, 5> detunePhases{0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    };

    struct MelodyVoice {
        bool  active = false;
        float age = 0.0f;
        float attackSec = 1.6f;
        float holdSec = 0.8f;
        float releaseSec = 6.0f;
        float freq = 220.0f;
        float carrierPhase = 0.0f;
        float modPhase = 0.0f;
        float subPhase = 0.0f;
        float fmRatio = 2.0f;
        float fmIndex = 0.6f;
        float gain = 0.0f;
        float pan = 0.5f;
        float shimmerMix = 0.0f;
    };

    struct MusicSlot {
        SeedScore score;
        double musicTime = 0.0;
        int    lastStepIndex = -1;
        int    lastChordDegree = -1;
        int    lastPadBiome = -1;

        // Глубокий суб-бас
        float bassTargetFreq = 73.42f;
        float bassCurrentFreq = 73.42f;
        float bassSubPhase = 0.0f;
        float bassBodyPhaseL = 0.0f;
        float bassBodyPhaseR = 0.0f;
        float bassFifthPhase = 0.0f;
        float bassBreathPhase = 0.0f;
        SVFilter bassFilterL;
        SVFilter bassFilterR;

        // Полифонический кроссфейд аккордового пэда (4 слота исключают щелчки при частом нажатии B)
        std::array<PadChordSlot, 4> padSlots;
        SVFilter padFilterL;
        SVFilter padFilterR;

        // Неспешная развивающаяся мелодия и редкий верхний шиммер
        std::array<MelodyVoice, 4> melodyVoices;
        std::array<MelodyVoice, 2> shimmerVoices;

        void initForSeed(uint32_t seed, int initialBiome);
        void resetFilters();
    };

    struct FdnReverb {
        static constexpr int kLines = 4;
        std::array<std::vector<float>, kLines> buffers;
        std::array<size_t, kLines> writeIdx{0, 0, 0, 0};
        std::array<float, kLines> lpState{0.0f, 0.0f, 0.0f, 0.0f};
        float modPhase = 0.0f;
        int   sampleRate = 48000;

        void prepare(int sr);
        void clear();
        void process(float inL, float inR, float feedback, float lpAlpha,
                     float& outL, float& outR);
    };

    static SeedScore buildScoreForSeed(uint32_t seed);
    static int scaleDegreeToSemitones(int degree, int biomeIndex);
    static float midiToFreq(float midiNote);

    void checkPendingSeed();
    void updateControlRate(float ctrlDt, int biomeIndex, float depthFactor);
    void advanceSequencer(MusicSlot& slot, int biomeIndex);
    void triggerPadChord(MusicSlot& slot, int chordDegree, int biomeIndex);
    void triggerMelodyNote(MusicSlot& slot, int chordDegree, int degreeOffset,
                           int biomeIndex, int sectionIdx, float accent, bool isShimmer);
    void renderSlotSample(MusicSlot& slot, float dt,
                          float& dryL, float& dryR,
                          float& revSendL, float& revSendR);

    int   m_sampleRate = 48000;
    float m_invSampleRate = 1.0f / 48000.0f;
    int   m_ctrlCounter = 0;

    // Атомарная передача нового сида из GUI-потока
    std::atomic<uint32_t> m_pendingSeed{42u};
    std::atomic<uint32_t> m_seedGen{0u};
    uint32_t m_appliedSeedGen = 0u;
    uint32_t m_currentSeed = 42u;
    bool     m_hasRendered = false;

    // Два слота для плавного кроссфейда при смене сида
    std::array<MusicSlot, 2> m_slots;
    int   m_activeSlot = 0;
    bool  m_seedXfadeActive = false;
    float m_seedXfade = 1.0f;

    // Сглаженные веса аранжировки для 3 биомов и глубины
    std::array<float, 3> m_biomeWeights{1.0f, 0.0f, 0.0f};
    float m_smoothDepth = 0.5f;
    float m_padLfoPhase = 0.0f;

    // Кэшированные коэффициенты control-rate
    float m_bassCutNorm = 0.02f;
    float m_padCutNorm = 0.05f;
    float m_reverbFeedback = 0.81f;
    float m_reverbLpAlpha = 0.18f;
    float m_bassGain = 0.30f;
    float m_padGain = 0.17f;
    float m_melodyGain = 0.16f;
    float m_shimmerGain = 0.06f;
    float m_reverbWet = 0.42f;

    FdnReverb m_reverb;
};
