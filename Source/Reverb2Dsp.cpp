#include "Reverb2Dsp.h"
#include <complex>

using namespace juce;

namespace
{
    // Grundlängen der 8 Leitungen in ms (teilerfremd verteilt, bei Größe 50 %)
    constexpr float lineMs[Reverb2Dsp::numLines] = { 29.7f, 35.3f, 41.9f, 46.3f, 53.1f, 59.3f, 65.7f, 72.9f };
    constexpr float diffuserMs[2][4] = { { 4.77f, 3.59f, 12.73f, 9.31f }, { 5.13f, 3.31f, 11.87f, 9.89f } };

    // Abgriffe für links/rechts (fast unkorreliert)
    constexpr float tapL[Reverb2Dsp::numLines] = { 1, -1, 1, 1, -1, 1, -1, 1 };
    // R orthogonal zu L (Summe der Produkte 0): Hall breit, aber nicht gegenphasig - monotauglich
    constexpr float tapR[Reverb2Dsp::numLines] = { 1, 1, 1, -1, 1, 1, -1, -1 };

    const Reverb2Dsp::RoomCharacter roomCharacters[Reverb2Dsp::numRoomTypes] = {
        /* Halle  */ { 1.00f, 1.00f, 1.00f },
        /* Platte */ { 0.70f, 0.35f, 1.35f },   // kurze dichte Wege, kaum einzelne Reflexionen
        /* Raum   */ { 0.40f, 2.30f, 0.80f },   // klein, deutliche frühe Reflexionen
        /* Kammer */ { 0.62f, 1.40f, 0.90f },
    };

    constexpr float maxSizeScale = 2.0f, maxModMs = 4.0f;
    constexpr int subBlock = 16;

    float sizeToScale (float size) { return 0.3f + 1.7f * std::pow (jlimit (0.0f, 1.0f, size), 1.3f); }

    //                         bwLow  bwHigh  hfRatio disp  dens  modMs modHz grainHz  bits  grain drive early
    const Reverb2Dsp::Character characters[Reverb2Dsp::numEras] = {
        /* 60er   */ { 120.0f,  4500.0f, 0.40f, 1.0f, 0.90f, 0.30f, 0.60f, 96000.0f, 24.0f, 0.0f, 0.60f, 0.35f },
        /* 70er   */ {  70.0f,  7500.0f, 0.60f, 0.0f, 1.00f, 0.12f, 0.40f, 96000.0f, 24.0f, 0.0f, 0.25f, 0.25f },
        /* 80er   */ {  50.0f, 10000.0f, 0.70f, 0.0f, 0.75f, 0.90f, 0.90f, 25000.0f, 12.0f, 1.0f, 0.00f, 0.20f },
        /* 90er   */ {  35.0f, 13500.0f, 0.80f, 0.0f, 0.85f, 0.50f, 0.70f, 32000.0f, 16.0f, 1.0f, 0.00f, 0.25f },
        /* 2000er */ {  25.0f, 17000.0f, 0.90f, 0.0f, 0.95f, 0.30f, 0.55f, 96000.0f, 24.0f, 0.0f, 0.00f, 0.30f },
        /* Modern */ {  20.0f, 21000.0f, 1.00f, 0.0f, 1.00f, 0.18f, 0.45f, 96000.0f, 24.0f, 0.0f, 0.00f, 0.30f },
    };

    template <typename F>
    void forEachField (Reverb2Dsp::Character& a, const Reverb2Dsp::Character& b, F&& f)
    {
        f (a.bwLowHz, b.bwLowHz);   f (a.bwHighHz, b.bwHighHz); f (a.hfRatio, b.hfRatio);
        f (a.dispersion, b.dispersion); f (a.density, b.density);
        f (a.modMs, b.modMs);       f (a.modHz, b.modHz);       f (a.grainHz, b.grainHz);
        f (a.bits, b.bits);         f (a.grain, b.grain);       f (a.drive, b.drive);   f (a.early, b.early);
    }
}

const Reverb2Dsp::Character& Reverb2Dsp::character (int era) { return characters[jlimit (0, numEras - 1, era)]; }

const Reverb2Dsp::RoomCharacter& Reverb2Dsp::roomCharacter (int type) { return roomCharacters[jlimit (0, numRoomTypes - 1, type)]; }

