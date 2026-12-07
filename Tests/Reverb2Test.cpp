// Messprogramm für FH Reverb 2 - läuft im Release-CI, Release nur wenn alles grün ist.
#include "Reverb2Dsp.h"
#include "PbTest.h"
#include <memory>

using namespace pbtest;
using S = Reverb2Dsp::Settings;

namespace
{
    std::unique_ptr<Reverb2Dsp> make (double sr, int channels = 2)
    {
        auto d = std::make_unique<Reverb2Dsp>();
        d->prepare (sr, 512, channels);
        return d;
    }

    /** In Blöcken verarbeiten (wie ein Host). */
    void run (Reverb2Dsp& dsp, Buffer& b, const S& s, int block = 512)
    {
        for (int start = 0; start < b.getNumSamples(); start += block)
        {
            const int n = juce::jmin (block, b.getNumSamples() - start);
            Buffer view (b.getArrayOfWritePointers(), b.getNumChannels(), start, n);
            dsp.process (view, s);
        }
    }

    S wetOnly (int era)
    {
        S s;
        s.era = era;
        s.mix = 1.0f;          // nur Hall
        s.preDelayMs = 0.0f;
        s.lowCutHz = 10.0f;
        s.highCutHz = 22000.0f;
        return s;
    }

    /** RT60 der tiefen/mittleren Frequenzen (unter 1,5 kHz, das verspricht Decay) aus der
        Schroeder-Rückwärtsintegration (T20: -5 .. -25 dB, mal 3). */
    float measureRt60 (Buffer b, double sr)
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int pass = 0; pass < 2; ++pass)
            {
                juce::IIRFilter lp;
                lp.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, 1500.0));
                lp.processSamples (b.getWritePointer (ch), b.getNumSamples());
            }
        const int n = b.getNumSamples();
        std::vector<double> edc ((size_t) n + 1, 0.0);
        for (int i = n - 1; i >= 0; --i)
        {
            double e = 0.0;
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                e += (double) b.getSample (ch, i) * b.getSample (ch, i);
            edc[(size_t) i] = edc[(size_t) i + 1] + e;
        }
        const double total = edc[0];
        int t5 = -1, t25 = -1;
        for (int i = 0; i < n; ++i)
        {
            const double db = 10.0 * std::log10 (juce::jmax (1.0e-30, edc[(size_t) i] / total));
            if (t5 < 0 && db <= -5.0)  t5 = i;
            if (t25 < 0 && db <= -25.0) { t25 = i; break; }
        }
        if (t5 < 0 || t25 < 0)
            return -1.0f;
        return (float) (3.0 * (t25 - t5) / sr);
    }

    float impulseRt60 (int era, float decay, double sr, float damping = 0.0f, float size = 0.5f)
    {
        auto dsp = make (sr);
        auto s = wetOnly (era);
        s.decaySec = decay;
        s.damping = damping;
        s.size = size;
        auto b = silence (decay * 1.6 + 0.5, sr);
        for (int ch = 0; ch < 2; ++ch)
            b.setSample (ch, 0, 0.5f);
        run (*dsp, b, s);
        return measureRt60 (b, sr);
    }

    /** Hallpegel (dB RMS beider Kanäle) eines stetigen Sinus, gemessen nach dem Einschwingen. */
    float toneLevel (int era, double hz, double sr, float modulation = 0.5f)
    {
        auto dsp = make (sr);
        auto s = wetOnly (era);
        s.decaySec = 1.5f;
        s.damping = 0.0f;
        s.modulation = modulation;
        auto b = sine (hz, 2.0, sr, 0.25f);
        run (*dsp, b, s);
        const int from = (int) (1.4 * sr), len = (int) (0.6 * sr);
        return toDb (0.5f * (rms (b, from, len, 0) + rms (b, from, len, 1)));
    }

    /** Anteil der Energie, die genau auf der Sinusfrequenz bleibt (1 = rein, kleiner = mehr Modulation). */
    float purity (int era, float modulation, double sr, float decay = 3.0f)
    {
        auto dsp = make (sr);
        auto s = wetOnly (era);
        s.decaySec = decay;
        s.modulation = modulation;
        auto b = sine (1000.0, 4.0, sr, 0.25f);
        run (*dsp, b, s);
        const int from = (int) (2.0 * sr), len = (int) (2.0 * sr);
        const float tone = magnitudeAt (b, 1000.0, sr, 0, from, len) / std::sqrt (2.0f);
        return tone / juce::jmax (1.0e-9f, rms (b, from, len, 0));
    }

    /** RT60 in einem Frequenzband (je zweimal Hoch- und Tiefpass 2. Ordnung, dann Schroeder T20). */
    float bandRt60 (Buffer b, double sr, double lo, double hi)
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int pass = 0; pass < 2; ++pass)
            {
                juce::IIRFilter hp, lp;
                hp.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, lo));
                lp.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, hi));
                hp.processSamples (b.getWritePointer (ch), b.getNumSamples());
                lp.processSamples (b.getWritePointer (ch), b.getNumSamples());
            }
        const int n = b.getNumSamples();
        std::vector<double> edc ((size_t) n + 1, 0.0);
        for (int i = n - 1; i >= 0; --i)
        {
            double e = 0.0;
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                e += (double) b.getSample (ch, i) * b.getSample (ch, i);
            edc[(size_t) i] = edc[(size_t) i + 1] + e;
        }
        int t5 = -1, t25 = -1;
        for (int i = 0; i < n; ++i)
        {
            const double db = 10.0 * std::log10 (juce::jmax (1.0e-30, edc[(size_t) i] / edc[0]));
            if (t5 < 0 && db <= -5.0)  t5 = i;
            if (t25 < 0 && db <= -25.0) { t25 = i; break; }
        }
        return t5 < 0 || t25 < 0 ? -1.0f : (float) (3.0 * (t25 - t5) / sr);
    }

    Buffer impulseResponse (const S& s, double seconds, double sr)
    {
        auto dsp = make (sr);
        auto b = silence (seconds, sr);
        for (int ch = 0; ch < 2; ++ch)
            b.setSample (ch, 0, 0.5f);
        run (*dsp, b, s);
        return b;
    }

    bool identical (const Buffer& a, const Buffer& b)
    {
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
                if (a.getSample (ch, i) != b.getSample (ch, i))
                    return false;
        return true;
    }

    float onsetIndex (const Buffer& b, float threshold = 1.0e-5f)
    {
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > threshold)
                return (float) i;
        return -1.0f;
    }
}

