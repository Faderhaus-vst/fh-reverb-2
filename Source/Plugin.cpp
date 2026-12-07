#include "PbPlugin.h"
#include "Reverb2Dsp.h"
#include "ProEditor.h"

using namespace juce;

namespace
{
    /** Tempo und Taktart des Hosts, vom Audio-Thread gemerkt - damit die Anzeige dieselben Zeiten zeigt wie der DSP. */
    struct TempoSource
    {
        std::atomic<double> bpm { 120.0 }, quartersPerBar { 4.0 };
    };

    /** Einstellungen aus den Parametern (für DSP und Anzeige gleich). */
    Reverb2Dsp::Settings readSettings (const pb::Processor& p, double bpm, double quartersPerBar)
    {
        Reverb2Dsp::Settings s;
        s.era = roundToInt (p.param ("era"));
        s.size = p.param ("size");
        const int decaySync = roundToInt (p.param ("decaysync"));
        s.decaySec = decaySync > 0 ? Reverb2Dsp::syncedDecaySec (decaySync, bpm, quartersPerBar) : p.param ("decay");
        s.diffusion = p.param ("diffusion");
        s.damping = p.param ("damping");
        s.modulation = p.param ("modulation");
        s.width = p.param ("width") / 100.0f;
        s.lowCutHz = p.param ("lowcut");
        s.highCutHz = p.param ("highcut");
        s.eqLowDb = p.param ("eqlow");
        s.eqMidHz = p.param ("eqmidfreq");
        s.eqMidDb = p.param ("eqmid");
        s.eqHighDb = p.param ("eqhigh");
        s.decayLowMul = p.param ("dlowmul");
        s.decayLowHz = p.param ("dlowfreq");
        s.decayHighMul = p.param ("dhighmul");
        s.decayHighHz = p.param ("dhighfreq");
        s.freeze = p.param ("freeze") > 0.5f;
        s.distance = p.param ("distance");
        s.ducking = p.param ("ducking");
        s.roomType = roundToInt (p.param ("roomtype"));
        s.lateDiffusion = p.param ("latediff");
        s.gate = p.param ("gate");
        s.shimmer = p.param ("shimmer");
        s.shimmerFifth = p.param ("shimfifth") > 0.5f;
        s.drive = p.param ("drive");
        s.mix = p.param ("mix");
        s.outputDb = p.param ("output");

        const int sync = roundToInt (p.param ("presync"));
        s.preDelayMs = sync > 0 ? Reverb2Dsp::syncedPreDelayMs (sync, bpm) : p.param ("predelay");
        return s;
    }

    /** Für die Anzeige: mit dem zuletzt vom Host gemeldeten Tempo. */
    Reverb2Dsp::Settings readSettings (const pb::Processor& p)
    {
        if (auto* t = dynamic_cast<const TempoSource*> (&p))
            return readSettings (p, t->bpm.load(), t->quartersPerBar.load());
        return readSettings (p, 120.0, 4.0);
    }

    void setParam (pb::Processor& p, const char* id, float value)
    {
        if (auto* param = p.params.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (value));
    }
}

/** FH Reverb 2: großer Hall mit Jahrzehnt-Wahl (60er Feder/Platte bis Modern). */
class Reverb2Processor : public pb::Processor, public TempoSource
{
public:
    Reverb2Processor() : pb::Processor (createLayout()) {}

