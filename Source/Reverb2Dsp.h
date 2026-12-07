#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <vector>

/** DSP von PB Reverb 2: großer Algorithmus-Hall (Feedback-Delay-Netz mit 8 Leitungen) mit Jahrzehnt-Wahl.

    Die Ära ist ein Satz stetiger Kennwerte (Bandbreite, Federdispersion, Dichte, Modulation, Körnung,
    Sättigung). Beim Umschalten gleiten alle Kennwerte in ~60 ms zum neuen Satz - die Fahne läuft weiter,
    nichts knackt. Ohne Latenz; Decay ist die RT60-Zeit (Abfall um 60 dB) der tiefen/mittleren Frequenzen. */
class Reverb2Dsp
{
public:
    enum Era { sixties = 0, seventies, eighties, nineties, twoThousands, modern, numEras };

    struct Settings
    {
        int era = modern;
        float size = 0.5f;          // 0..1: Raumgröße (Länge der Leitungen)
        float decaySec = 2.5f;      // RT60, 0,2 .. 20 s
        float preDelayMs = 20.0f;   // 0 .. maxSyncedPreDelayMs
        float diffusion = 0.75f;    // 0..1: wie schnell der Hall dicht wird
        float damping = 0.35f;      // 0..1: Höhen klingen schneller ab
        float modulation = 0.5f;    // 0..1: Tonhöhenbewegung in der Fahne (50 % = typisch für die Ära)
        float width = 1.0f;         // 0..1,5: Stereobreite des Halls
        float lowCutHz = 80.0f;     // Post-EQ: Low Cut, Low Shelf, Glocke, High Shelf, High Cut
        float highCutHz = 16000.0f;
        float eqLowDb = 0.0f;       // Low Shelf bei eqLowHz
        float eqMidHz = 1000.0f, eqMidDb = 0.0f;
        float eqHighDb = 0.0f;      // High Shelf bei eqHighHz
        float ducking = 0.0f;       // 0..1: Hall weicht dem trockenen Signal
        float mix = 0.3f;           // 0..1, gleichleistend: Mitte = trocken und Hall je -3 dB
        float outputDb = 0.0f;

        // Decay-EQ: Nachhallzeit je Frequenz als Vielfaches von Decay (1 = gleich lang)
        float decayLowMul = 1.0f, decayLowHz = 250.0f;
        float decayHighMul = 1.0f, decayHighHz = 4000.0f;

        bool freeze = false;        // Fahne steht, nichts Neues kommt hinein
        float distance = 0.5f;      // 0 = nah (frühe Reflexionen stark, hell), 1 = fern (Fahne, Luftdämpfung)

        int roomType = 0;           // Halle (neutral), Platte, Raum, Kammer - zusätzlich zur Ära
        float lateDiffusion = 1.0f; // 0..1: wie stark sich die Leitungen in der Fahne mischen (1 = voll, dicht)

        float gate = 0.0f;          // 0 = aus; sonst schließt die Fahne nach dem Signal (Haltezeit ~2 s .. 30 ms)
        float shimmer = 0.0f;       // 0..1: Oktave hoch in der Rückkopplung
        bool shimmerFifth = false;  // zusätzlich Quinte hoch
        float drive = 0.0f;         // 0..1: Sättigung am Halleingang (leise Signale bleiben gleich laut)
    };

    static constexpr float gateThresholdDb = -45.0f, gateThresholdLin = 0.005623f;
    /** Haltezeit des Gates in s (nach dem letzten Signal über der Schwelle). */
    static float gateHoldSec (float gate) { return 0.03f + 1.97f * (1.0f - gate) * (1.0f - gate); }

    enum RoomType { hall = 0, plate, room, chamber, numRoomTypes };

    /** Raumtyp: Leitungslängen, Anteil früher Reflexionen, Dichte des Einschwingens (stetig, gleitet wie die Ära). */
    struct RoomCharacter { float sizeMul, earlyMul, density; };
    static const RoomCharacter& roomCharacter (int type);
    /** Namen und Beschreibungen sind Schlüssel ins Wörterbuch (Source/Strings.cpp), Anzeige über pb::tr. */
    static juce::String roomName (int type);

    static constexpr float eqLowHz = 200.0f, eqHighHz = 6000.0f;
    static constexpr float minDecayMul = 0.25f, maxDecayMul = 4.0f;
    static constexpr float freezeSec = 600.0f;   // Freeze = RT60 von 10 Minuten (praktisch stehend, bleibt stabil)

    /** Gain der Mischung (gleichleistend). */
    static float dryLaw (float mix);
    static float wetLaw (float mix);

    /** Nachhallzeit (RT60) bei einer Frequenz, wie der DSP sie einstellt - für Anzeige und Test. */
    static float rt60At (float hz, const Settings&, double sampleRate = 48000.0);