String Reverb2Dsp::roomName (int type)
{
    static const char* names[] = { "choice.room.hall", "choice.room.plate", "choice.room.room", "choice.room.chamber" };   // Schlüssel (Strings.cpp)
    return names[jlimit (0, numRoomTypes - 1, type)];
}

String Reverb2Dsp::eraName (int era)
{
    static const char* names[] = { "choice.era.60s", "choice.era.70s", "choice.era.80s", "choice.era.90s", "choice.era.2000s", "choice.era.modern" };   // Schlüssel (Strings.cpp)
    return names[jlimit (0, numEras - 1, era)];
}

String Reverb2Dsp::eraDescription (int era)
{
    static const char* text[] = { "era.desc.60s", "era.desc.70s", "era.desc.80s", "era.desc.90s", "era.desc.2000s", "era.desc.modern" };   // Schlüssel (Strings.cpp)
    return text[jlimit (0, numEras - 1, era)];
}

float Reverb2Dsp::dryLaw (float mix)
{
    mix = jlimit (0.0f, 1.0f, mix);
    return mix >= 1.0f ? 0.0f : std::cos (mix * MathConstants<float>::halfPi);
}

float Reverb2Dsp::wetLaw (float mix)
{
    mix = jlimit (0.0f, 1.0f, mix);
    return mix <= 0.0f ? 0.0f : std::sin (mix * MathConstants<float>::halfPi);
}

namespace
{
    /** Shelf-Verhältnis je Leitung: Gain bei tiefen/hohen Frequenzen relativ zur Mitte, damit dort RT60 * mul gilt. */
    float shelfRatio (float g, float mul) { return std::pow (jlimit (1.0e-6f, 1.0f, g), 1.0f / jlimit (0.05f, 8.0f, mul) - 1.0f); }

    /** Frequenzgang des TPT-Einpol-Tiefpasses (bilinear). */
    std::complex<double> onePoleLp (double hz, double fc, double fs)
    {
        const double g = std::tan (MathConstants<double>::pi * jmin (fc, 0.45 * fs) / fs);
        const auto z1 = std::polar (1.0, -MathConstants<double>::twoPi * hz / fs);
        return g * (1.0 + z1) / ((1.0 + g) - (1.0 - g) * z1);
    }
}

float Reverb2Dsp::rt60At (float hz, const Settings& s, double fs)
{
    if (s.freeze)
        return freezeSec;

    const double t = jlimit (0.1, 30.0, (double) s.decaySec);
    const double len = 50.5 * sizeToScale (s.size) * roomCharacter (s.roomType).sizeMul * fs / 1000.0;   // mittlere Leitungslänge
    const double g = std::pow (10.0, -3.0 * len / (t * fs));
    const double b = absorptionCoef ((float) g, hfRatio (s.damping, s.era));
    const double w = MathConstants<double>::twoPi * hz / fs;
    double mag = g * (1.0 - b) / std::sqrt (1.0 - 2.0 * b * std::cos (w) + b * b);

    const double rl = shelfRatio ((float) g, s.decayLowMul), rh = shelfRatio ((float) g, s.decayHighMul);
    mag *= std::abs (1.0 + (rl - 1.0) * onePoleLp (hz, s.decayLowHz, fs));
    mag *= std::abs (rh + (1.0 - rh) * onePoleLp (hz, s.decayHighHz, fs));

    const double dbPerPass = -20.0 * std::log10 (jmax (1.0e-12, mag));
    return (float) jmin ((double) freezeSec, 60.0 / jmax (1.0e-9, dbPerPass * fs / len));
}

float Reverb2Dsp::hfRatio (float damping, const Character& c)
{
    return jlimit (0.05f, 1.0f, (1.0f - 0.9f * jlimit (0.0f, 1.0f, damping)) * c.hfRatio);
}

float Reverb2Dsp::hfRatio (float damping, int era) { return hfRatio (damping, character (era)); }

float Reverb2Dsp::absorptionCoef (float g, float ratio)
{
    // Absorptionsfilter nach Jot: H(z) = g (1 - b) / (1 - b z^-1). Gleichstrom g; bei Nyquist g^(1/ratio),
    // also dort RT60 * ratio. (1 - b) / (1 + b) = g^(1/ratio - 1)
    const float r = std::pow (jlimit (1.0e-6f, 1.0f, g), 1.0f / jlimit (0.05f, 1.0f, ratio) - 1.0f);
    return jlimit (0.0f, 0.97f, (1.0f - r) / (1.0f + r));
}

