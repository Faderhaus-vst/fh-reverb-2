#pragma once

// FH Reverb 2 im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Reverb 2",
// mockups/quelle/Reverb2.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   Kopf der Anzeige  Era und Room Type als Dropdowns, Beschreibungszeile der Ära mit Bandbreite, Legende
//                     Lows/Mids/Highs und Freeze
//   Hallfahne         dichte Linien, Flächen nach Lows/Mids/Highs (Nachhallzeit wie im DSP), Pre-Delay- und
//                     Decay-Chip waagerecht ziehbar, Zeitachse
//   Decay × Freq      Vielfaches der Nachhallzeit je Frequenz, Griffe LOW/HIGH (Frequenz ↔, Vielfaches ↕), LC/HC unten,
//                     Post-EQ gestrichelt, RT60 bei 1 kHz
//   Konsole           Decay als Ring mit Sync, Pre-Delay mit Sync, Size, Distance, Mix, LOCK MIX;
//                     Reiter Tone / Space / Effects
//   Ära-Farben        jede Ära färbt das Plugin um (Tabelle ERA im Mockup)

#include "FhPro.h"
#include "Reverb2Dsp.h"
#include <functional>
#include <vector>

namespace r2ui
{
    namespace pro = pb::pro;

    inline juce::String signedValue (float v, int decimals, const juce::String& unit)
    {
        const auto sign = v > 0.05f ? juce::String ("+") : v < -0.05f ? juce::String ("-") : juce::String();
        return pro::fmt::realMinus (sign + pro::fmt::number (std::abs (v), decimals) + " " + unit);
    }

    //==============================================================================
    /** Feld "SYNC ‹ Free ›": Beschriftung, Pfeile schalten eine Stufe weiter (rundum), Klick auf den Wert öffnet die Liste. */
    class StepField : public juce::Component,
                      public juce::SettableTooltipClient,
                      private juce::AudioProcessorParameter::Listener,
                      private juce::AsyncUpdater
    {
    public:
        StepField (juce::AudioProcessorValueTreeState& p, const juce::String& id, const juce::String& captionKey, float minValueW)
            : param (p, id), caption (captionKey), minW (minValueW)
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        ~StepField() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        /** Eigener Text je Stufe (z.B. "Off" statt "Band Off"). */
        std::function<juce::String (int index, const juce::String& text)> format;

        void setTooltipKey (const juce::String& k)   { pb::setTooltipKey (*this, k); }

        void setActive (bool a)
        {
            setAlpha (a ? 1.0f : 0.4f);
            setInterceptsMouseClicks (a, a);
        }

        juce::Point<int> preferredSize() const
        {
            return { (int) std::ceil (captionW() + capGap + arrowW + 2.0f + valueW() + 2.0f + arrowW), 22 };
        }

        void setTopCentre (int x, int top)
        {
            const auto s = preferredSize();
            setBounds (x - s.x / 2, top, s.x, s.y);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            auto b = getLocalBounds().toFloat();
            const float cw = captionW();
            pro::drawText (g, capText(), b.removeFromLeft (cw), capFont(), T.faint, juce::Justification::centredLeft);
            b.removeFromLeft (capGap);
            const auto prev = b.removeFromLeft (arrowW);
            b.removeFromLeft (2.0f);
            const auto value = b.removeFromLeft (valueW()).reduced (0.5f);
            b.removeFromLeft (2.0f);
            const auto next = b.removeFromLeft (arrowW);

            const auto arrowFont = pro::font (14.0f, pro::Weight::regular);
            pro::drawText (g, juce::String::charToString ((juce::juce_wchar) 0x2039), prev, arrowFont, T.muted);
            pro::drawText (g, juce::String::charToString ((juce::juce_wchar) 0x203a), next, arrowFont, T.muted);

            g.setColour (open || (isMouseOver() && value.contains (getMouseXYRelative().toFloat())) ? T.ctrlHi : T.ctrl);
            g.fillRoundedRectangle (value, 10.5f);
            g.setColour (open ? look.acc() : T.line2);
            g.drawRoundedRectangle (value, 10.5f, 1.0f);
            pro::drawText (g, textFor (current()), value, valueFont(), T.text);
        }

        void mouseMove (const juce::MouseEvent&) override   { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            const float x0 = captionW() + capGap;
            if (e.position.x < x0 + arrowW)                       step (-1);
            else if (e.position.x > (float) getWidth() - arrowW)   step (+1);
            else                                                  showList();
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }

        static juce::Font capFont()     { return pro::font (9.5f, pro::Weight::bold, 0.14f); }
        static juce::Font valueFont()   { return pro::font (11.5f, pro::Weight::bold); }
        juce::String capText() const    { return pro::upper (pb::tr (caption)); }
        float captionW() const          { return std::ceil (pro::textWidth (capFont(), capText())) + 1.0f; }
        int current() const             { return juce::roundToInt (param.plain()); }

        juce::String textFor (int i) const
        {
            const auto list = param.choices();
            const auto t = list[juce::jlimit (0, list.size() - 1, i)];
            return format ? format (i, t) : t;
        }

        float valueW() const
        {
            float w = minW;
            for (int i = 0; i < param.numChoices(); ++i)
                w = juce::jmax (w, std::ceil (pro::textWidth (valueFont(), textFor (i))) + 18.0f);
            return w;
        }

        void step (int d)
        {
            const int n = param.numChoices();
            if (n > 0)
                param.setOncePlain ((float) ((current() + d + n) % n));
        }

        void showList()
        {
            juce::PopupMenu menu;
            for (int i = 0; i < param.numChoices(); ++i)
                menu.addItem (i + 1, textFor (i), true, i == current());
            auto* lnf = dynamic_cast<pro::LookAndFeel*> (&getLookAndFeel());
            if (lnf != nullptr)
                menu.setLookAndFeel (lnf);
            open = true;
            repaint();
            auto options = lnf != nullptr ? lnf->menuOptions (*this) : juce::PopupMenu::Options().withTargetComponent (this);
            menu.showMenuAsync (options, [safe = juce::Component::SafePointer<StepField> (this)] (int result)
            {
                if (safe == nullptr)
                    return;
                safe->open = false;
                safe->repaint();
                if (result > 0)
                    safe->param.setOncePlain ((float) (result - 1));
            });
        }

        static constexpr float arrowW = 14.0f, capGap = 4.0f;   // Reverb2.dc.html: Pfeile 14, Abstand 4
        pro::ParamRef param;
        juce::String caption;
        float minW;
        bool open = false;
    };