    /** Kennwerte einer Ära (alles stetig, damit Umschalten gleiten kann). */
    struct Character
    {
        float bwLowHz, bwHighHz;    // Bandbreite des Hallwegs
        float hfRatio;              // Höhen-Nachhall: RT60 bei Nyquist / RT60 tief (1 = gleich lang)
        float dispersion;           // 0..1 Federdispersion (Zirpen der Spirale)
        float density;              // Faktor auf die Diffusion
        float modMs, modHz;         // Modulationstiefe (bei 50 %) und -rate
        float grainHz;              // Abtastrate der Körnung (Sample & Hold)
        float bits;                 // Wortbreite der Körnung
        float grain;                // 0..1 Anteil der Körnung
        float drive;                // 0..1 Sättigung in der Schleife
        float early;                // Anteil der frühen, diffusen Reflexionen
    };

    static constexpr float maxPreDelayMs = 500.0f;
    static constexpr float maxSyncedPreDelayMs = 2000.0f;
    static constexpr int numLines = 8;

    static const Character& character (int era);
    static juce::String eraName (int era);
    static juce::String eraDescription (int era);

    /** Verhältnis RT60 hoch/tief aus Dämpfung (0..1) und Ära. */
    static float hfRatio (float damping, int era);
    static float hfRatio (float damping, const Character&);

    /** Koeffizient des Absorptionsfilters (1. Ordnung nach Jot) für eine Leitung mit Schleifenverstärkung g. */
    static float absorptionCoef (float g, float hfRatio);

    /** Pre-Delay als Notenwert: Index in syncNames (0 = frei), Ergebnis in ms. */
    static juce::StringArray syncNames();
    static float syncedPreDelayMs (int syncIndex, double bpm);

    /** Decay im Takt: Index in decaySyncNames (0 = frei), Ergebnis RT60 in s (auf 0,2 .. 20 s begrenzt).
        quartersPerBar = Viertel je Takt aus der Taktart des Hosts (4/4 -> 4, 3/4 -> 3, 6/8 -> 3). */
    static juce::StringArray decaySyncNames();
    static float syncedDecaySec (int syncIndex, double bpm, double quartersPerBar = 4.0);
    static constexpr float minDecaySec = 0.2f, maxDecaySec = 20.0f;

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();
    void process (juce::AudioBuffer<float>&, const Settings&);

private:
    struct Line
    {
        std::vector<float> data;
        int mask = 0;
        void allocate (int samples) { const int n = juce::nextPowerOfTwo (samples + 8); data.assign ((size_t) n, 0.0f); mask = n - 1; }
        void clear() { std::fill (data.begin(), data.end(), 0.0f); }
        float at (int pos) const { return data[(size_t) (pos & mask)]; }
        void write (int pos, float v) { data[(size_t) (pos & mask)] = v; }
        float read (int writePos, float delay) const
        {
            const int whole = (int) delay;
            const float f = delay - (float) whole;
            const float a = at (writePos - whole), b = at (writePos - whole - 1);
            return a + f * (b - a);
        }

        /** Allpass-Interpolation (Thiran 1. Ordnung): Betrag 1 bei allen Frequenzen - wichtig in der
            Rückkopplung, sonst dämpft die Interpolation bei jedem Umlauf die Höhen. */
        float readAllpass (int writePos, float delay, float& state) const
        {
            const int whole = (int) (delay - 0.5f);
            const float f = delay - (float) whole;            // 0,5 .. 1,5
            const float a = (1.0f - f) / (1.0f + f);
            const float y = a * at (writePos - whole) + at (writePos - whole - 1) - a * state;
            state = y;
            return y;
        }
    };

    struct Allpass
    {
        Line line;
        int delay = 1;
        float process (float x, int writePos, float g)
        {
            const float delayed = line.at (writePos - delay);
            const float v = x + g * delayed;
            line.write (writePos, v);
            return delayed - g * v;
        }
    };

    /** Zustandsvariablenfilter (TPT), 12 dB/Oktave; Koeffizienten pro Teilblock. */
    struct Svf
    {
        float s1 = 0.0f, s2 = 0.0f;
        void tick (float x, float g, float k, float& hp, float& lp)
        {
            hp = (x - (k + g) * s1 - s2) / (1.0f + g * (g + k));
            const float bp = g * hp + s1;
            s1 = g * hp + bp;
            lp = g * bp + s2;
            s2 = g * bp + lp;
        }
        /** Mit Bandpass-Ausgang (für Shelf/Glocke: y = m0 x + m1 bp + m2 lp). */
        float mixed (float x, float g, float k, float m0, float m1, float m2)
        {
            const float hp = (x - (k + g) * s1 - s2) / (1.0f + g * (g + k));
            const float bp = g * hp + s1;
            s1 = g * hp + bp;
            const float lp = g * bp + s2;
            s2 = g * bp + lp;
            return m0 * x + m1 * bp + m2 * lp;
        }
        float lowpass (float x, float g)  { float hp, lp; tick (x, g, butterworthK, hp, lp); return lp; }
        float highpass (float x, float g) { float hp, lp; tick (x, g, butterworthK, hp, lp); return hp; }
        void clear() { s1 = s2 = 0.0f; }
        static constexpr float butterworthK = 1.41421356f;
    };