StringArray Reverb2Dsp::syncNames()
{
    return { "choice.division.free", "1/64", "1/32", "1/16T", "1/16", "1/16.", "1/8T", "1/8", "1/8.", "1/4", "1/4.", "1/2" };
}

float Reverb2Dsp::syncedPreDelayMs (int index, double bpm)
{
    static const double beats[] = { 0.0, 1.0 / 16, 1.0 / 8, 1.0 / 6, 1.0 / 4, 3.0 / 8, 1.0 / 3, 1.0 / 2, 3.0 / 4, 1.0, 1.5, 2.0 };
    index = jlimit (0, (int) std::size (beats) - 1, index);
    bpm = bpm > 1.0 ? bpm : 120.0;
    return (float) jmin ((double) maxSyncedPreDelayMs, beats[index] * 60000.0 / bpm);
}

StringArray Reverb2Dsp::decaySyncNames()
{
    return { "choice.division.free", "1/8", "1/4", "1/2", "3/4", "choice.decaysync.1bar", "choice.decaysync.2bars",
             "choice.decaysync.3bars", "choice.decaysync.4bars", "choice.decaysync.8bars" };
}

float Reverb2Dsp::syncedDecaySec (int index, double bpm, double quartersPerBar)
{
    // Viertel (Notenwerte) bzw. Takte (dann mal Viertel je Takt)
    static const double quarters[] = { 0.0, 0.5, 1.0, 2.0, 3.0 };
    static const double bars[] = { 1.0, 2.0, 3.0, 4.0, 8.0 };
    index = jlimit (1, 9, index);
    bpm = bpm > 1.0 ? bpm : 120.0;
    quartersPerBar = quartersPerBar > 0.0 ? quartersPerBar : 4.0;
    const double q = index <= 4 ? quarters[index] : bars[index - 5] * quartersPerBar;
    return (float) jlimit ((double) minDecaySec, (double) maxDecaySec, q * 60.0 / bpm);
}

//==============================================================================
void Reverb2Dsp::prepare (double sr, int, int)
{
    sampleRate = sr;

    for (int i = 0; i < numLines; ++i)
        lines[(size_t) i].allocate ((int) std::ceil ((lineMs[i] * maxSizeScale + maxModMs + 1.0f) * sr / 1000.0));

    for (int c = 0; c < 2; ++c)
    {
        auto& ch = channels[(size_t) c];
        ch.preDelay.allocate ((int) std::ceil (maxSyncedPreDelayMs * sr / 1000.0) + 4);
        for (int d = 0; d < numDiffusers; ++d)
        {
            auto& ap = ch.diffusers[(size_t) d];
            ap.delay = jmax (1, (int) std::round (diffuserMs[c][d] * sr / 1000.0));
            ap.line.allocate (ap.delay + 1);
        }
    }

    for (auto* v : { &dryGain, &wetGain, &widthS, &duckS, &modS, &diffusionS, &dampingS })
        v->reset (sr, 0.03);
    for (auto* v : { &lowCutS, &highCutS, &eqLowS, &eqMidS, &eqHighS, &eqMidHzS, &lowMulS, &highMulS, &lowHzS, &highHzS,
                     &freezeS, &distanceS, &lateDiffS, &gateOnS, &shimmerS, &fifthS, &driveS })
        v->reset (sr, 0.05);
    decay.reset (sr, 0.1);
    preDelaySamples.reset (sr, 0.35);

    eraCoef = 1.0f - std::exp (-(float) subBlock / (0.06f * (float) sr));    // ~60 ms
    sizeCoef = 1.0f - std::exp (-(float) subBlock / (0.4f * (float) sr));    // ~400 ms
    duckAttack = 1.0f - std::exp (-1.0f / (0.005f * (float) sr));
    duckRelease = 1.0f - std::exp (-1.0f / (0.25f * (float) sr));
    grainRelease = std::exp (-1.0f / (0.1f * (float) sr));
    gateEnvRelease = std::exp (-1.0f / (0.01f * (float) sr));
    gateAttack = 1.0f - std::exp (-1.0f / (0.002f * (float) sr));
    gateRelease = 1.0f - std::exp (-1.0f / (0.05f * (float) sr));

    // Shimmer: Oktave (2:1) und Quinte (3:2), Band 300 Hz .. 7 kHz (nicht über fs/5, sonst spiegelt die Oktave)
    for (auto& ch : channels)
    {
        ch.octave.prepare (sr, 2.0f);
        ch.fifth.prepare (sr, 1.5f);
    }
    gShimHp = svfG (300.0f);
    gShimLp = svfG (jmin (7000.0f, 0.2f * (float) sr));

    reset();
}