int main()
{
    Report r ("FH Reverb 2");
    constexpr double sr = 48000.0;

    //--- Stille, Latenz, trockener Weg ------------------------------------------------
    for (int era = 0; era < Reverb2Dsp::numEras; ++era)
    {
        auto dsp = make (sr);
        auto x = silence (1.0, sr);
        S s;
        s.era = era;
        s.mix = 1.0f;
        run (*dsp, x, s);
        r.check (peak (x) == 0.0f, "Stille bleibt still (" + Reverb2Dsp::eraName (era) + ")");
    }

    {
        auto dsp = make (sr);
        auto x = noise (0.5, sr, 0.5f);
        auto ref = x;
        S s;
        s.mix = 0.0f;
        run (*dsp, x, s);
        float diff = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < x.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (x.getSample (ch, i) - ref.getSample (ch, i)));
        r.check (diff < 1.0e-6f, "Mix 0 %: Ausgang = Eingang, Latenz 0 (Abweichung " + fmt (diff, 7) + ")");
    }

    //--- RT60 folgt Decay ---------------------------------------------------------------
    for (float decay : { 0.5f, 1.0f, 2.5f, 6.0f, 12.0f })
    {
        const float t = impulseRt60 (Reverb2Dsp::modern, decay, sr);
        r.check (near (t, decay, decay * 0.1f), "RT60 Modern: Decay " + fmt (decay, 1) + " s -> gemessen " + fmt (t, 2) + " s");
    }
    for (double rate : { 44100.0, 96000.0 })
    {
        const float t = impulseRt60 (Reverb2Dsp::modern, 2.5f, rate);
        r.check (near (t, 2.5f, 0.25f), "RT60 bei " + fmt ((float) rate / 1000.0f, 1) + " kHz: " + fmt (t, 2) + " s (soll 2,5)");
    }
    for (float size : { 0.0f, 1.0f })
    {
        const float t = impulseRt60 (Reverb2Dsp::modern, 2.5f, sr, 0.0f, size);
        r.check (near (t, 2.5f, 0.25f), "RT60 unabhängig von der Größe (" + fmt (size * 100.0f, 0) + " %): " + fmt (t, 2) + " s");
    }
    for (int era = 0; era < Reverb2Dsp::numEras; ++era)
    {
        const float t = impulseRt60 (era, 3.0f, sr, 0.3f);
        r.check (near (t, 3.0f, 0.45f), "RT60 " + Reverb2Dsp::eraName (era) + " (Dämpfung 30 %): " + fmt (t, 2) + " s (soll 3,0)");
    }

    //--- Pre-Delay ----------------------------------------------------------------------
    for (float ms : { 0.0f, 35.0f, 120.0f, 480.0f })
    {
        auto dsp = make (sr);
        auto s = wetOnly (Reverb2Dsp::modern);
        s.preDelayMs = ms;
        auto b = silence (0.8, sr);
        for (int ch = 0; ch < 2; ++ch)
            b.setSample (ch, 100, 0.5f);
        run (*dsp, b, s);
        const float onset = onsetIndex (b) - 100.0f, want = ms * (float) sr / 1000.0f;
        r.check (near (onset, want, 1.0f), "Pre-Delay " + fmt (ms, 0) + " ms: Hall beginnt nach " + fmt (onset * 1000.0f / (float) sr, 2) + " ms");
    }
    {
        const float ms = Reverb2Dsp::syncedPreDelayMs (7, 120.0);   // 1/8 bei 120 BPM
        r.check (near (ms, 250.0f, 0.01f), "Tempo-Sync: 1/8 bei 120 BPM = " + fmt (ms, 1) + " ms");
        const float t = Reverb2Dsp::syncedPreDelayMs (6, 90.0);     // 1/8T bei 90 BPM = 222,2 ms
        r.check (near (t, 222.22f, 0.05f), "Tempo-Sync: 1/8T bei 90 BPM = " + fmt (t, 1) + " ms");
        r.check (Reverb2Dsp::syncedPreDelayMs (11, 30.0) <= Reverb2Dsp::maxSyncedPreDelayMs, "Tempo-Sync begrenzt auf 2 s");

        auto dsp = make (sr);
        auto s = wetOnly (Reverb2Dsp::modern);
        s.preDelayMs = ms;
        auto b = silence (0.6, sr);
        for (int ch = 0; ch < 2; ++ch)
            b.setSample (ch, 0, 0.5f);
        run (*dsp, b, s);
        r.check (near (onsetIndex (b), 12000.0f, 1.0f), "Tempo-Sync 1/8: Hall beginnt bei Sample " + fmt (onsetIndex (b), 0) + " (soll 12000)");
    }

    //--- Jahrzehnte unterscheiden sich messbar ----------------------------------------------
    {
        float previous = -1000.0f;
        bool rising = true;
        juce::String text;
        for (int era = 0; era < Reverb2Dsp::numEras; ++era)
        {
            const float tilt = toneLevel (era, 12000.0, sr) - toneLevel (era, 1000.0, sr);
            text << Reverb2Dsp::eraName (era) << " " << fmt (tilt, 1) << "  ";
            rising = rising && tilt > previous + 0.5f;
            previous = tilt;
        }
        r.check (rising, "Bandbreite steigt von 60er bis Modern (12 kHz gegen 1 kHz, dB): " + text);
    }
    {
        const float h60 = toneLevel (Reverb2Dsp::sixties, 9000.0, sr) - toneLevel (Reverb2Dsp::sixties, 1000.0, sr);
        const float hMod = toneLevel (Reverb2Dsp::modern, 9000.0, sr) - toneLevel (Reverb2Dsp::modern, 1000.0, sr);
        r.check (hMod - h60 > 20.0f, "60er gegen Modern bei 9 kHz: " + fmt (hMod - h60, 1) + " dB dunkler (> 20)");

        const float l60 = toneLevel (Reverb2Dsp::sixties, 70.0, sr) - toneLevel (Reverb2Dsp::sixties, 1000.0, sr);
        const float lMod = toneLevel (Reverb2Dsp::modern, 70.0, sr) - toneLevel (Reverb2Dsp::modern, 1000.0, sr);
        r.check (lMod - l60 > 6.0f, "60er gegen Modern bei 70 Hz: " + fmt (lMod - l60, 1) + " dB weniger Bass (> 6)");
    }
    {
        const float p80 = purity (Reverb2Dsp::eighties, 0.5f, sr), pMod = purity (Reverb2Dsp::modern, 0.5f, sr);
        const float pStill = purity (Reverb2Dsp::modern, 0.0f, sr);
        r.check (p80 < pMod * 0.8f, "80er moduliert stärker als Modern (Reinheit " + fmt (p80, 3) + " gegen " + fmt (pMod, 3) + ")");
        r.check (pStill > pMod, "Modulation 0 %: Ton bleibt reiner (" + fmt (pStill, 3) + " gegen " + fmt (pMod, 3) + ")");
    }
    {
        // Digitale Körnung (Sample & Hold im alten Takt + Wortbreite): ohne Modulation bleibt bei Modern nur der Ton,
        // 80er/90er erzeugen Fremdanteile (Spiegelfrequenzen, Rundungsrauschen)
        auto residualDb = [&] (int era) { return toDb (std::sqrt (juce::jmax (1.0e-12f, 1.0f - std::pow (purity (era, 0.0f, sr, 0.8f), 2.0f)))); };
        const float r80 = residualDb (Reverb2Dsp::eighties), r90 = residualDb (Reverb2Dsp::nineties), rMod = residualDb (Reverb2Dsp::modern);
        r.check (r80 > rMod + 20.0f && r90 > rMod + 20.0f,
                 "Digitale Körnung (Fremdanteil neben 1 kHz): 80er " + fmt (r80, 1) + " dB, 90er " + fmt (r90, 1) + " dB, Modern " + fmt (rMod, 1) + " dB");
    }

    //--- Hall klingt ab, keine NaN --------------------------------------------------------
    for (int era = 0; era < Reverb2Dsp::numEras; ++era)
    {
        auto dsp = make (sr);
        auto s = wetOnly (era);
        s.decaySec = 2.0f;
        auto b = noise (0.5, sr, 0.5f);
        b.setSize (2, (int) (9.0 * sr), true, true);
        run (*dsp, b, s);
        const float level = peakDb (b, (int) (8.5 * sr), (int) (0.5 * sr));
        r.check (level < -100.0f, "Hall klingt ab (" + Reverb2Dsp::eraName (era) + "): nach 8 s " + fmt (level, 0) + " dBFS");
    }
    {
        bool finite = true;
        float maxPeak = 0.0f;
        for (int era = 0; era < Reverb2Dsp::numEras; ++era)
        {
            auto dsp = make (sr);
            S s;
            s.era = era;
            s.mix = 1.0f;
            s.decaySec = 20.0f;
            s.size = 1.0f;
            s.modulation = 1.0f;
            s.diffusion = 1.0f;
            s.damping = 0.0f;
            s.width = 1.5f;
            s.lowCutHz = 10.0f;
            s.highCutHz = 22000.0f;
            auto b = noise (4.0, sr, 1.0f, 2, era + 3);
            b.applyGain (4.0f);
            run (*dsp, b, s);
            finite = finite && allFinite (b);
            maxPeak = juce::jmax (maxPeak, peak (b));
        }
        r.check (finite && maxPeak < 100.0f, "Extremwerte (20 s, Größe 100 %, +12 dB Rauschen): keine NaN, Spitze " + fmt (toDb (maxPeak), 1) + " dBFS");
    }

    //--- ohne Knackser: Ära umschalten, Regler springen -----------------------------------
    {
        auto sweep = [&] (bool change, bool jumpOthers, int startEra)
        {
            auto dsp = make (sr);
            S s;
            s.mix = 0.5f;
            s.decaySec = 2.0f;
            auto b = sine (220.0, 6.0, sr, 0.5f);
            float worst = 0.0f;
            const int block = 256;
            int era = startEra;
            for (int start = 0, count = 0; start < b.getNumSamples(); start += block, ++count)
            {
                if (count % 47 == 0)
                {
                    era = (era + (change ? 1 : 0)) % Reverb2Dsp::numEras;
                    if (jumpOthers)
                    {
                        s.size = (count / 47) % 2 == 0 ? 0.2f : 0.9f;
                        s.preDelayMs = (count / 47) % 2 == 0 ? 10.0f : 150.0f;
                        s.decaySec = (count / 47) % 2 == 0 ? 1.0f : 8.0f;
                    }
                }
                s.era = era;
                Buffer view (b.getArrayOfWritePointers(), 2, start, juce::jmin (block, b.getNumSamples() - start));
                dsp->process (view, s);
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                Buffer v (b.getArrayOfWritePointers(), 2, (int) (0.5 * sr), b.getNumSamples() - (int) (0.5 * sr));
                worst = juce::jmax (worst, maxStep (v, ch));
            }
            return worst;
        };
        float steady = 0.0f;   // Bezug: steilste Flanke, die eine Ära ohne Umschalten schon hat
        for (int era = 0; era < Reverb2Dsp::numEras; ++era)
            steady = juce::jmax (steady, sweep (false, false, era));
        const float switching = sweep (true, false, 0), jumps = sweep (false, true, Reverb2Dsp::modern);
        r.check (switching < steady * 1.5f, "Ära umschalten ohne Knackser: größter Sprung " + fmt (switching, 4) + " (ohne Umschalten " + fmt (steady, 4) + ")");
        // Größe und Pre-Delay gleiten (Tonhöhe wandert kurz wie bei einem Bandecho) - kein Sprung, aber steilere Flanken
        r.check (jumps < steady * 3.0f, "Größe/Pre-Delay/Decay springen ohne Knackser: größter Sprung " + fmt (jumps, 4));
    }

    //--- EQ, Breite, Ducking, Mono --------------------------------------------------------
    {
        auto level = [&] (float highCut, float lowCut, double hz)
        {
            auto dsp = make (sr);
            auto s = wetOnly (Reverb2Dsp::modern);
            s.highCutHz = highCut;
            s.lowCutHz = lowCut;
            s.damping = 0.0f;
            auto b = sine (hz, 1.5, sr, 0.25f);
            run (*dsp, b, s);
            return rmsDb (b, (int) sr, (int) (0.5 * sr));
        };
        const float hc = level (22000.0f, 10.0f, 8000.0) - level (2000.0f, 10.0f, 8000.0);
        r.check (hc > 15.0f, "High Cut 2 kHz: 8 kHz um " + fmt (hc, 1) + " dB leiser (> 15)");
        const float lc = level (22000.0f, 10.0f, 60.0) - level (22000.0f, 400.0f, 60.0);
        r.check (lc > 15.0f, "Low Cut 400 Hz: 60 Hz um " + fmt (lc, 1) + " dB leiser (> 15)");
    }
    {
        auto dsp = make (sr);
        auto s = wetOnly (Reverb2Dsp::modern);
        s.width = 0.0f;
        auto b = noise (1.0, sr, 0.5f);
        run (*dsp, b, s);
        float diff = 0.0f;
        for (int i = 0; i < b.getNumSamples(); ++i)
            diff = juce::jmax (diff, std::abs (b.getSample (0, i) - b.getSample (1, i)));
        r.check (diff < 1.0e-6f, "Breite 0 %: Hall ist mono");

        auto corr = [&] (float width)
        {
            auto d2 = make (sr);
            auto s2 = wetOnly (Reverb2Dsp::modern);
            s2.width = width;
            auto x = noise (2.0, sr, 0.5f, 2, 9);
            for (int i = 0; i < x.getNumSamples(); ++i)
                x.setSample (1, i, x.getSample (0, i));   // mono hinein
            run (*d2, x, s2);
            double lr = 0, ll = 0, rr = 0;
            for (int i = (int) sr; i < x.getNumSamples(); ++i)
            {
                const double a = x.getSample (0, i), c = x.getSample (1, i);
                lr += a * c; ll += a * a; rr += c * c;
            }
            return (float) (lr / std::sqrt (ll * rr + 1e-30));
        };
        const float c100 = corr (1.0f);
        r.check (c100 < 0.5f, "Breite 100 %: Mono hinein, Hall breit (Korrelation " + fmt (c100, 2) + ")");
    }
    {
        auto duckRun = [&] (float ducking, float& during, float& after)
        {
            auto dsp = make (sr);
            auto s = wetOnly (Reverb2Dsp::modern);
            s.decaySec = 3.0f;
            s.ducking = ducking;
            s.mix = 0.5f;   // trocken und Hall voll
            auto b = noise (1.0, sr, 0.5f);
            auto dry = b;
            b.setSize (2, (int) (2.0 * sr), true, true);
            run (*dsp, b, s);
            for (int i = 0; i < dry.getNumSamples(); ++i)
                for (int ch = 0; ch < 2; ++ch)
                    b.setSample (ch, i, b.getSample (ch, i) - Reverb2Dsp::dryLaw (0.5f) * dry.getSample (ch, i));   // nur Hall
            during = rmsDb (b, (int) (0.5 * sr), (int) (0.4 * sr));
            after = rmsDb (b, (int) (1.5 * sr), (int) (0.3 * sr));
        };
        float d0, a0, d1, a1;
        duckRun (0.0f, d0, a0);
        duckRun (1.0f, d1, a1);
        r.check (d0 - d1 > 15.0f, "Ducking 100 %: Hall unter dem Signal " + fmt (d0 - d1, 1) + " dB leiser (> 15)");
        r.check (a0 - a1 < 3.0f, "Ducking: nach dem Signal kommt der Hall zurück (Unterschied " + fmt (a0 - a1, 1) + " dB)");
    }
    {
        auto dsp = make (sr, 1);
        auto b = noise (0.5, sr, 0.5f, 1);
        b.setSize (1, (int) (1.5 * sr), true, true);
        S s;
        s.mix = 1.0f;
        run (*dsp, b, s);
        r.check (allFinite (b) && rms (b, (int) (0.8 * sr), (int) (0.3 * sr)) > 1.0e-4f, "Mono: Hall läuft, keine ungültigen Werte");
    }
    {
        // Hallpegel: stetiges Rauschen, Decay 2,5 s, Mix 100 % - etwa auf Eingangshöhe
        auto dsp = make (sr);
        auto s = wetOnly (Reverb2Dsp::modern);
        auto b = noise (3.0, sr, 0.25f);
        const float in = rmsDb (b);
        run (*dsp, b, s);
        const float out = rmsDb (b, (int) (2.0 * sr), (int) sr);
        r.check (near (out - in, 0.0f, 6.0f), "Hallpegel (Rauschen, Decay 2,5 s): " + fmt (out - in, 1) + " dB zum Eingang (± 6)");
    }

    //=== 1.1 ===========================================================================
    //--- Pegel: Mischung gleichleistend, 0 dBFS hebt nicht an --------------------------------
    {
        r.check (near (toDb (Reverb2Dsp::dryLaw (0.5f)), -3.01f, 0.05f) && near (toDb (Reverb2Dsp::wetLaw (0.5f)), -3.01f, 0.05f),
                 "Mix 50 %: trocken und Hall je -3 dB (gleichleistend)");

        // Ein stetiger Sinus addiert sich mit seinem eigenen Hall: je Frequenz Stehwellen-Spitzen/-Täler (bei jedem Hall).
        // Geprüft wird der Mittelwert über 12 Frequenzen (Leistung); die einzelnen Werte stehen im Bericht.
        float worst = -100.0f, lowest = 100.0f;
        double power = 0.0;
        int count = 0;
        juce::String text;
        for (double hz : { 125.0, 177.0, 250.0, 354.0, 500.0, 707.0, 1000.0, 1414.0, 2000.0, 2828.0, 4000.0, 5657.0 })
        {
            auto dsp = make (sr);
            S s;   // Standard: 80er, Mix 30 %
            s.era = Reverb2Dsp::eighties;
            auto b = sine (hz, 3.0, sr, 1.0f);
            const float in = rmsDb (b, (int) (2.0 * sr), (int) sr);
            run (*dsp, b, s);
            const float change = rmsDb (b, (int) (2.0 * sr), (int) sr) - in;
            worst = juce::jmax (worst, change);
            lowest = juce::jmin (lowest, change);
            power += std::pow (10.0, change / 10.0);
            ++count;
            text << fmt ((float) hz, 0) << " " << fmt (change, 1) << "  ";
        }
        const float average = (float) (10.0 * std::log10 (power / count));
        r.check (near (average, 0.0f, 1.0f) && worst < 3.0f,
                 "Sinus 0 dBFS, Standard (Mix 30 %): im Mittel " + fmt (average, 2) + " dB (± 1), größte Spitze " + fmt (worst, 1)
                     + " dB (< 3) - je Hz: " + text);

        auto dsp = make (sr);
        S s;
        auto b = noise (3.0, sr, 0.25f);
        const float in = rmsDb (b, (int) (2.0 * sr), (int) sr);
        run (*dsp, b, s);
        const float change = rmsDb (b, (int) (2.0 * sr), (int) sr) - in;
        r.check (near (change, 0.0f, 1.0f), "Rauschen, Standard (Mix 30 %): Pegeländerung " + fmt (change, 2) + " dB (± 1)");
    }

    //--- Alte Projekte: neue Regler auf Standard ändern nichts ------------------------------
    {
        S a;
        a.era = Reverb2Dsp::seventies;
        a.mix = 0.6f;
        S b = a;
        b.eqMidHz = 3300.0f;        // Glocke bei 0 dB: Frequenz egal
        b.decayLowHz = 90.0f;       // Decay-EQ bei 1x: Frequenz egal
        b.decayHighHz = 9000.0f;
        auto x1 = noise (1.5, sr, 0.3f), x2 = x1;
        auto d1 = make (sr), d2 = make (sr);
        run (*d1, x1, a);
        run (*d2, x2, b);
        r.check (identical (x1, x2), "Neue Regler neutral (Post-EQ 0 dB, Decay-EQ 1x, Distance 50 %): Ausgang bitgleich");
    }

    //--- Decay-EQ: Nachhallzeit je Frequenz -----------------------------------------------
    {
        auto base = wetOnly (Reverb2Dsp::modern);
        base.decaySec = 2.0f;
        base.damping = 0.0f;
        base.diffusion = 1.0f;

        auto lowLong = base;
        lowLong.decayLowMul = 2.0f;
        lowLong.decayLowHz = 300.0f;
        auto irBase = impulseResponse (base, 7.0, sr), irLow = impulseResponse (lowLong, 7.0, sr);
        const float tLow = bandRt60 (irLow, sr, 40.0, 110.0), tLowBase = bandRt60 (irBase, sr, 40.0, 110.0);
        const float tMid = bandRt60 (irLow, sr, 1500.0, 2500.0);
        r.check (near (tLow, 4.0f, 0.5f), "Decay-EQ tief 2x ab 300 Hz: 40-110 Hz " + fmt (tLowBase, 2) + " s -> " + fmt (tLow, 2) + " s (soll 4,0)");
        r.check (near (tMid, 2.0f, 0.3f), "Decay-EQ tief: 1,5-2,5 kHz bleibt " + fmt (tMid, 2) + " s (soll 2,0)");
        r.check (near (Reverb2Dsp::rt60At (70.0f, lowLong), tLow, tLow * 0.15f),
                 "Anzeige-Kurve stimmt: berechnet " + fmt (Reverb2Dsp::rt60At (70.0f, lowLong), 2) + " s bei 70 Hz");

        auto highShort = base;
        highShort.decayHighMul = 0.4f;
        highShort.decayHighHz = 3000.0f;
        auto irHigh = impulseResponse (highShort, 5.0, sr);
        const float tHigh = bandRt60 (irHigh, sr, 7000.0, 10000.0), tHighBase = bandRt60 (irBase, sr, 7000.0, 10000.0);
        const float want = Reverb2Dsp::rt60At (8400.0f, highShort);
        r.check (near (tHigh, want, want * 0.15f) && tHigh < tHighBase * 0.55f,
                 "Decay-EQ hoch 0,4x ab 3 kHz: 7-10 kHz " + fmt (tHighBase, 2) + " s -> " + fmt (tHigh, 2) + " s (Kurve " + fmt (want, 2) + " s)");

        bool finite = true;
        auto extreme = base;
        extreme.decaySec = 20.0f;
        extreme.decayLowMul = 4.0f;
        extreme.decayHighMul = 4.0f;
        extreme.decayHighHz = 1000.0f;
        auto d = make (sr);
        auto x = noise (3.0, sr, 1.0f);
        run (*d, x, extreme);
        finite = allFinite (x) && peak (x) < 50.0f;
        r.check (finite, "Decay-EQ 4x bei Decay 20 s: stabil, keine NaN (Spitze " + fmt (peakDb (x), 1) + " dBFS)");
    }

    //--- Freeze ----------------------------------------------------------------------------
    {
        auto run2 = [&] (bool burst, float& early, float& late, Buffer& tailOut)
        {
            auto dsp = make (sr);
            auto s = wetOnly (Reverb2Dsp::modern);
            s.decaySec = 1.5f;
            s.modulation = 1.0f;
            auto b = noise (12.0, sr, 0.3f);
            for (int ch = 0; ch < 2; ++ch)
                b.clear (ch, (int) (0.6 * sr), b.getNumSamples() - (int) (0.6 * sr));
            if (burst)
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = (int) (3.0 * sr); i < (int) (3.5 * sr); ++i)
                        b.setSample (ch, i, 0.8f * std::sin (0.05f * (float) i));
            const int block = 512;
            for (int start = 0; start < b.getNumSamples(); start += block)
            {
                s.freeze = start >= (int) (0.6 * sr) && start < (int) (8.0 * sr);
                Buffer view (b.getArrayOfWritePointers(), 2, start, juce::jmin (block, b.getNumSamples() - start));
                dsp->process (view, s);
            }
            early = rmsDb (b, (int) (1.0 * sr), (int) (0.5 * sr));
            late = rmsDb (b, (int) (7.0 * sr), (int) (0.5 * sr));
            tailOut = b;
        };
        float e1, l1, e2, l2;
        Buffer a, b;
        run2 (false, e1, l1, a);
        run2 (true, e2, l2, b);
        r.check (near (l1, e1, 1.5f), "Freeze: Fahne steht (nach 0,4 s " + fmt (e1, 1) + " dB, nach 6,4 s " + fmt (l1, 1) + " dB)");
        float diff = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = (int) (3.0 * sr); i < (int) (8.0 * sr); ++i)
                diff = juce::jmax (diff, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));
        r.check (diff < 1.0e-4f, "Freeze: neues Signal kommt nicht in die Fahne (Abweichung " + fmt (diff, 6) + ")");
        const float after = rmsDb (a, (int) (11.5 * sr), (int) (0.5 * sr));
        r.check (after < l1 - 40.0f, "Freeze aus: Fahne klingt wieder ab (" + fmt (after, 1) + " dB nach 3,5 s)");
        // Schritte um das Ausschalten (8 s) gegen die stehende Fahne davor - Einschalten fällt ins Rauschende (0,6 s)
        auto stepIn = [&] (double from, double len)
        {
            Buffer v (a.getArrayOfWritePointers(), 2, (int) (from * sr), (int) (len * sr));
            return juce::jmax (pbtest::maxStep (v, 0), pbtest::maxStep (v, 1));
        };
        const float steadyStep = stepIn (6.0, 1.5), offStep = stepIn (7.9, 0.5), onStep = stepIn (0.62, 0.3);
        r.check (offStep < steadyStep * 1.5f && onStep < steadyStep * 3.0f && allFinite (a),
                 "Freeze ein/aus ohne Sprung (Schritt beim Ausschalten " + fmt (offStep, 4) + ", nach dem Einschalten " + fmt (onStep, 4)
                     + ", stehend " + fmt (steadyStep, 4) + ")");
    }

    //--- Distance -------------------------------------------------------------------------
    {
        auto measure = [&] (float distance, float& earlyToLate, float& highDb)
        {
            auto s = wetOnly (Reverb2Dsp::modern);
            s.distance = distance;
            s.decaySec = 2.0f;
            auto ir = impulseResponse (s, 2.0, sr);
            earlyToLate = rmsDb (ir, 0, (int) (0.04 * sr)) - rmsDb (ir, (int) (0.15 * sr), (int) (0.6 * sr));
            auto d = make (sr);
            auto b = sine (9000.0, 2.0, sr, 0.25f);
            run (*d, b, s);
            highDb = rmsDb (b, (int) (1.4 * sr), (int) (0.6 * sr));
        };
        float nearRatio, nearHigh, farRatio, farHigh;
        measure (0.0f, nearRatio, nearHigh);
        measure (1.0f, farRatio, farHigh);
        r.check (nearRatio - farRatio > 6.0f, "Distance: nah mehr frühe Reflexionen (früh/spät nah " + fmt (nearRatio, 1) + " dB, fern " + fmt (farRatio, 1) + " dB)");
        r.check (nearHigh - farHigh > 4.0f, "Distance: fern dunkler (9 kHz " + fmt (nearHigh - farHigh, 1) + " dB leiser)");
    }

    //--- Post-EQ --------------------------------------------------------------------------
    {
        auto gainAt = [&] (double hz, float lowDb, float midDb, float midHz, float highDb)
        {
            auto level = [&] (bool eq)
            {
                auto d = make (sr);
                auto s = wetOnly (Reverb2Dsp::modern);
                s.modulation = 0.0f;
                s.decaySec = 1.0f;
                if (eq) { s.eqLowDb = lowDb; s.eqMidDb = midDb; s.eqMidHz = midHz; s.eqHighDb = highDb; }
                auto b = sine (hz, 2.0, sr, 0.25f);
                run (*d, b, s);
                return rmsDb (b, (int) (1.4 * sr), (int) (0.6 * sr));
            };
            return level (true) - level (false);
        };
        const float mid = gainAt (1000.0, 0.0f, 9.0f, 1000.0f, 0.0f);
        const float low = gainAt (50.0, 6.0f, 0.0f, 1000.0f, 0.0f);
        const float high = gainAt (14000.0, 0.0f, 0.0f, 1000.0f, -9.0f);
        r.check (near (mid, 9.0f, 0.5f), "Post-EQ Mid +9 dB bei 1 kHz: " + fmt (mid, 2) + " dB");
        r.check (near (low, 6.0f, 0.7f), "Post-EQ Low +6 dB (Shelf 200 Hz) bei 50 Hz: " + fmt (low, 2) + " dB");
        r.check (near (high, -9.0f, 1.0f), "Post-EQ High -9 dB (Shelf 6 kHz) bei 14 kHz: " + fmt (high, 2) + " dB");
    }

    //--- Valhalla-Vergleich: Korrelation, Nass-Pegel, Raumtyp, späte Diffusion ------------------
    {
        auto correlation = [&] (int era, int roomType)
        {
            auto d = make (sr);
            S s;
            s.era = era;
            s.roomType = roomType;
            s.mix = 1.0f;
            auto x = noise (3.0, sr, 0.3f, 2, 5);
            for (int i = 0; i < x.getNumSamples(); ++i)
                x.setSample (1, i, x.getSample (0, i));
            run (*d, x, s);
            double lr = 0, ll = 0, rr = 0;
            for (int i = (int) sr; i < x.getNumSamples(); ++i)
            {
                const double a = x.getSample (0, i), c = x.getSample (1, i);
                lr += a * c; ll += a * a; rr += c * c;
            }
            return (float) (lr / std::sqrt (ll * rr + 1e-30));
        };
        float lowest = 1.0f, highest = -1.0f;
        for (int era = 0; era < Reverb2Dsp::numEras; ++era)
            for (int room = 0; room < Reverb2Dsp::numRoomTypes; ++room)
            {
                const float c = correlation (era, room);
                lowest = juce::jmin (lowest, c);
                highest = juce::jmax (highest, c);
            }
        r.check (lowest >= -0.02f && highest < 0.6f, "Mix 100 %, Mono hinein: Korrelation L/R " + fmt (lowest, 2) + " .. " + fmt (highest, 2)
                                                         + " (alle Ären und Raumtypen, soll >= 0, monotauglich)");

        auto d = make (sr);
        S s;   // Standard (80er), nur Hall
        s.mix = 1.0f;
        auto b = sine (1000.0, 3.0, sr, 0.25f);
        const float in = rmsDb (b, (int) (2.0 * sr), (int) sr);
        run (*d, b, s);
        const float wet = 0.5f * (rmsDb (b, (int) (2.0 * sr), (int) sr, 0) + rmsDb (b, (int) (2.0 * sr), (int) sr, 1)) - in;
        r.check (wet > -1.5f && wet < 3.5f, "Nass-Pegel bei 1 kHz (Mix 100 %, Standard): " + fmt (wet, 1) + " dB (Referenzen 0 .. +2,5)");
    }
    {
        // RT60 folgt Decay in jedem Raumtyp; frühe Reflexionen: Raum > Kammer > Halle > Platte
        float ratios[Reverb2Dsp::numRoomTypes];
        bool rtOk = true;
        juce::String text, rts;
        for (int room = 0; room < Reverb2Dsp::numRoomTypes; ++room)
        {
            auto s = wetOnly (Reverb2Dsp::modern);
            s.roomType = room;
            s.decaySec = 2.0f;
            s.damping = 0.0f;
            auto ir = impulseResponse (s, 4.0, sr);
            const float t = measureRt60 (ir, sr);
            rtOk = rtOk && near (t, 2.0f, 0.2f);
            ratios[room] = rmsDb (ir, 0, (int) (0.03 * sr)) - rmsDb (ir, (int) (0.1 * sr), (int) (0.5 * sr));
            text << Reverb2Dsp::roomName (room) << " " << fmt (ratios[room], 1) << "  ";
            rts << Reverb2Dsp::roomName (room) << " " << fmt (t, 2) << "  ";
        }
        r.check (rtOk, "RT60 je Raumtyp (Decay 2 s): " + rts);
        r.check (ratios[Reverb2Dsp::room] > ratios[Reverb2Dsp::chamber] && ratios[Reverb2Dsp::chamber] > ratios[Reverb2Dsp::hall]
                     && ratios[Reverb2Dsp::hall] > ratios[Reverb2Dsp::plate],
                 "Raumtyp: frühe zu späte Energie (dB) " + text);

        auto crest = [&] (float late)
        {
            auto s = wetOnly (Reverb2Dsp::modern);
            s.lateDiffusion = late;
            s.modulation = 0.0f;
            s.diffusion = 0.0f;
            auto ir = impulseResponse (s, 1.0, sr);
            const int from = (int) (0.25 * sr), len = (int) (0.3 * sr);
            return peakDb (ir, from, len) - rmsDb (ir, from, len);
        };
        const float c0 = crest (0.0f), c1 = crest (1.0f);
        r.check (c0 > c1 + 3.0f, "Diffusion spät 0 % gegen 100 %: Fahne körniger (Crest " + fmt (c0, 1) + " dB gegen " + fmt (c1, 1) + " dB)");
    }

    //=== 1.2: Decay im Takt =================================================================
    {
        const auto names = Reverb2Dsp::decaySyncNames();
        auto idx = [&] (const char* n) { return names.indexOf (n); };
        struct Case { const char* name; double bpm, quarters; float want; };
        const Case cases[] = {
            { "1/4", 120.0, 4.0, 0.5f }, { "1/2", 120.0, 4.0, 1.0f }, { "choice.decaysync.1bar", 120.0, 4.0, 2.0f },
            { "choice.decaysync.2bars", 90.0, 4.0, 5.333f }, { "choice.decaysync.1bar", 120.0, 3.0, 1.5f }, { "choice.decaysync.4bars", 140.0, 4.0, 6.857f },
            { "1/8", 200.0, 4.0, 0.2f },     // 0,15 s -> auf 0,2 s begrenzt
            { "choice.decaysync.8bars", 60.0, 4.0, 20.0f }, // 32 s -> auf 20 s begrenzt
        };
        bool ok = true;
        juce::String text;
        for (const auto& c : cases)
        {
            const float t = Reverb2Dsp::syncedDecaySec (idx (c.name), c.bpm, c.quarters);
            ok = ok && near (t, c.want, 0.005f);
            text << c.name << "@" << fmt ((float) c.bpm, 0) << (c.quarters == 3.0 ? " (3/4)" : "") << "=" << fmt (t, 2) << " s  ";
        }
        r.check (ok && idx ("choice.division.free") == 0, "Decay-Sync: " + text);

        // gemessen: 1 Takt bei 120 BPM = 2 s, 2 Takte bei 100 BPM = 4,8 s
        for (auto [name, bpm] : { std::pair<const char*, double> { "choice.decaysync.1bar", 120.0 }, { "choice.decaysync.2bars", 100.0 } })
        {
            auto s = wetOnly (Reverb2Dsp::modern);
            s.damping = 0.0f;
            s.decaySec = Reverb2Dsp::syncedDecaySec (idx (name), bpm);
            const float t = measureRt60 (impulseResponse (s, s.decaySec * 1.6 + 0.5, sr), sr);
            r.check (near (t, s.decaySec, s.decaySec * 0.08f),
                     "Decay-Sync " + juce::String (name) + " bei " + fmt ((float) bpm, 0) + " BPM: RT60 " + fmt (t, 2) + " s (soll " + fmt (s.decaySec, 2) + ")");
        }
    }

    //=== Gate, Shimmer, Drive =================================================================
    {
        // Gate: Rauschstoß 0,3 s, Decay 4 s. Fahne nach dem Stoß gegen ohne Gate.
        auto gated = [&] (float gate, double from, double len)
        {
            auto d = make (sr);
            auto s = wetOnly (Reverb2Dsp::modern);
            s.decaySec = 4.0f;
            s.gate = gate;
            auto b = noise (0.3, sr, 0.5f);
            b.setSize (2, (int) (2.0 * sr), true, true);
            run (*d, b, s);
            return rmsDb (b, (int) (from * sr), (int) (len * sr));
        };
        const float openRef = gated (0.0f, 0.1, 0.2), openGate = gated (0.8f, 0.1, 0.2);
        const float tailRef = gated (0.0f, 0.7, 0.3), tailShort = gated (0.8f, 0.7, 0.3), tailLong = gated (0.3f, 0.7, 0.3);
        r.check (near (openGate, openRef, 0.5f), "Gate offen, solange Signal da ist (" + fmt (openGate - openRef, 2) + " dB)");
        r.check (tailRef - tailShort > 40.0f, "Gate 80 % (Halten " + fmt (Reverb2Dsp::gateHoldSec (0.8f) * 1000.0f, 0) + " ms): Fahne 0,4-0,7 s nach dem Signal "
                                                  + fmt (tailRef - tailShort, 1) + " dB leiser (> 40)");
        r.check (tailRef - tailLong < 1.0f, "Gate 30 % (Halten " + fmt (Reverb2Dsp::gateHoldSec (0.3f), 2) + " s): Fahne dort noch offen ("
                                                + fmt (tailRef - tailLong, 1) + " dB)");
    }
    {
        // Shimmer: 440-Hz-Ton 1 s, danach Fahne - Oktave (880 Hz) bzw. Quinte (660 Hz) entstehen nur mit Shimmer
        auto component = [&] (float shimmer, bool fifth, double hz)
        {
            auto d = make (sr);
            auto s = wetOnly (Reverb2Dsp::modern);
            s.decaySec = 4.0f;
            s.modulation = 0.0f;
            s.shimmer = shimmer;
            s.shimmerFifth = fifth;
            auto b = sine (440.0, 1.0, sr, 0.25f);
            b.setSize (2, (int) (3.0 * sr), true, true);
            run (*d, b, s);
            return toDb (magnitudeAt (b, hz, sr, 0, (int) (1.5 * sr), (int) sr));
        };
        const float oct0 = component (0.0f, false, 880.0), oct1 = component (0.7f, false, 880.0);
        const float fif0 = component (0.7f, false, 660.0), fif1 = component (0.7f, true, 660.0);
        r.check (oct1 - oct0 > 20.0f, "Shimmer 70 %: Oktave (880 Hz) in der Fahne " + fmt (oct1 - oct0, 1) + " dB stärker (> 20)");
        r.check (fif1 - fif0 > 15.0f, "Shimmer + Quinte: 660 Hz " + fmt (fif1 - fif0, 1) + " dB stärker (> 15)");

        // Stabilität: Shimmer 100 % + Quinte, Decay 20 s, Größe 100 %, lautes Rauschen
        bool finite = true;
        float maxPeak = 0.0f, refPeak = 0.0f;
        for (int era : { (int) Reverb2Dsp::sixties, (int) Reverb2Dsp::eighties, (int) Reverb2Dsp::modern })
            for (bool shim : { false, true })
            {
                auto d = make (sr);
                auto s = wetOnly (era);
                s.decaySec = 20.0f;
                s.size = 1.0f;
                s.damping = 0.0f;
                s.shimmer = shim ? 1.0f : 0.0f;
                s.shimmerFifth = shim;
                auto b = noise (3.0, sr, 1.0f);
                b.setSize (2, (int) (12.0 * sr), true, true);
                run (*d, b, s);
                finite = finite && allFinite (b);
                float& target = shim ? maxPeak : refPeak;
                target = juce::jmax (target, peak (b));
            }
        r.check (finite && toDb (maxPeak) - toDb (refPeak) < 6.0f,
                 "Shimmer 100 % + Quinte, Decay 20 s: stabil, keine NaN (Spitze " + fmt (toDb (maxPeak), 1)
                 + " dBFS, ohne Shimmer " + fmt (toDb (refPeak), 1) + " dBFS)");

        // klingt ab: Decay 2 s, Shimmer 100 % - die Oktaven wandern aus dem Band
        auto d = make (sr);
        auto s = wetOnly (Reverb2Dsp::modern);
        s.decaySec = 2.0f;
        s.shimmer = 1.0f;
        auto b = noise (1.0, sr, 0.5f);
        b.setSize (2, (int) (16.0 * sr), true, true);
        run (*d, b, s);
        const float early = rmsDb (b, (int) (1.0 * sr), (int) (0.5 * sr)), late = rmsDb (b, (int) (15.0 * sr), (int) sr);
        r.check (late < early - 60.0f, "Shimmer 100 %, Decay 2 s: Fahne klingt ab (" + fmt (late - early, 0) + " dB nach 14 s)");
    }
    {
        // Drive: Oberwellen am Halleingang; leise Signale bleiben gleich laut
        auto measure = [&] (float drive, float amplitude, float& level, float& harmonic)
        {
            auto d = make (sr);
            auto s = wetOnly (Reverb2Dsp::modern);
            s.modulation = 0.0f;
            s.decaySec = 1.0f;
            s.drive = drive;
            auto b = sine (500.0, 2.0, sr, amplitude);
            run (*d, b, s);
            level = toDb (magnitudeAt (b, 500.0, sr, 0, (int) (1.2 * sr), (int) (0.8 * sr)));
            harmonic = toDb (magnitudeAt (b, 1500.0, sr, 0, (int) (1.2 * sr), (int) (0.8 * sr))) - level;
        };
        float l0, h0, l1, h1, q0, qh0, q1, qh1;
        measure (0.0f, 0.5f, l0, h0);
        measure (1.0f, 0.5f, l1, h1);
        measure (0.0f, 0.01f, q0, qh0);
        measure (1.0f, 0.01f, q1, qh1);
        r.check (h1 - h0 > 30.0f, "Drive 100 %: 3. Oberwelle bei -6 dBFS " + fmt (h1, 1) + " dB (ohne " + fmt (h0, 1) + " dB)");
        r.check (near (q1, q0, 1.0f), "Drive 100 %: leises Signal (-40 dBFS) bleibt gleich laut (" + fmt (q1 - q0, 2) + " dB)");
    }

    return r.finish();
}