    static pb::Layout createLayout()
    {
        StringArray eras;
        for (int i = 0; i < Reverb2Dsp::numEras; ++i)
            eras.add (Reverb2Dsp::eraName (i));

        auto mulParam = [] (const char* id, const char* name)
        {
            return std::make_unique<pb::Translated<AudioParameterFloat>> (
                ParameterID { id, 1 }, name,
                NormalisableRange<float> (Reverb2Dsp::minDecayMul, Reverb2Dsp::maxDecayMul,
                                          [] (float lo, float hi, float v) { return lo * std::pow (hi / lo, v); },
                                          [] (float lo, float hi, float x) { return std::log (x / lo) / std::log (hi / lo); }),
                1.0f,
                AudioParameterFloatAttributes()
                    .withLabel (String::fromUTF8 ("×"))
                    .withStringFromValueFunction ([] (float v, int) { return String (v, 2) + String::fromUTF8 (" ×"); }));
        };

        pb::Layout layout;
        // 1.0 (Reihenfolge und IDs bleiben, damit alte Projekte gleich laden)
        layout.add (pb::choiceParam ("era", "param.era", eras, Reverb2Dsp::eighties));
        layout.add (pb::percentParam ("size", "param.size", 0.55f));
        layout.add (pb::floatParam ("decay", "param.decay", 0.2f, 20.0f, 2.5f, "s", 2.5f, 2));
        layout.add (pb::floatParam ("predelay", "param.predelay", 0.0f, Reverb2Dsp::maxPreDelayMs, 20.0f, "ms", 60.0f, 0));
        layout.add (pb::choiceParam ("presync", "param.presync", Reverb2Dsp::syncNames(), 0));
        layout.add (pb::percentParam ("diffusion", "param.diffusion", 0.75f));
        layout.add (pb::percentParam ("damping", "param.damping", 0.35f));
        layout.add (pb::percentParam ("modulation", "param.modulation", 0.5f));
        layout.add (pb::floatParam ("width", "param.width", 0.0f, 150.0f, 100.0f, "%", 0.0f, 0));
        layout.add (pb::hzParam ("lowcut", "param.lowcut", 20.0f, 1000.0f, 80.0f));
        layout.add (pb::hzParam ("highcut", "param.highcut", 1000.0f, 20000.0f, 14000.0f));
        layout.add (pb::percentParam ("ducking", "param.ducking", 0.0f));
        layout.add (pb::percentParam ("mix", "param.mix", 0.3f));
        layout.add (pb::dbParam ("output", "param.output", -24.0f, 12.0f, 0.0f));

        // 1.1: Decay-EQ, Post-EQ, Freeze, Distance, Mix-Sperre (Standardwerte neutral)
        layout.add (mulParam ("dlowmul", "param.dlowmul"));
        layout.add (pb::hzParam ("dlowfreq", "param.dlowfreq", 50.0f, 1000.0f, 250.0f));
        layout.add (mulParam ("dhighmul", "param.dhighmul"));
        layout.add (pb::hzParam ("dhighfreq", "param.dhighfreq", 1000.0f, 16000.0f, 4000.0f));
        layout.add (pb::dbParam ("eqlow", "param.eqlow", -12.0f, 12.0f, 0.0f));
        layout.add (pb::hzParam ("eqmidfreq", "param.eqmidfreq", 150.0f, 8000.0f, 1000.0f));
        layout.add (pb::dbParam ("eqmid", "param.eqmid", -12.0f, 12.0f, 0.0f));
        layout.add (pb::dbParam ("eqhigh", "param.eqhigh", -12.0f, 12.0f, 0.0f));
        layout.add (pb::boolParam ("freeze", "param.freeze", false));
        layout.add (pb::percentParam ("distance", "param.distance", 0.5f));
        layout.add (pb::boolParam ("mixlock", "param.mixlock", false));
        {
            StringArray rooms;
            for (int i = 0; i < Reverb2Dsp::numRoomTypes; ++i)
                rooms.add (Reverb2Dsp::roomName (i));
            layout.add (pb::choiceParam ("roomtype", "param.roomtype", rooms, Reverb2Dsp::hall));
        }
        layout.add (pb::percentParam ("latediff", "param.latediff", 1.0f));

        // 1.2: Decay im Takt (Standard „Frei“ = Sekunden wie bisher)
        layout.add (pb::choiceParam ("decaysync", "param.decaysync", Reverb2Dsp::decaySyncNames(), 0));

        // Gate, Shimmer, Drive (Standard aus)
        layout.add (pb::percentParam ("gate", "param.gate", 0.0f));
        layout.add (pb::percentParam ("shimmer", "param.shimmer", 0.0f));
        layout.add (pb::boolParam ("shimfifth", "param.shimfifth", false));
        layout.add (pb::percentParam ("drive", "param.drive", 0.0f));
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)
    // Akzent der Profi-Linie (palette.json): FH Reverb 2 (der Editor färbt je Ära um)
    Colour getPluginColour() const override { return pb::pro::accentFor ("Reverb 2").dark; }

    // Werks-Presets: je Kategorie von zurückhaltend bis extrem. Nur Abweichungen vom Standard
    // (80er, Halle, Größe 55 %, Decay 2,5 s, Pre-Delay 20 ms, Diffusion 75/100 %, Dämpfung 35 %,
    // Modulation 50 %, Breite 100 %, Low Cut 80 Hz, High Cut 14 kHz, Mix 30 %).
    // Ära: 0 = 60er ... 5 = Modern. Raumtyp: 0 = Halle, 1 = Platte, 2 = Raum, 3 = Kammer. Sync: 7 = 1/8.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        return {
            { "Drums", "Drumraum knapp",           { { "era", 5 }, { "roomtype", 2 }, { "size", 30 }, { "decay", 0.6f }, { "predelay", 0 }, { "damping", 45 }, { "lowcut", 150 }, { "mix", 18 } } },
            { "Drums", "Snare-Platte",             { { "era", 2 }, { "roomtype", 1 }, { "size", 45 }, { "decay", 1.6f }, { "predelay", 15 }, { "lowcut", 200 }, { "highcut", 10000 }, { "mix", 22 } } },
            { "Drums", "Snare in der Riesenhalle", { { "era", 2 }, { "roomtype", 0 }, { "size", 85 }, { "decay", 4.5f }, { "predelay", 30 }, { "diffusion", 100 }, { "lowcut", 180 }, { "mix", 35 } } },