    /** Tonhöhe hoch (Shimmer): zwei Leseköpfe mit Hann-Überblendung, die durch ein kurzes Fenster wandern. */
    struct PitchUp
    {
        Line buffer;
        float phase = 0.0f, window = 1.0f, step = 0.0f;   // step = (Verhältnis - 1) / Fensterlänge
        void prepare (double sr, float ratio)
        {
            window = (float) (0.06 * sr);
            buffer.allocate ((int) window + 8);
            step = (ratio - 1.0f) / window;
        }
        float process (float x, int writePos)
        {
            buffer.write (writePos, x);
            phase -= step;
            if (phase < 0.0f)
                phase += 1.0f;
            const float p2 = phase + 0.5f >= 1.0f ? phase - 0.5f : phase + 0.5f;
            const float w1 = std::sin (juce::MathConstants<float>::pi * phase);
            const float w2 = std::sin (juce::MathConstants<float>::pi * p2);
            return w1 * w1 * buffer.read (writePos, phase * window) + w2 * w2 * buffer.read (writePos, p2 * window);
        }
        void clear() { buffer.clear(); phase = 0.0f; }
    };

    static constexpr int numDispersion = 16, numDiffusers = 4;

    struct Channel
    {
        Line preDelay;
        Svf inHp, inLp, outLp, cutHp, cutLp, eqLow, eqMid, eqHigh;
        float air = 0.0f;                                   // Luftdämpfung (Distance)
        Svf shimHp, shimLp;                                 // Band vor dem Tonhöhen-Schieber
        PitchUp octave, fifth;
        std::array<float, numDispersion> disp {};          // Zustände der Allpass-Kette (1. Ordnung)
        std::array<Allpass, numDiffusers> diffusers;
        float hold = 0.0f;                                  // Körnung: gehaltener Wert
    };

    void updateCoefficients();
    float svfG (float hz) const;

    double sampleRate = 44100.0;
    int writePos = 0;
    bool firstBlock = true;

    std::array<Channel, 2> channels;
    std::array<Line, numLines> lines;
    std::array<float, numLines> lineDelay {}, damp {}, gains {}, absorb {}, lfoPhase {}, interp {};
    std::array<float, numLines> lowShelfZ {}, highShelfZ {}, lowRatio {}, highRatio {};   // Decay-EQ je Leitung
    float decayEqLowG = 0.0f, decayEqHighG = 0.0f;   // TPT-Einpol-Koeffizienten G = g / (1 + g)
    bool decayEqActive = false;

    // Post-EQ-Koeffizienten
    struct Band { float g = 0.0f, k = 1.41421356f, m0 = 1.0f, m1 = 0.0f, m2 = 0.0f; };
    Band bandLow, bandMid, bandHigh;
    bool postEqActive = false;
    float airG = 0.0f;
    float holdPhase = 0.0f, grainEnv = 0.0f, grainRelease = 0.0f;
    float gateEnv = 0.0f, gateEnvRelease = 0.0f, gateGain = 1.0f, gateAttack = 0.0f, gateRelease = 0.0f;
    int gateHold = 0;
    float gShimHp = 0.0f, gShimLp = 0.0f;
    float duckEnv = 0.0f, duckAttack = 0.0f, duckRelease = 0.0f;

    // Ära-Kennwerte und Größe, einpolig geglättet
    Character current {}, target {};
    float eraCoef = 0.0f, sizeCoef = 0.0f, sizeScale = 1.0f, sizeTarget = 1.0f;
    RoomCharacter roomCurrent { 1.0f, 1.0f, 1.0f }, roomTarget { 1.0f, 1.0f, 1.0f };
    float mixAmount = 1.0f;   // späte Diffusion: Anteil der Householder-Mischung

    // Koeffizienten (pro Teilblock aus den geglätteten Werten)
    float gInHp = 0.0f, gInLp = 0.0f, gOutLp = 0.0f, gCutHp = 0.0f, gCutLp = 0.0f, diffG = 0.0f;
    float dispA = 0.0f, modDepth = 0.0f, modInc = 0.0f, holdInc = 1.0f, quantStep = 0.0f, driveK = 0.0f;

    juce::SmoothedValue<float> preDelaySamples { 0.0f }, dryGain { 1.0f }, wetGain { 0.0f }, decay { 2.5f },
                               widthS { 1.0f }, duckS { 0.0f }, modS { 0.5f }, diffusionS { 0.75f }, dampingS { 0.35f },
                               lowCutS { 80.0f }, highCutS { 16000.0f }, eqLowS { 0.0f }, eqMidHzS { 1000.0f },
                               eqMidS { 0.0f }, eqHighS { 0.0f }, lowMulS { 1.0f }, lowHzS { 250.0f },
                               highMulS { 1.0f }, highHzS { 4000.0f }, freezeS { 0.0f }, distanceS { 0.5f },
                               lateDiffS { 1.0f }, gateOnS { 0.0f }, shimmerS { 0.0f }, fifthS { 0.0f }, driveS { 0.0f };
    float gateHoldTarget = 0.0f;
};