void Reverb2Dsp::reset()
{
    for (auto& l : lines)
        l.clear();
    for (auto& ch : channels)
    {
        ch.preDelay.clear();
        for (auto* f : { &ch.inHp, &ch.inLp, &ch.outLp, &ch.cutHp, &ch.cutLp, &ch.eqLow, &ch.eqMid, &ch.eqHigh })
            f->clear();
        ch.air = 0.0f;
        ch.shimHp.clear();
        ch.shimLp.clear();
        ch.octave.clear();
        ch.fifth.clear();
        ch.disp.fill (0.0f);
        for (auto& ap : ch.diffusers)
            ap.line.clear();
        ch.hold = 0.0f;
    }
    damp.fill (0.0f);
    interp.fill (0.0f);
    lowShelfZ.fill (0.0f);
    highShelfZ.fill (0.0f);
    for (int i = 0; i < numLines; ++i)
        lfoPhase[(size_t) i] = MathConstants<float>::twoPi * (float) i / (float) numLines;
    holdPhase = 0.0f;
    grainEnv = 0.0f;
    duckEnv = 0.0f;
    gateEnv = 0.0f;
    gateGain = 1.0f;
    gateHold = 0;
    writePos = 0;
    firstBlock = true;
}

float Reverb2Dsp::svfG (float hz) const
{
    hz = jlimit (10.0f, 0.45f * (float) sampleRate, hz);
    return std::tan (MathConstants<float>::pi * hz / (float) sampleRate);
}