            { "Gesang", "Gesang Ambience",         { { "era", 5 }, { "roomtype", 3 }, { "size", 35 }, { "decay", 0.8f }, { "predelay", 10 }, { "lowcut", 200 }, { "highcut", 9000 }, { "mix", 15 } } },
            { "Gesang", "Gesang Platte hell",      { { "era", 3 }, { "roomtype", 1 }, { "decay", 1.8f }, { "predelay", 40 }, { "lowcut", 250 }, { "eqhigh", 2 }, { "ducking", 30 }, { "mix", 22 } } },
            { "Gesang", "Gesang im Takt",          { { "era", 4 }, { "roomtype", 1 }, { "decay", 2.2f }, { "presync", 7 }, { "lowcut", 250 }, { "ducking", 40 }, { "mix", 20 } } },
            { "Gesang", "Ballade Halle",           { { "era", 5 }, { "roomtype", 0 }, { "size", 75 }, { "decay", 3.2f }, { "predelay", 60 }, { "damping", 40 }, { "lowcut", 200 }, { "ducking", 25 }, { "mix", 25 } } },

            { "Instrumente", "Akustikgitarre Studio", { { "era", 5 }, { "roomtype", 2 }, { "size", 40 }, { "decay", 1.0f }, { "predelay", 12 }, { "mix", 20 } } },
            { "Instrumente", "Streicher Konzertsaal", { { "era", 5 }, { "roomtype", 0 }, { "size", 80 }, { "decay", 2.8f }, { "predelay", 25 }, { "damping", 50 }, { "modulation", 30 }, { "dhighmul", 0.7f }, { "mix", 30 } } },
            { "Instrumente", "Synth-Fläche Wolke", { { "era", 4 }, { "roomtype", 0 }, { "size", 95 }, { "decay", 8 }, { "predelay", 80 }, { "diffusion", 100 }, { "modulation", 80 }, { "width", 140 }, { "mix", 40 } } },

            { "Vintage", "60er Studiokammer",      { { "era", 0 }, { "roomtype", 3 }, { "decay", 1.5f }, { "mix", 25 } } },
            { "Vintage", "70er Platte",            { { "era", 1 }, { "roomtype", 1 }, { "decay", 2.0f }, { "mix", 25 } } },
            { "Vintage", "80er Digitalhalle",      { { "era", 2 }, { "roomtype", 0 }, { "size", 70 }, { "decay", 3.0f }, { "modulation", 70 }, { "mix", 28 } } },
            { "Vintage", "90er Rack-Halle",        { { "era", 3 }, { "roomtype", 0 }, { "decay", 2.4f }, { "mix", 25 } } },

            { "Kreativ", "Dunkle Höhle",       { { "era", 5 }, { "roomtype", 0 }, { "size", 100 }, { "decay", 12 }, { "predelay", 120 }, { "damping", 85 }, { "highcut", 3000 }, { "mix", 45 } } },
            { "Kreativ", "Endlose Fläche",     { { "era", 5 }, { "roomtype", 0 }, { "size", 100 }, { "decay", 20 }, { "modulation", 90 }, { "dlowmul", 0.5f }, { "lowcut", 200 }, { "mix", 50 } } },
        };
    }
    // Editor der FH Profi-Linie (Source/ProEditor.h)
    AudioProcessorEditor* createEditor() override
    {
        // Editor-Bild einer anderen Ära (Ära-Farben prüfen): PB_DEMO_ERA=0..5
        const auto era = SystemStats::getEnvironmentVariable ("PB_DEMO_ERA", {});
        if (era.isNotEmpty())
            setParam (*this, "era", (float) jlimit (0, Reverb2Dsp::numEras - 1, era.getIntValue()));
        return new r2ui::Editor (*this, [this] { return readSettings (*this); });
    }

    double getTailLengthSeconds() const override
    {
        if (param ("freeze") > 0.5f)
            return std::numeric_limits<double>::infinity();
        return Reverb2Dsp::maxSyncedPreDelayMs / 1000.0 + readSettings (*this).decaySec * Reverb2Dsp::maxDecayMul * 1.2;
    }

    /** Mix sperren: beim Laden eines Zustands (Preset, Projekt) bleiben Mix und die Sperre selbst, wie sie sind. */
    void setStateInformation (const void* data, int sizeInBytes) override
    {
        const bool locked = param ("mixlock") > 0.5f;
        const float mix = param ("mix");
        pb::Processor::setStateInformation (data, sizeInBytes);
        if (locked)
        {
            setParam (*this, "mix", mix);
            setParam (*this, "mixlock", 1.0f);
        }
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        // Tempo und Taktart für Pre-Delay- und Decay-Sync (ohne Host: 120 BPM, 4/4)
        double newBpm = 120.0, newQuarters = 4.0;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
            {
                if (auto b = pos->getBpm(); b && *b > 1.0)
                    newBpm = *b;
                if (auto sig = pos->getTimeSignature(); sig && sig->numerator > 0 && sig->denominator > 0)
                    newQuarters = sig->numerator * 4.0 / sig->denominator;
            }
        bpm.store (newBpm);
        quartersPerBar.store (newQuarters);
        dsp.process (buffer, readSettings (*this, newBpm, newQuarters));
    }

private:
    Reverb2Dsp dsp;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Reverb2Processor(); }