    //==============================================================================
    /** Leucht-Schild wie im Mockup: klein 20 hoch (LINK, PING-PONG, LOCK MIX) oder groß 24 hoch (FREEZE). */
    class Tag : public juce::Component,
                public juce::SettableTooltipClient,
                private juce::AudioProcessorParameter::Listener,
                private juce::AsyncUpdater
    {
    public:
        Tag (juce::AudioProcessorValueTreeState& p, const juce::String& id, const juce::String& textKey, bool bigTag)
            : param (p, id), key (textKey), big (bigTag)
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        ~Tag() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        void setTooltipKey (const juce::String& k)   { pb::setTooltipKey (*this, k); }

        juce::Point<int> preferredSize() const
        {
            return { (int) std::ceil (2.0f * pad() + 6.0f + 6.0f + pro::textWidth (textFont(), pro::upper (pb::tr (key)))) + 2,
                     big ? 24 : 20 };
        }

        void setTopCentre (int x, int top)
        {
            const auto s = preferredSize();
            setBounds (x - s.x / 2, top, s.x, s.y);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const bool on = param.value01() > 0.5f;
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            const float rr = b.getHeight() * 0.5f;
            if (on || isMouseOver())
            {
                g.setColour (on ? look.A (look.dark ? 0.16f : 0.12f) : T.ctrl);
                g.fillRoundedRectangle (b, rr);
            }
            g.setColour (on ? acc : T.line2);
            g.drawRoundedRectangle (b, rr, 1.0f);

            const auto dot = juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ b.getX() + pad() + 3.0f, b.getCentreY() });
            if (on)
            {
                juce::Path p;
                p.addEllipse (dot);
                juce::DropShadow (acc, 6, {}).drawForPath (g, p);
                g.setColour (acc);
                g.fillPath (p);
            }
            else
            {
                g.setColour (T.faint);
                g.drawEllipse (dot.reduced (0.75f), 1.5f);
            }
            pro::drawText (g, pro::upper (pb::tr (key)), b.withTrimmedLeft (pad() + 12.0f).withTrimmedRight (pad() - 2.0f), textFont(),
                           on ? (look.dark ? acc : look.mixAcc (juce::Colours::black, 0.25f)) : T.muted, juce::Justification::centredLeft);
        }

        void mouseEnter (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()))
                param.setOnce01 (param.value01() > 0.5f ? 0.0f : 1.0f);
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }
        float pad() const                                  { return big ? 12.0f : 9.0f; }
        static juce::Font textFont()                       { return pro::font (10.0f, pro::Weight::bold, 0.14f); }

        pro::ParamRef param;
        juce::String key;
        bool big;
    };

    //==============================================================================
    /** Reiter links unten: Filter / Character / Modulation (senkrecht, Balken am aktiven). */
    class TabList : public juce::Component
    {
    public:
        TabList()                                  { setMouseCursor (juce::MouseCursor::PointingHandCursor); }

        std::function<void (int)> onSelect;
        int selected = 0;
        juce::StringArray keys;

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            for (int i = 0; i < keys.size(); ++i)
            {
                const bool on = i == selected;
                const float y = (float) i * 23.0f;
                if (on)
                {
                    g.setColour (look.acc());
                    g.fillRoundedRectangle ({ 0.0f, y + 4.0f, 3.0f, 12.0f }, 1.5f);
                }
                pro::drawText (g, pro::upper (pb::tr (keys[i])), { 11.0f, y, (float) getWidth() - 11.0f, 20.0f },
                               pro::font (10.5f, pro::Weight::bold, 0.16f), on ? (look.dark ? look.acc() : T.text) : T.faint,
                               juce::Justification::centredLeft);
            }
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            const int i = juce::jlimit (0, keys.size() - 1, (int) (e.position.y / 23.0f));
            selected = i;
            repaint();
            if (onSelect)
                onSelect (i);
        }
    };

    //==============================================================================
    /** Trennlinie (line). */
    class Rule : public juce::Component
    {
    public:
        Rule()                                    { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics& g) override   { g.fillAll (pro::lookOf (*this).tokens().line); }
    };

    //==============================================================================
    /** Bogenschieber, der nur über seinem Bogen Klicks annimmt (eng stehende Schieber überlappen sonst). */
    class Arc : public pro::ArcSlider
    {
    public:
        Arc (juce::AudioProcessorValueTreeState& p, const juce::String& id, int w) : pro::ArcSlider (p, id, w), arcW (w) {}
        bool hitTest (int x, int) override
        {
            const float x0 = ((float) getWidth() - (float) arcW) * 0.5f;
            return (float) x >= x0 - 8.0f && (float) x <= x0 + (float) arcW + 8.0f;
        }

    private:
        int arcW;
    };

    //==============================================================================
    /** Akzent je Ära (Mockup Reverb2.dc.html, Tabelle ERA): dunkel, hell; Hell-Text etwas dunkler als hell. */
    inline pro::Accent eraAccent (int era)
    {
        static const juce::uint32 table[6][2] = { { 0xfff4b66a, 0xff955a10 }, { 0xffee9466, 0xffa6491b }, { 0xfff59bdd, 0xffaa4c93 },
                                                  { 0xffa99bff, 0xff5b4fc9 }, { 0xff5fd3f0, 0xff0d7a95 }, { 0xff7ee0b5, 0xff13805a } };
        const auto& e = table[juce::jlimit (0, 5, era)];
        const juce::Colour light (e[1]);
        return { juce::Colour (e[0]), light, pro::mix (light, juce::Colours::black, 0.96f) };
    }

    inline juce::String dot()   { return juce::String::charToString ((juce::juce_wchar) 0x00b7); }

    //==============================================================================
    /** Überschrift einer Gruppe im Reiter Tone ("DECAY COLOR", "POST-EQ"): Linie oben, Text darunter. */
    class GroupLabel : public juce::Component
    {
    public:
        explicit GroupLabel (const juce::String& textKey) : key (textKey)   { setInterceptsMouseClicks (false, false); }

        void paint (juce::Graphics& g) override
        {
            const auto& T = pro::lookOf (*this).tokens();
            g.setColour (T.line2);
            g.fillRect (0, 0, getWidth(), 1);
            pro::drawText (g, pro::upper (pb::tr (key)), { 0.0f, 3.0f, (float) getWidth(), pro::lineHeight (9.0f) },
                           pro::font (9.0f, pro::Weight::bold, 0.16f), T.faint, juce::Justification::centredLeft);
        }

    private:
        juce::String key;
    };

    //==============================================================================
    /** Legende Lows / Mids / Highs (Chip) und Freeze-Knopf oben rechts in der Anzeige. */
    struct BandColours
    {
        static juce::Colour low (bool dark)    { return dark ? juce::Colour (0xff8c7bff) : juce::Colour (0xff6a55c9); }
        static juce::Colour high (bool dark)   { return dark ? juce::Colour (0xffffe1f4) : juce::Colour (0xffe58bc9); }
    };

    class Legend : public juce::Component
    {
    public:
        Legend()   { setInterceptsMouseClicks (false, false); }

        int preferredWidth() const
        {
            float w = 18.0f + 20.0f;
            for (auto k : keys())
                w += 16.0f + pro::textWidth (font(), pb::tr (k));
            return (int) std::ceil (w);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto b = getLocalBounds().toFloat();
            g.setColour (T.ctrl);
            g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
            const juce::Colour colours[] = { BandColours::low (look.dark), look.acc(), BandColours::high (look.dark) };
            float x = 9.0f;
            int i = 0;
            for (auto k : keys())
            {
                g.setColour (colours[i++]);
                g.fillEllipse (x, b.getCentreY() - 4.0f, 8.0f, 8.0f);
                x += 16.0f;
                const auto t = pb::tr (k);
                const float w = pro::textWidth (font(), t);
                pro::drawText (g, t, { x, 0.0f, w + 1.0f, b.getHeight() }, font(), T.muted, juce::Justification::centredLeft);
                x += w + 10.0f;
            }
        }

    private:
        static juce::Font font()             { return pro::font (11.5f, pro::Weight::semiBold); }
        static juce::StringArray keys()      { return { "label.lows", "label.mids", "label.highs" }; }
    };

    class FreezeButton : public juce::Component,
                         public juce::SettableTooltipClient,
                         private juce::AudioProcessorParameter::Listener,
                         private juce::AsyncUpdater
    {
    public:
        explicit FreezeButton (juce::AudioProcessorValueTreeState& p) : param (p, "freeze")
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
            pb::setTooltipKey (*this, "tip.freeze");
        }

        ~FreezeButton() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        int preferredWidth() const   { return (int) std::ceil (10.0f + 12.0f + 6.0f + pro::textWidth (font(), pb::tr ("param.freeze")) + 10.0f + 2.0f); }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const bool on = param.value01() > 0.5f;
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (on ? look.A (0.18f) : (isMouseOver() ? T.ctrlHi : T.ctrl));
            g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
            g.setColour (on ? look.acc() : T.line2);
            g.drawRoundedRectangle (b, b.getHeight() * 0.5f, 1.0f);
            const auto tc = on ? (look.dark ? look.acc() : T.text) : T.muted;

            // Schneeflocke 12 px (16er Raster)
            const float k = 12.0f / 16.0f, x0 = 10.0f, y0 = b.getCentreY() - 6.0f;
            juce::Path p;
            p.startNewSubPath (x0 + 8.0f * k, y0 + 1.5f * k);   p.lineTo (x0 + 8.0f * k, y0 + 14.5f * k);
            p.startNewSubPath (x0 + 2.4f * k, y0 + 4.75f * k);  p.lineTo (x0 + 13.6f * k, y0 + 11.25f * k);
            p.startNewSubPath (x0 + 2.4f * k, y0 + 11.25f * k); p.lineTo (x0 + 13.6f * k, y0 + 4.75f * k);
            g.setColour (tc);
            g.strokePath (p, juce::PathStrokeType (1.6f * k, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            pro::drawText (g, pb::tr ("param.freeze"), b.withTrimmedLeft (28.0f), font(), tc, juce::Justification::centredLeft);
        }

        void mouseEnter (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()))
                param.setOnce01 (param.value01() > 0.5f ? 0.0f : 1.0f);
        }

    private:
        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }
        static juce::Font font()                           { return pro::font (11.5f, pro::Weight::bold); }
        pro::ParamRef param;
    };

    //==============================================================================
    /** Anzeige oben: Hallfahne (0..616 x 0..236) mit Pre-Delay- und Decay-Chip, Beschreibung der Ära, Kasten
        "Decay × Freq" (630, 64, 316 x 190) mit LOW-/HIGH-Griffen und LC/HC unten. */
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit Display (juce::AudioProcessorValueTreeState& p)
            : predelay (p, "predelay"), decay (p, "decay"), presync (p, "presync"), decaysync (p, "decaysync"),
              lowMul (p, "dlowmul"), lowHz (p, "dlowfreq"), highMul (p, "dhighmul"), highHz (p, "dhighfreq"),
              lowCut (p, "lowcut"), highCut (p, "highcut")
        {
        }

        Reverb2Dsp::Settings s;
        float playSec = 0.0f, rainPhase = 0.0f;

        float span() const   { return juce::jlimit (1.5f, 24.0f, s.preDelayMs / 1000.0f + s.decaySec * 1.25f); }

        bool hitTest (int, int y) override   { return y < 258; }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            paintTail (g, look);
            paintDecayFreq (g, look);

            const auto& T = look.tokens();
            const auto& c = Reverb2Dsp::character (s.era);
            const auto desc = pb::tr (Reverb2Dsp::eraDescription (s.era)) + " " + dot() + " " + pro::fmt::hz (c.bwLowHz)
                              + juce::String::fromUTF8 (" – ") + pro::fmt::hz (c.bwHighHz);
            pro::drawText (g, desc, { 14.0f, 44.0f, 600.0f, pro::lineHeight (11.5f) }, pro::font (11.5f), T.muted,
                           juce::Justification::centredLeft);
        }

        //--- Maus ----------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto h = hit (e.position);
            if (h != hover)
            {
                hover = h;
                setMouseCursor (h == Hit::low || h == Hit::high ? juce::MouseCursor::DraggingHandCursor
                                : h != Hit::none ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit (const juce::MouseEvent&) override   { hover = Hit::none; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            drag = hit (e.position);
            dragSpan = span();
            for (auto* r : refsOf (drag))
            {
                r->begin();
                startValues.set (r->id(), r->plain());
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            const float fine = e.mods.isShiftDown() ? pro::interact::fineFactor : 1.0f;
            const float dx = (float) e.getDistanceFromDragStartX() * fine, dy = (float) e.getDistanceFromDragStartY() * fine;
            const auto start = [this] (pro::ParamRef& r) { return (float) startValues[r.id()]; };
            switch (drag)
            {
                case Hit::predelay: predelay.setPlain (start (predelay) + dx / tailW * dragSpan * 1000.0f); break;
                case Hit::decay:    decay.setPlain (start (decay) + dx / tailW * dragSpan); break;
                case Hit::low:
                    lowHz.setPlain (start (lowHz) * std::pow (1000.0f, dx / 292.0f));
                    lowMul.setPlain (start (lowMul) * std::pow (2.0f, -dy / 35.0f));
                    break;
                case Hit::high:
                    highHz.setPlain (start (highHz) * std::pow (1000.0f, dx / 292.0f));
                    highMul.setPlain (start (highMul) * std::pow (2.0f, -dy / 35.0f));
                    break;
                case Hit::lc: lowCut.setPlain (start (lowCut) * std::pow (1000.0f, dx / 292.0f)); break;
                case Hit::hc: highCut.setPlain (start (highCut) * std::pow (1000.0f, dx / 292.0f)); break;
                case Hit::none: break;
            }
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            for (auto* r : refsOf (drag))
                r->end();
            drag = Hit::none;
            startValues.clear();
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            for (auto* r : refsOf (hit (e.position)))
                r->reset();
        }

        juce::String getTooltip() override
        {
            const auto p = getMouseXYRelative().toFloat();
            if (decayBox().contains (p))   return pb::tr ("tip.decayFreq");
            if (p.x < tailW && p.y > 60.0f) return pb::tr ("tip.tail");
            return {};
        }

    private:
        static constexpr float tailW = 616.0f, tailH = 236.0f;
        enum class Hit { none, predelay, decay, low, high, lc, hc };

        float tx (float sec) const   { return sec / (drag == Hit::predelay || drag == Hit::decay ? dragSpan : span()) * tailW; }

        juce::String preText() const   { return pb::tr ("param.predelay") + " " + pro::fmt::ms (s.preDelayMs); }
        juce::String decayText() const { return pb::tr ("param.decay") + " " + pro::fmt::seconds (s.decaySec); }

        juce::Rectangle<float> chipAt (float x, float top, const juce::String& text) const
        {
            const auto b = pro::chipBounds ({}, text, pro::ChipStyle::accent);
            return b.withPosition (juce::jlimit (60.0f, tailW - 50.0f, x) - b.getWidth() * 0.5f, top);
        }
        juce::Rectangle<float> preChip() const    { return chipAt (tx (s.preDelayMs / 1000.0f), 66.0f, preText()); }
        juce::Rectangle<float> decayChip() const  { return chipAt (tx (s.preDelayMs / 1000.0f + s.decaySec), 96.0f, decayText()); }

        //--- Decay × Freq --------------------------------------------------------------
        static juce::Rectangle<float> decayBox()   { return { 630.0f, 64.0f, 316.0f, 190.0f }; }
        static float fx (float hz)     { return 642.0f + std::log (hz / 20.0f) / std::log (1000.0f) * 292.0f; }
        static float my (float m)      { return 160.0f - std::log2 (m) / 2.0f * 70.0f; }
        static float ey (float db)     { return 160.0f - db * 5.2f; }

        juce::String mulText (bool low) const
        {
            return pro::upper (pb::tr (low ? "label.low" : "label.high")) + " " + pro::fmt::number (low ? s.decayLowMul : s.decayHighMul, 2)
                   + juce::String::fromUTF8 (" ×");
        }

        juce::Rectangle<float> handleChip (bool low) const
        {
            const auto f = pro::font (10.0f, pro::Weight::bold, 0.0f, true);
            const float w = std::ceil (pro::textWidth (f, mulText (low)) + 14.0f + 3.0f);
            const float x = fx (low ? s.decayLowHz : s.decayHighHz);
            const float y = juce::jlimit (80.0f, 236.0f, my (low ? s.decayLowMul : s.decayHighMul));
            return { x - w * 0.5f, y - 10.0f, w, 20.0f };
        }

        juce::Rectangle<float> cutChip (bool low) const
        {
            const auto f = pro::font (9.5f, pro::Weight::bold);
            const auto t = pb::tr (low ? "label.lc" : "label.hc");
            const float w = std::ceil (pro::textWidth (f, t) + 12.0f + 2.0f);
            return { fx (low ? s.lowCutHz : s.highCutHz) - w * 0.5f, 244.0f - 8.0f, w, 16.0f };
        }

        Hit hit (juce::Point<float> p) const
        {
            if (handleChip (true).expanded (2.0f).contains (p))  return Hit::low;
            if (handleChip (false).expanded (2.0f).contains (p)) return Hit::high;
            if (cutChip (true).expanded (2.0f).contains (p))     return Hit::lc;
            if (cutChip (false).expanded (2.0f).contains (p))    return Hit::hc;
            if (decaysync.plain() < 0.5f && ! s.freeze && decayChip().expanded (2.0f).contains (p)) return Hit::decay;
            if (presync.plain() < 0.5f && preChip().expanded (2.0f).contains (p))  return Hit::predelay;
            return Hit::none;
        }

        std::vector<pro::ParamRef*> refsOf (Hit h)
        {
            switch (h)
            {
                case Hit::predelay: return { &predelay };
                case Hit::decay:    return { &decay };
                case Hit::low:      return { &lowHz, &lowMul };
                case Hit::high:     return { &highHz, &highMul };
                case Hit::lc:       return { &lowCut };
                case Hit::hc:       return { &highCut };
                case Hit::none:     break;
            }
            return {};
        }

        /** Restpegel (0..1) der Fahne nach t Sekunden bei Nachhallzeit rt (Mockup env()). */
        float env (float t, float rt) const
        {
            const float pd = s.preDelayMs / 1000.0f;
            if (t < pd)
                return 0.0f;
            const float db = s.freeze ? -6.0f : -60.0f * (t - pd) / juce::jmax (0.05f, rt);
            return std::pow (10.0f, db / 45.0f) * juce::jmin (1.0f, (t - pd) / 0.05f + 0.2f);
        }

        void paintTail (juce::Graphics& g, const pro::Look& look) const
        {
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const float sp = span(), pd = s.preDelayMs / 1000.0f;

            const float step = sp > 8.0f ? 2.0f : sp > 4.0f ? 1.0f : sp > 2.0f ? 0.5f : 0.25f;
            for (float t = step; t < sp - 0.001f; t += step)
            {
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (tx (t) - 0.5f, 0.0f, 1.0f, tailH));
                const auto label = t >= 1.0f ? (std::fmod (t, 1.0f) > 0.001f ? pro::fmt::number (t, 2) : juce::String ((int) t)) + " s"
                                             : pro::fmt::ms (t * 1000.0f);
                pro::drawText (g, label, { tx (t) + 4.0f, 240.0f, 60.0f, pro::lineHeight (10.0f) }, pro::font (10.0f, pro::Weight::semiBold, 0.0f, true),
                               T.faint, juce::Justification::centredLeft);
            }
            g.setColour (look.dark ? juce::Colours::white.withAlpha (0.025f) : juce::Colour (16, 24, 40).withAlpha (0.03f));
            g.fillRect (juce::Rectangle<float> (0.0f, 0.0f, tx (pd), tailH));

            const float rtLow = Reverb2Dsp::rt60At (150.0f, s), rtMid = Reverb2Dsp::rt60At (1000.0f, s), rtHigh = Reverb2Dsp::rt60At (6000.0f, s);
            auto tail = [&] (float rt, float amp, juce::Colour c, float alpha)
            {
                juce::Path p;
                p.startNewSubPath (tx (pd), tailH);
                float top = tailH;
                for (int i = 0; i <= 140; ++i)
                {
                    const float t = pd + (float) i / 140.0f * (sp - pd);
                    const float y = tailH - env (t, rt) * tailH * amp * 0.92f;
                    p.lineTo (tx (t), y);
                    top = juce::jmin (top, y);
                }
                p.lineTo (tailW, tailH);
                p.closeSubPath();
                g.setGradientFill (juce::ColourGradient::vertical (c.withAlpha (alpha), top, c.withAlpha (0.0f), tailH));
                g.fillPath (p);
            };
            tail (rtLow, 0.95f, BandColours::low (look.dark), look.dark ? 0.45f : 0.32f);
            tail (rtMid, 0.82f, acc, look.dark ? 0.42f : 0.34f);
            tail (rtHigh, 0.6f, BandColours::high (look.dark), look.dark ? 0.30f : 0.36f);

            // dichte Linien (späte Diffusion) und frühe Reflexionen
            juce::Path rain, early;
            const int dens = 60 + juce::roundToInt (s.lateDiffusion * 100.0f);
            for (int i = 0; i < dens; ++i)
            {
                const float u = ((float) i + 0.5f) / (float) dens, t = pd + 0.03f + u * (sp - pd);
                const float r = 0.35f + 0.65f * std::abs (std::sin ((float) i * 12.9898f + rainPhase));
                const float h = env (t, rtMid) * tailH * 0.82f * 0.92f * r;
                rain.startNewSubPath (tx (t), tailH);
                rain.lineTo (tx (t), tailH - h);
            }
            g.setColour (acc.withAlpha (look.dark ? 0.45f : 0.4f));
            g.strokePath (rain, juce::PathStrokeType (1.2f));

            const int n = 6 + juce::roundToInt (s.diffusion * 100.0f / 8.0f);
            for (int i = 0; i < n; ++i)
            {
                const float t = pd + 0.004f + (float) i * 0.011f * (1.0f + 0.5f * std::sin ((float) i * 2.3f));
                const float h = tailH * (0.7f - (float) i * 0.035f) * (0.8f + 0.2f * std::cos ((float) i * 1.7f));
                early.startNewSubPath (tx (t), tailH);
                early.lineTo (tx (t), tailH - juce::jmax (8.0f, h));
            }
            g.setColour (look.dark ? juce::Colours::white.withAlpha (0.55f) : juce::Colour (32, 35, 39).withAlpha (0.45f));
            g.strokePath (early, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            juce::Path line;
            for (int i = 0; i <= 140; ++i)
            {
                const float t = pd + (float) i / 140.0f * (sp - pd);
                const float y = tailH - env (t, rtMid) * tailH * 0.82f * 0.92f;
                if (i == 0) line.startNewSubPath (tx (t), y); else line.lineTo (tx (t), y);
            }
            pro::strokeGlow (g, line, acc, 0.0f, 7.0f, 0.16f);
            g.setColour (look.lineColour());
            g.strokePath (line, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            const float play = std::fmod (playSec, sp * 1.1f);
            g.setColour (T.muted.withAlpha (0.5f));
            g.fillRect (juce::Rectangle<float> (tx (play) - 0.5f, 0.0f, 1.0f, tailH));

            pro::drawChip (g, preChip().getTopLeft(), preText(), look, presync.plain() < 0.5f ? pro::ChipStyle::accent : pro::ChipStyle::dashed);
            pro::drawChip (g, decayChip().getTopLeft(), s.freeze ? pro::upper (pb::tr ("param.freeze")) : decayText(), look,
                           decaysync.plain() < 0.5f && ! s.freeze ? pro::ChipStyle::accent : pro::ChipStyle::dashed);
        }

        void paintDecayFreq (juce::Graphics& g, const pro::Look& look) const
        {
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto box = decayBox();
            g.setColour (look.dark ? juce::Colour (12, 14, 16).withAlpha (0.6f) : juce::Colours::white.withAlpha (0.75f));
            g.fillRoundedRectangle (box, 10.0f);
            g.setColour (T.line2);
            g.drawRoundedRectangle (box.reduced (0.5f), 10.0f, 1.0f);

            for (float hz : { 100.0f, 1000.0f, 10000.0f })
            {
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (fx (hz) - 0.5f, 70.0f, 1.0f, 178.0f));
            }
            g.setColour (T.grid2);
            g.fillRect (juce::Rectangle<float> (636.0f, 159.5f, 304.0f, 1.0f));

            // Post-EQ (gestrichelt): Low/High Cut 12 dB/Okt., Shelves und Glocke wie im DSP
            auto eqDb = [this] (float hz)
            {
                const float l = 1.0f / (1.0f + std::pow (hz / Reverb2Dsp::eqLowHz, 2.0f));
                const float h = 1.0f - 1.0f / (1.0f + std::pow (hz / Reverb2Dsp::eqHighHz, 2.0f));
                const float q = 0.9f * (hz / s.eqMidHz - s.eqMidHz / hz);
                return -10.0f * std::log10 (1.0f + std::pow (s.lowCutHz / hz, 4.0f)) - 10.0f * std::log10 (1.0f + std::pow (hz / s.highCutHz, 4.0f))
                       + s.eqLowDb * l + s.eqHighDb * h + s.eqMidDb / (1.0f + q * q);
            };
            // Decay × Freq: Nachhallzeit mit Decay-EQ geteilt durch die ohne (Vielfaches je Frequenz)
            auto flat = s;
            flat.decayLowMul = flat.decayHighMul = 1.0f;
            auto mulAt = [&] (float hz) { return s.freeze ? 1.0f : Reverb2Dsp::rt60At (hz, s) / juce::jmax (0.01f, Reverb2Dsp::rt60At (hz, flat)); };

            juce::Path dc, eq;
            for (int i = 0; i <= 120; ++i)
            {
                const float hz = 20.0f * std::pow (1000.0f, (float) i / 120.0f);
                const float yd = juce::jlimit (70.0f, 246.0f, my (mulAt (hz))), ye = juce::jlimit (70.0f, 246.0f, ey (eqDb (hz)));
                if (i == 0) { dc.startNewSubPath (fx (hz), yd); eq.startNewSubPath (fx (hz), ye); }
                else        { dc.lineTo (fx (hz), yd); eq.lineTo (fx (hz), ye); }
            }
            juce::Path eqDashed;
            const float dash[] = { 4.0f, 4.0f };
            juce::PathStrokeType (1.4f).createDashedStroke (eqDashed, eq, dash, 2);
            g.setColour (T.muted);
            g.fillPath (eqDashed);

            juce::Path fill (dc);
            fill.lineTo (fx (20000.0f), 160.0f);
            fill.lineTo (fx (20.0f), 160.0f);
            fill.closeSubPath();
            g.setColour (acc.withAlpha (0.16f));
            g.fillPath (fill);
            pro::strokeGlow (g, dc, acc, 0.0f, 6.0f, 0.16f);
            g.setColour (look.lineColour());
            g.strokePath (dc, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            const auto small = pro::font (9.5f, pro::Weight::semiBold, 0.0f, true);
            pro::drawText (g, pro::upper (pb::tr ("label.decayFreq")), { 642.0f, 72.0f, 200.0f, pro::lineHeight (9.5f) },
                           pro::font (9.5f, pro::Weight::bold, 0.12f), T.muted, juce::Justification::centredLeft);
            const auto rt = s.freeze ? pro::upper (pb::tr ("param.freeze"))
                                     : juce::String ("RT60 @ 1 kHz ") + pro::fmt::seconds (Reverb2Dsp::rt60At (1000.0f, s));
            pro::drawText (g, rt, { 798.0f, 72.0f, 140.0f, pro::lineHeight (9.5f) }, pro::font (9.5f, pro::Weight::bold, 0.0f, true), T.text,
                           juce::Justification::centredRight);
            for (auto [hz, text] : { std::pair<float, const char*> { 100.0f, "100" }, { 1000.0f, "1k" }, { 10000.0f, "10k" } })
                pro::drawText (g, text, { fx (hz) + 3.0f, 236.0f - 3.0f, 30.0f, pro::lineHeight (9.5f) }, small, T.faint, juce::Justification::centredLeft);
            pro::drawText (g, juce::String::fromUTF8 ("×2"), { 908.0f, 122.0f, 30.0f, pro::lineHeight (9.5f) }, small, T.faint, juce::Justification::centredRight);
            pro::drawText (g, juce::String::fromUTF8 ("×½"), { 908.0f, 186.0f, 30.0f, pro::lineHeight (9.5f) }, small, T.faint, juce::Justification::centredRight);

            const auto bg = look.dark ? juce::Colour (0xff16181b) : juce::Colours::white;
            for (bool low : { true, false })
            {
                const auto r = handleChip (low);
                const bool hot = hover == (low ? Hit::low : Hit::high) || drag == (low ? Hit::low : Hit::high);
                g.setColour (bg);
                g.fillRoundedRectangle (r, 10.0f);
                g.setColour (acc);
                g.drawRoundedRectangle (r.reduced (0.75f), 9.25f, hot ? 2.0f : 1.5f);
                pro::drawText (g, mulText (low), r, pro::font (10.0f, pro::Weight::bold, 0.0f, true), T.text);

                const auto c = cutChip (low);
                g.setColour (bg);
                g.fillRoundedRectangle (c, 8.0f);
                const bool cutHot = hover == (low ? Hit::lc : Hit::hc) || drag == (low ? Hit::lc : Hit::hc);
                g.setColour (cutHot ? acc : T.line2);
                g.drawRoundedRectangle (c.reduced (0.5f), 7.5f, 1.0f);
                pro::drawText (g, pb::tr (low ? "label.lc" : "label.hc"), c, pro::font (9.5f, pro::Weight::bold), T.muted);
            }

            // Wert-Chip beim Ziehen eines Griffs
            if (drag == Hit::low || drag == Hit::high || drag == Hit::lc || drag == Hit::hc)
            {
                juce::String text;
                if (drag == Hit::low)       text = pro::fmt::hz (s.decayLowHz);
                else if (drag == Hit::high) text = pro::fmt::hz (s.decayHighHz);
                else if (drag == Hit::lc)   text = pb::tr ("param.lowcut") + " " + pro::fmt::hz (s.lowCutHz);
                else                        text = pb::tr ("param.highcut") + " " + pro::fmt::hz (s.highCutHz);
                const auto anchor = drag == Hit::low || drag == Hit::high ? handleChip (drag == Hit::low) : cutChip (drag == Hit::lc);
                const auto cb = pro::chipBounds ({}, text, pro::ChipStyle::accent);
                const float x = juce::jlimit (box.getX() + 6.0f, box.getRight() - 6.0f - cb.getWidth(), anchor.getCentreX() - cb.getWidth() * 0.5f);
                pro::drawChip (g, { x, anchor.getY() - 28.0f }, text, look);
            }
        }

        pro::ParamRef predelay, decay, presync, decaysync, lowMul, lowHz, highMul, highHz, lowCut, highCut;
        Hit hover = Hit::none, drag = Hit::none;
        float dragSpan = 1.0f;
        juce::NamedValueSet startValues;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        Editor (pb::Processor& p, std::function<Reverb2Dsp::Settings()> readSettings)
            : pro::Editor (p, pro::accentFor ("Reverb 2")), settings (std::move (readSettings)), params (p.params), display (p.params),
              era (p.params, "era", "param.era"), room (p.params, "roomtype", "param.roomtype"), freezeButton (p.params),
              decay (p.params, "decay"),
              decaySync (p.params, "decaysync", "param.presync", 48.0f), preSync (p.params, "presync", "param.presync", 48.0f),
              preDelay (p.params, "predelay", 62), size (p.params, "size", 62), distance (p.params, "distance", 62), mix (p.params, "mix", 62),
              lockMix (p.params, "mixlock", "param.mixlock", true), fifth (p.params, "shimfifth", "label.fifth", false),
              decayColor ("label.decayColor"), postEq ("label.postEq"),
              dLow (p.params, "dlowmul", 64), dLowF (p.params, "dlowfreq", 64), dHigh (p.params, "dhighmul", 64), dHighF (p.params, "dhighfreq", 64),
              lowCut (p.params, "lowcut", 64), eqLow (p.params, "eqlow", 64), eqMidF (p.params, "eqmidfreq", 64), eqMid (p.params, "eqmid", 64),
              eqHigh (p.params, "eqhigh", 64), highCut (p.params, "highcut", 64),
              earlyDiff (p.params, "diffusion", 76), lateDiff (p.params, "latediff", 76), damping (p.params, "damping", 76),
              width (p.params, "width", 76), modulation (p.params, "modulation", 76), ducking (p.params, "ducking", 76),
              gate (p.params, "gate", 76), shimmer (p.params, "shimmer", 76), drive (p.params, "drive", 76)
        {
            auto& c = content();
            c.addAndMakeVisible (display);
            c.addAndMakeVisible (shade);
            c.addAndMakeVisible (rule);
            for (auto* comp : std::initializer_list<juce::Component*> { &era, &room, &legend, &freezeButton, &decay, &decaySync, &preSync,
                                                                        &preDelay, &size, &distance, &mix, &lockMix, &tabs })
                c.addAndMakeVisible (comp);
            for (int t = 0; t < 3; ++t)
                for (auto* comp : tabControls (t))
                    c.addChildComponent (comp);

            for (auto* d : { &era, &room })
                d->setFontSize (13.0f);
            room.setTooltipKey ("tip.roomType");
            decaySync.setTooltipKey ("tip.decaySync");
            lockMix.setTooltipKey ("tip.mixlock");
            fifth.setTooltipKey ("tip.fifth");

            auto mulFormat = [] (float v) { return pro::fmt::number (v, 2) + juce::String::fromUTF8 (" ×"); };
            dLow.setFormatter (mulFormat);
            dHigh.setFormatter (mulFormat);
            dLowF.setCaptionKey ("label.lowFreq");
            dHighF.setCaptionKey ("label.highFreq");
            earlyDiff.setCaptionKey ("label.earlyDiff");
            lateDiff.setCaptionKey ("label.lateDiff");

            tabs.keys = { "tab.tone", "tab.space", "tab.effects" };
            tabs.onSelect = [this] (int t) { showTab (t); };
            setHintKey ("hint.reverb");
            setFooterItems ({ { "output", "param.output" } });

            // Editor-Bild der Reiter: PB_DEMO_VIEW=space / effects
            const auto view = juce::SystemStats::getEnvironmentVariable ("PB_DEMO_VIEW", {});
            showTab (view == "space" ? 1 : view == "effects" ? 2 : 0);
            layoutContent();
            tick();
        }

    protected:
        void layoutContent() override
        {
            // Konsole: 262 hoch am unteren Rand des Inhalts (Oberkante 258), Maße aus Reverb2.dc.html
            constexpr int top = contentH - 262;
            display.setBounds (0, 0, designW, contentH);
            shade.setBounds (0, top, designW, 262);
            rule.setBounds (150, top + 168, designW - 16 - 150, 1);

            // Kopf der Anzeige: Era und Room Type links, Legende und Freeze rechts
            auto dropW = [] (pro::Dropdown&, const juce::String& capKey, const juce::StringArray& values)
            {
                float vw = 58.0f;
                for (auto& v : values)
                    vw = juce::jmax (vw, pro::textWidth (pro::font (13.0f, pro::Weight::bold), v));
                return (int) std::ceil (12.0f + pro::textWidth (pro::font (10.5f, pro::Weight::bold, 0.13f), pro::upper (pb::tr (capKey)))
                                        + 10.0f + vw + 10.0f + 10.0f + 10.0f + 4.0f);
            };
            const int ew = dropW (era, "param.era", pro::ParamRef (params, "era").choices());
            const int rw = dropW (room, "param.roomtype", pro::ParamRef (params, "roomtype").choices());
            era.setBounds (14, 10, ew, 28);
            room.setBounds (14 + ew + 8, 10, rw, 28);
            const int fw = freezeButton.preferredWidth(), lw = legend.preferredWidth();
            freezeButton.setBounds (designW - 14 - fw, 13, fw, 22);
            legend.setBounds (designW - 14 - fw - 8 - lw, 13, lw, 22);

            decay.setTopCentre (84, top + 0);
            decaySync.setTopCentre (84, top + 146);
            preDelay.setTopCentre (260, top + 25);
            preSync.setTopCentre (260, top + 124);
            size.setTopCentre (420, top + 25);
            distance.setTopCentre (580, top + 25);
            mix.setTopCentre (740, top + 25);
            lockMix.setTopCentre (880, top + 52);
            tabs.setBounds (22, top + 172, 120, 3 * 23);

            int i = 0;
            for (auto* a : { &dLow, &dLowF, &dHigh, &dHighF, &lowCut, &eqLow, &eqMidF, &eqMid, &eqHigh, &highCut })
            {
                a->setTopCentre (196 + i * 77 + (i >= 4 ? 14 : 0), top + 192);
                ++i;
            }
            decayColor.setBounds (196 - 34, top + 174, 4 * 77 - 10, 16);
            postEq.setBounds (196 + 4 * 77 + 14 - 34, top + 174, 6 * 77 - 10, 16);
            i = 0;
            for (auto* a : { &earlyDiff, &lateDiff, &damping, &width, &modulation, &ducking })
                a->setTopCentre (232 + 104 * i++, top + 186);
            i = 0;
            for (auto* a : { &gate, &shimmer, &drive })
                a->setTopCentre (232 + 104 * i++, top + 186);
            fifth.setTopCentre (544, top + 190);
        }

        void tick() override
        {
            if (settings)
                display.s = settings();
            display.playSec += 1.0f / 30.0f;
            if (! display.s.freeze)
                display.rainPhase += 0.0625f;   // Mockup: 0,15 je 80 ms
            display.repaint (0, 0, designW, 258);

            decay.setActive (pro::ParamRef (params, "decaysync").plain() < 0.5f);
            preDelay.setActive (pro::ParamRef (params, "presync").plain() < 0.5f);
            applyEraAccent();
        }

        void lookChanged() override   { applyEraAccent(); }

    private:
        /** Jede Ära färbt das Plugin um: Akzent des Inhalts und des Fensters (Kopf, Leuchtschiene). */
        void applyEraAccent()
        {
            const auto a = eraAccent (display.s.era);
            bool changed = false;
            for (auto* comp = &content(); comp != nullptr; comp = comp->getParentComponent())
                if (auto* h = dynamic_cast<pro::LookHolder*> (comp))
                    if (h->look.accent.dark != a.dark || h->look.accent.light != a.light)
                    {
                        h->look = pro::Look::make (h->look.dark, a, h->look.bypassed);
                        changed = true;
                    }
            if (changed && content().getParentComponent() != nullptr)
                content().getParentComponent()->repaint();
        }

        std::vector<juce::Component*> tabControls (int t)
        {
            if (t == 0) return { &decayColor, &postEq, &dLow, &dLowF, &dHigh, &dHighF, &lowCut, &eqLow, &eqMidF, &eqMid, &eqHigh, &highCut };
            if (t == 1) return { &earlyDiff, &lateDiff, &damping, &width, &modulation, &ducking };
            return { &gate, &shimmer, &drive, &fifth };
        }

        void showTab (int t)
        {
            for (int i = 0; i < 3; ++i)
                for (auto* comp : tabControls (i))
                    comp->setVisible (i == t);
            tabs.selected = t;
            tabs.repaint();
        }

        std::function<Reverb2Dsp::Settings()> settings;
        juce::AudioProcessorValueTreeState& params;
        Display display;
        pro::ConsoleShade shade;
        Rule rule;
        pro::Dropdown era, room;
        Legend legend;
        FreezeButton freezeButton;
        pro::RingKnob decay;
        StepField decaySync, preSync;
        pro::Knob preDelay, size, distance, mix;
        Tag lockMix, fifth;
        TabList tabs;
        GroupLabel decayColor, postEq;
        Arc dLow, dLowF, dHigh, dHighF, lowCut, eqLow, eqMidF, eqMid, eqHigh, highCut;
        Arc earlyDiff, lateDiff, damping, width, modulation, ducking;
        Arc gate, shimmer, drive;
    };
}