void Reverb2Dsp::updateCoefficients()
{
    const float fs = (float) sampleRate;

    gInHp = svfG (current.bwLowHz);
    gInLp = svfG (current.bwHighHz);
    gOutLp = gInLp;
    gCutHp = svfG (lowCutS.getCurrentValue());
    gCutLp = svfG (highCutS.getCurrentValue());

    const float ratio = hfRatio (dampingS.getCurrentValue(), current);

    diffG = 0.72f * jlimit (0.0f, 1.0f, diffusionS.getCurrentValue() * current.density * roomCurrent.density);
    mixAmount = jlimit (0.0f, 1.0f, lateDiffS.getCurrentValue());
    dispA = 0.72f;

    modDepth = jmin (maxModMs, modS.getCurrentValue() * 2.0f * current.modMs) * fs / 1000.0f;
    modInc = MathConstants<float>::twoPi * current.modHz / fs;

    holdInc = jmin (1.0f, current.grainHz / fs);
    // Wortbreite mit Gain-Ranging wie bei den frühen Digitalgeräten: der Wandler schaltet in 6-dB-Stufen
    // (bis 42 dB) mit dem Pegel mit, die Körnung bleibt also relativ zum Signal hörbar statt die Fahne abzuschneiden.
    const float exponent = jlimit (-7.0f, 0.0f, std::ceil (std::log2 (grainEnv + 1.0e-30f)));
    quantStep = std::pow (2.0f, exponent - (current.bits - 1.0f));
    driveK = 1.0f + 2.0f * current.drive;

    // Freeze blendet alle Verluste (Abklingen, Dämpfung, Decay-EQ) zu einer 10-Minuten-Fahne über
    const float fz = freezeS.getCurrentValue();
    const float t60 = jmax (0.05f, decay.getCurrentValue()) * fs;
    const float lowMul = lowMulS.getCurrentValue(), highMul = highMulS.getCurrentValue();
    decayEqActive = std::abs (lowMul - 1.0f) > 1.0e-4f || std::abs (highMul - 1.0f) > 1.0e-4f;

    for (int i = 0; i < numLines; ++i)
    {
        lineDelay[(size_t) i] = lineMs[i] * sizeScale * fs / 1000.0f;
        const float len = lineDelay[(size_t) i] + 0.5f * modDepth;
        const float g = std::pow (10.0f, -3.0f * len / t60);
        const float frozen = std::pow (10.0f, -3.0f * len / (freezeSec * fs));
        gains[(size_t) i] = g + fz * (frozen - g);
        absorb[(size_t) i] = absorptionCoef (g, ratio) * (1.0f - fz);
        lowRatio[(size_t) i] = 1.0f + (1.0f - fz) * (shelfRatio (g, lowMul) - 1.0f);
        highRatio[(size_t) i] = 1.0f + (1.0f - fz) * (shelfRatio (g, highMul) - 1.0f);
    }

    auto onePoleG = [fs] (float hz)
    {
        const float g = std::tan (MathConstants<float>::pi * jlimit (10.0f, 0.45f * fs, hz) / fs);
        return g / (1.0f + g);
    };
    decayEqLowG = onePoleG (lowHzS.getCurrentValue());
    decayEqHighG = onePoleG (highHzS.getCurrentValue());
    airG = onePoleG (3500.0f);

    // Post-EQ (Shelf/Glocke als Zustandsvariablenfilter, Formeln nach A. Simper)
    const float lowDb = eqLowS.getCurrentValue(), midDb = eqMidS.getCurrentValue(), highDb = eqHighS.getCurrentValue();
    postEqActive = std::abs (lowDb) > 0.01f || std::abs (midDb) > 0.01f || std::abs (highDb) > 0.01f;
    {
        const float a = std::pow (10.0f, lowDb / 40.0f);
        bandLow = { svfG (eqLowHz) / std::sqrt (a), Svf::butterworthK, 1.0f, Svf::butterworthK * (a - 1.0f), a * a - 1.0f };
    }
    {
        const float a = std::pow (10.0f, midDb / 40.0f), k = 1.0f / (0.9f * a);
        bandMid = { svfG (eqMidHzS.getCurrentValue()), k, 1.0f, k * (a * a - 1.0f), 0.0f };
    }
    {
        const float a = std::pow (10.0f, highDb / 40.0f);
        bandHigh = { svfG (eqHighHz) * std::sqrt (a), Svf::butterworthK, a * a, Svf::butterworthK * (1.0f - a) * a, 1.0f - a * a };
    }
}

void Reverb2Dsp::process (AudioBuffer<float>& buffer, const Settings& s)
{
    ScopedNoDenormals noDenormals;

    const int numChannels = jmin (2, buffer.getNumChannels());
    const int numSamples = buffer.getNumSamples();
    if (numChannels == 0 || numSamples == 0)
        return;

    const float fs = (float) sampleRate;
    const float outGain = Decibels::decibelsToGain (s.outputDb);
    const float mix = jlimit (0.0f, 1.0f, s.mix);

    target = character (s.era);
    roomTarget = roomCharacter (s.roomType);
    sizeTarget = sizeToScale (s.size);
    lateDiffS.setTargetValue (jlimit (0.0f, 1.0f, s.lateDiffusion));
    gateOnS.setTargetValue (s.gate > 0.0005f ? 1.0f : 0.0f);
    gateHoldTarget = gateHoldSec (jlimit (0.0f, 1.0f, s.gate)) * fs;
    shimmerS.setTargetValue (jlimit (0.0f, 1.0f, s.shimmer));
    fifthS.setTargetValue (s.shimmerFifth ? 1.0f : 0.0f);
    driveS.setTargetValue (jlimit (0.0f, 1.0f, s.drive));

    dryGain.setTargetValue (dryLaw (mix) * outGain);
    wetGain.setTargetValue (wetLaw (mix) * outGain);
    eqLowS.setTargetValue (jlimit (-18.0f, 18.0f, s.eqLowDb));
    eqMidS.setTargetValue (jlimit (-18.0f, 18.0f, s.eqMidDb));
    eqHighS.setTargetValue (jlimit (-18.0f, 18.0f, s.eqHighDb));
    eqMidHzS.setTargetValue (jlimit (100.0f, 10000.0f, s.eqMidHz));
    lowMulS.setTargetValue (jlimit (minDecayMul, maxDecayMul, s.decayLowMul));
    highMulS.setTargetValue (jlimit (minDecayMul, maxDecayMul, s.decayHighMul));
    lowHzS.setTargetValue (jlimit (50.0f, 2000.0f, s.decayLowHz));
    highHzS.setTargetValue (jlimit (1000.0f, 16000.0f, s.decayHighHz));
    freezeS.setTargetValue (s.freeze ? 1.0f : 0.0f);
    distanceS.setTargetValue (jlimit (0.0f, 1.0f, s.distance));
    decay.setTargetValue (jlimit (0.1f, 30.0f, s.decaySec));
    preDelaySamples.setTargetValue (jlimit (0.0f, maxSyncedPreDelayMs, s.preDelayMs) * fs / 1000.0f);
    widthS.setTargetValue (jlimit (0.0f, 1.5f, s.width));
    duckS.setTargetValue (jlimit (0.0f, 1.0f, s.ducking));
    modS.setTargetValue (jlimit (0.0f, 1.0f, s.modulation));
    diffusionS.setTargetValue (jlimit (0.0f, 1.0f, s.diffusion));
    dampingS.setTargetValue (jlimit (0.0f, 1.0f, s.damping));
    lowCutS.setTargetValue (jlimit (10.0f, 2000.0f, s.lowCutHz));
    highCutS.setTargetValue (jlimit (1000.0f, 22000.0f, s.highCutHz));

    if (firstBlock)
    {
        // Beim Laden sofort am Ziel - sonst gleitet z.B. das Pre-Delay von 0 hoch
        for (auto* v : { &preDelaySamples, &dryGain, &wetGain, &decay, &widthS, &duckS, &modS, &diffusionS,
                         &dampingS, &lowCutS, &highCutS, &eqLowS, &eqMidS, &eqHighS, &eqMidHzS, &lowMulS, &highMulS,
                         &lowHzS, &highHzS, &freezeS, &distanceS, &lateDiffS, &gateOnS, &shimmerS, &fifthS, &driveS })
            v->setCurrentAndTargetValue (v->getTargetValue());
        current = target;
        roomCurrent = roomTarget;
        sizeScale = sizeTarget * roomTarget.sizeMul;
        firstBlock = false;
    }

    auto* left = buffer.getWritePointer (0);
    auto* right = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;

    constexpr float inputGain = 0.6f, tapGain = 1.15f / 2.828427f, householder = 2.0f / (float) numLines;

    for (int start = 0; start < numSamples; start += subBlock)
    {
        const int n = jmin (subBlock, numSamples - start);

        // Ära und Größe gleiten (einpolig), dann Koeffizienten für diesen Teilblock
        forEachField (current, target, [this] (float& a, float b) { a += eraCoef * (b - a); });
        roomCurrent.sizeMul += eraCoef * (roomTarget.sizeMul - roomCurrent.sizeMul);
        roomCurrent.earlyMul += eraCoef * (roomTarget.earlyMul - roomCurrent.earlyMul);
        roomCurrent.density += eraCoef * (roomTarget.density - roomCurrent.density);
        sizeScale += sizeCoef * (sizeTarget * roomCurrent.sizeMul - sizeScale);
        for (auto* v : { &lowCutS, &highCutS, &dampingS, &diffusionS, &modS, &decay, &eqLowS, &eqMidS, &eqHighS,
                         &eqMidHzS, &lowMulS, &highMulS, &lowHzS, &highHzS, &lateDiffS })
        {
            v->skip (n - 1);
            v->getNextValue();
        }
        updateCoefficients();

        const float disp = current.dispersion, grain = current.grain;
        const float drive = current.drive * (1.0f - freezeS.getCurrentValue());
        const bool eqOn = decayEqActive, postOn = postEqActive;

        for (int k = start; k < start + n; ++k)
        {
            const float xL = left[k];
            const float xR = right != nullptr ? right[k] : xL;

            // Ducking: Hüllkurve des trockenen Signals (-40 dBFS .. -10 dBFS = 0 .. voll)
            const float e = jmax (std::abs (xL), std::abs (xR));
            duckEnv += (e > duckEnv ? duckAttack : duckRelease) * (e - duckEnv);
            const float duckGain = 1.0f - 0.94f * duckS.getNextValue() * jlimit (0.0f, 1.0f, (duckEnv - 0.01f) / 0.3f);

            // Gate: offen, solange das trockene Signal über -45 dBFS liegt, plus Haltezeit; dann schnell zu
            const float gateOn = gateOnS.getNextValue();
            if (gateOn > 0.0f)
            {
                gateEnv = e > gateEnv ? e : gateEnv * gateEnvRelease;
                if (gateEnv > gateThresholdLin)
                    gateHold = (int) gateHoldTarget;
                else if (gateHold > 0)
                    --gateHold;
                const float gateTarget = gateHold > 0 ? 1.0f : 0.0f;
                gateGain += (gateTarget > gateGain ? gateAttack : gateRelease) * (gateTarget - gateGain);
            }

            // Drive am Halleingang: tanh, für leise Signale Verstärkung 1
            const float driveAmount = driveS.getNextValue();
            const float inDriveK = 1.0f + 11.0f * driveAmount;

            // Pre-Delay, Bandbreite, Federdispersion, Diffusion - je Kanal
            const float pd = preDelaySamples.getNextValue();
            float in[2] = { xL, xR }, diffused[2];
            for (int c = 0; c < 2; ++c)
            {
                auto& ch = channels[(size_t) c];
                ch.preDelay.write (writePos, in[c]);
                float v = ch.preDelay.read (writePos, pd);
                if (driveAmount > 1.0e-4f)
                    v = std::tanh (inDriveK * v) / inDriveK;

                float hp, lp;
                ch.inHp.tick (v, gInHp, Svf::butterworthK, hp, lp);
                v = ch.inLp.lowpass (hp, gInLp);

                if (disp > 1.0e-4f)
                {
                    float d = v;
                    for (auto& z : ch.disp)
                    {
                        const float y = -dispA * d + z;
                        z = d + dispA * y;
                        d = y;
                    }
                    v += disp * (d - v);
                }

                for (auto& ap : ch.diffusers)
                    v = ap.process (v, writePos, diffG);

                diffused[c] = v;
            }

            // Feedback-Delay-Netz: lesen, dämpfen, sättigen, abklingen, Householder-Mischung
            std::array<float, numLines> v;
            float sum = 0.0f, wL = 0.0f, wR = 0.0f;
            for (int i = 0; i < numLines; ++i)
            {
                auto& ph = lfoPhase[(size_t) i];
                ph += modInc * (0.7f + 0.11f * (float) i);
                if (ph > MathConstants<float>::twoPi)
                    ph -= MathConstants<float>::twoPi;
                const float d = lineDelay[(size_t) i] + modDepth * 0.5f * (1.0f + std::sin (ph));

                float x = lines[(size_t) i].readAllpass (writePos, d, interp[(size_t) i]);
                auto& z = damp[(size_t) i];
                const float b = absorb[(size_t) i];
                z = (1.0f - b) * x + b * z;
                x = z;

                if (eqOn)
                {
                    // Decay-EQ: Low Shelf (unten RT60 * lowMul), High Shelf (oben RT60 * highMul), Einpol-TPT
                    auto& sl = lowShelfZ[(size_t) i];
                    const float vl = (x - sl) * decayEqLowG, lpl = vl + sl;
                    sl = lpl + vl;
                    x = lowRatio[(size_t) i] * lpl + (x - lpl);

                    auto& sh = highShelfZ[(size_t) i];
                    const float vh = (x - sh) * decayEqHighG, lph = vh + sh;
                    sh = lph + vh;
                    x = lph + highRatio[(size_t) i] * (x - lph);
                }

                if (drive > 1.0e-3f)
                    x += drive * (std::tanh (driveK * x) / driveK - x);

                x *= gains[(size_t) i];
                v[(size_t) i] = x;
                sum += x;
                wL += tapL[i] * x;
                wR += tapR[i] * x;
            }

            // Freeze: nichts Neues mehr in die Fahne, frühe Reflexionen aus
            const float open = 1.0f - freezeS.getNextValue();

            // Shimmer: Fahne bandbegrenzen, Oktave (und Quinte) hoch, weich begrenzt zurück in die Leitungen.
            // Jeder Umlauf hebt um eine Oktave; das Band oben (7 kHz) und die Dämpfung nehmen sie wieder heraus.
            float shim[2] = { 0.0f, 0.0f };
            const float shimAmount = shimmerS.getNextValue(), fifthAmount = fifthS.getNextValue();
            if (shimAmount > 1.0e-4f)
            {
                const float src[2] = { wL * tapGain, wR * tapGain };
                for (int c = 0; c < 2; ++c)
                {
                    auto& ch = channels[(size_t) c];
                    float hp, lp;
                    ch.shimHp.tick (src[c], gShimHp, Svf::butterworthK, hp, lp);
                    const float band = ch.shimLp.lowpass (hp, gShimLp);
                    float up = ch.octave.process (band, writePos);
                    if (fifthAmount > 1.0e-4f)
                        up = (1.0f - 0.4f * fifthAmount) * up + 0.6f * fifthAmount * ch.fifth.process (band, writePos);
                    shim[c] = open * std::tanh (0.55f * shimAmount * up);
                }
            }

            sum *= householder * mixAmount;
            for (int i = 0; i < numLines; ++i)
                lines[(size_t) i].write (writePos, v[(size_t) i] - sum + open * inputGain * diffused[i & 1] + shim[i & 1]);

            // Distance: nah = frühe Reflexionen lauter, fern = Fahne lauter und Luftdämpfung (bei 50 % neutral)
            const float dist = distanceS.getNextValue();
            const float earlyGain = current.early * roomCurrent.earlyMul * open * std::exp2 ((0.5f - dist) * 2.0f);
            const float lateGain = tapGain * std::exp2 (dist - 0.5f);
            const float airAmount = jmax (0.0f, (dist - 0.5f) * 2.0f);

            float wet[2] = { wL * lateGain + earlyGain * diffused[0], wR * lateGain + earlyGain * diffused[1] };
            if (airAmount > 1.0e-4f)
                for (int c = 0; c < 2; ++c)
                {
                    auto& z = channels[(size_t) c].air;
                    const float va = (wet[c] - z) * airG, lp = va + z;
                    z = lp + va;
                    wet[c] += airAmount * (lp - wet[c]);
                }

            // Körnung (80er/90er): Sample & Hold im alten Takt, Wortbreite abgeschnitten
            bool newHold = false;
            if (grain > 1.0e-4f)
            {
                const float level = jmax (std::abs (wet[0]), std::abs (wet[1]));
                grainEnv = level > grainEnv ? level : grainEnv * grainRelease;
                holdPhase += holdInc;
                if (holdPhase >= 1.0f)
                {
                    holdPhase -= 1.0f;
                    newHold = true;
                }
            }

            for (int c = 0; c < 2; ++c)
            {
                auto& ch = channels[(size_t) c];
                float w = wet[c];
                if (grain > 1.0e-4f)
                {
                    if (newHold)
                        ch.hold = quantStep * std::round (w / quantStep);
                    w += grain * (ch.hold - w);
                }
                w = ch.outLp.lowpass (w, gOutLp);
                float hp, lp;
                ch.cutHp.tick (w, gCutHp, Svf::butterworthK, hp, lp);
                w = ch.cutLp.lowpass (hp, gCutLp);
                if (postOn)
                {
                    w = ch.eqLow.mixed (w, bandLow.g, bandLow.k, bandLow.m0, bandLow.m1, bandLow.m2);
                    w = ch.eqMid.mixed (w, bandMid.g, bandMid.k, bandMid.m0, bandMid.m1, bandMid.m2);
                    w = ch.eqHigh.mixed (w, bandHigh.g, bandHigh.k, bandHigh.m0, bandHigh.m1, bandHigh.m2);
                }
                wet[c] = w;
            }

            // Breite (Mitte/Seite), Ducking, Mischung
            const float width = widthS.getNextValue();
            const float mid = 0.5f * (wet[0] + wet[1]), side = 0.5f * (wet[0] - wet[1]) * width;
            // Gate gilt nicht im Freeze (dort soll die Fahne ja stehen)
            const float gate = 1.0f - gateOn * open * (1.0f - gateGain);
            const float wg = wetGain.getNextValue() * duckGain * gate, dg = dryGain.getNextValue();

            if (right != nullptr)
            {
                left[k] = dg * xL + wg * (mid + side);
                right[k] = dg * xR + wg * (mid - side);
            }
            else
            {
                left[k] = dg * xL + wg * 1.41421356f * mid;
            }

            ++writePos;
        }
    }

    writePos &= 0x3fffffff;   // bleibt positiv; alle Masken sind kleiner
}
