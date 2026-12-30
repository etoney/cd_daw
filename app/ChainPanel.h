#pragma once
// The selected track's chain: what's on the track, its effects in order. Each effect is a card: folded, one line with
// a live reading; open, a picture of what it's doing (the EQ's curve, Flatliner's line, Dead Air's view of the noise,
// the echoes, the reverb's tail, how much a compressor turns down), ring knobs for its settings and buttons for its
// choices. Under each card, the level coming out of it. The spectrum of what you hear stays pinned under the chain.
#include "Session.h"
#include "NeonTheme.h"
#include "PreviewPlayer.h"

namespace cdd
{
inline const juce::String midDot = juce::String::fromUTF8 ("  \xc2\xb7  ");   // a separator: "Iron Plate  ·  2.4 s"
inline juce::String timeLabel (double s)
{
    s = juce::jmax (0.0, s);
    return juce::String ((int) (s / 60.0)) + ":" + juce::String::formatted ("%04.1f", std::fmod (s, 60.0));
}

/** What an EQ does to each frequency, 20 Hz to 20 kHz (the EQ card's picture). */
struct EqResponse
{
    static double db (CDEffect& eq, double hz, double sr = 48000.0)
    {
        auto* e = dynamic_cast<EqEffect*> (&eq);
        if (e == nullptr) return 0.0;
        float v[19];
        e->settingsInto (v);
        double mag = 1.0;
        for (int b = 0; b < 8; ++b)
        {
            if ((b == 0 && v[1] <= 20.5f) || (b == 7 && v[18] >= 19990.0f)) continue;
            mag *= EqEffect::band (b, v, sr)->getMagnitudeForFrequency (hz, sr);
        }
        return juce::Decibels::gainToDecibels (mag, -60.0);
    }
};

class EffectCard : public juce::Component
{
public:
    static constexpr int headH = 40, knobW = 72, knobH = 76, choiceH = 30, pictureH = 92, meterH = 20;
    /** Which cards are open, by effect (kept while the chain is rebuilt or another track is shown). */
    static std::set<juce::String>& openIds() { static std::set<juce::String> s; return s; }
    std::function<void()> onResize;

    EffectCard (CDEffect& f, int number, juce::Colour trackColour) : fx (&f), num (number), colour (trackColour)
    {
        for (auto* b : { &onBtn, &upBtn, &downBtn, &removeBtn }) addChildComponent (*b);
        onBtn.setClickingTogglesState (true);
        onBtn.getProperties().set ("redOn", true);
        onBtn.setToggleState (f.isEnabled(), juce::dontSendNotification);
        onBtn.onClick = [this] { undoStep(); fx->setOn (onBtn.getToggleState()); repaint(); };
        onBtn.setTooltip ("On / off");
        upBtn.setTooltip ("Earlier in the chain");
        downBtn.setTooltip ("Later in the chain");
        removeBtn.setTooltip ("Remove this effect");
        upBtn.onClick = [this] { undoStep(); Session::moveEffect (*fx, num - 2); };
        downBtn.onClick = [this] { undoStep(); Session::moveEffect (*fx, num); };
        removeBtn.onClick = [this]
        {
            auto f = fx;
            juce::MessageManager::callAsync ([f] { f->edit.getUndoManager().beginNewTransaction ("Remove effect"); Session::removeOnPurpose (*f); });   // you took it out: REFINE leaves it out
        };
        if (f.keyed())
        {   // what it listens to
            addChildComponent (key);
            key.setTooltip (juce::String (f.kind()) == "ducker" ? "The track it listens to: the bass ducks while this track (the kick) hits"
                                                                 : "The track it listens to: these bands are cut while that track (the vocal) is busy in them");
            fillKeys();
            key.onChange = [this]
            {
                const int i = key.getSelectedItemIndex();
                fx->edit.getUndoManager().beginNewTransaction ("Key");
                Session::setKey (*fx, i <= 0 || i - 1 >= keyTracks.size() ? nullptr : keyTracks[i - 1]);
            };
        }
        auto& defs = f.getParamDefs();
        for (int i = 0; i < (int) defs.size(); ++i)
        {
            auto& d = defs[(size_t) i];
            const juce::String id (d.id), unit (d.unit);
            if (id == "mix" && kind() == "trim") continue;   // a trim has no wet/dry
            const auto choices = juce::StringArray::fromTokens (unit, "|", "");
            if (choices.size() > 1)
            {   // a choice: a row of buttons, or a list when the names wouldn't fit in a row (the reverb's fifteen spaces)
                auto* row = choiceRows.add (new ChoiceRow());
                row->param = i; row->label = d.name;
                int letters = 0;
                for (auto& c : choices) letters += juce::jmax (3, c.length()) + 2;
                if (letters > 64)
                {
                    row->list = std::make_unique<juce::ComboBox>();
                    auto& box = *row->list;
                    if (kind() == "reverb" && id == "space" && choices.size() == after::numBuiltInSpaces())
                    {   // the studio spaces first, each with what it's for; then the first eight
                        box.addSectionHeading ("STUDIO SPACES");
                        for (int c = after::kFirstStudioSpace; c < choices.size(); ++c)
                            box.addItem (choices[c] + midDot + juce::String (after::studio::defs()[(size_t) (c - after::kFirstStudioSpace)].use), c + 1);
                        box.addSeparator();
                        box.addSectionHeading ("THE FIRST EIGHT");
                        for (int c = 0; c < after::kFirstStudioSpace; ++c) box.addItem (choices[c], c + 1);
                    }
                    else for (int c = 0; c < choices.size(); ++c) box.addItem (choices[c], c + 1);
                    box.onChange = [this, i, rowPtr = row]
                    {
                        const int picked = rowPtr->list->getSelectedId() - 1;
                        if (picked < 0 || picked == juce::roundToInt (fx->stored (i))) return;
                        undoStep(); fx->set (i, (float) picked);
                        refresh();
                    };
                    addChildComponent (box);
                    continue;
                }
                for (int c = 0; c < choices.size(); ++c)
                {
                    auto* b = row->buttons.add (new juce::TextButton (choices[c].toUpperCase()));
                    b->setClickingTogglesState (false);
                    b->getProperties().set ("accent", (juce::int64) neo::teal.getARGB());
                    b->onClick = [this, i, c]
                    {
                        undoStep(); fx->set (i, (float) c);
                        if (juce::String (fx->getParamDefs()[(size_t) i].id) == "mode")
                        {
                            if (auto* co = dynamic_cast<CompressorEffect*> (fx.get())) co->modeChosen();
                            if (auto* sa = dynamic_cast<SaturationEffect*> (fx.get())) sa->modeChosen();
                        }
                        if (juce::String (fx->getParamDefs()[(size_t) i].id) == "character")
                            if (auto* eq = dynamic_cast<EqEffect*> (fx.get())) eq->characterChosen();
                        refresh();
                    };
                    addChildComponent (b);
                }
                continue;
            }
            auto* k = knobs.add (new Knob());
            k->param = i;
            k->label = id == "mix" ? juce::String ("MIX") : juce::String (d.name).upToFirstOccurrenceOf (" (", false, false).toUpperCase();
            if (kind() == "eq" && id != "mix")   // the band is chosen above: name what the knob does
                k->label = id == "highpass_hz" ? "HIGH-PASS" : id == "lowpass_hz" ? "LOW-PASS" : id.endsWith ("_hz") ? "FREQ" : id.endsWith ("_db") ? "GAIN" : "WIDTH";
            auto& s = k->slider;
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            s.setScrollWheelEnabled (false);   // scrolling the chain never turns a knob
            s.setRange (d.min, d.max, unit == "key" || unit == "voices" ? 1.0 : 0.0);   // the key: whole notes; voices: whole voices
            if (d.mid > d.min && d.mid < d.max) s.setSkewFactorFromMidPoint (d.mid);
            const bool fraction = d.max <= 1.5f;
            s.textFromValueFunction = [unit, fraction] (double v)
            {
                if (unit == "key") { static const char* k[] { "SONG'S", "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
                                     return juce::String (k[juce::jlimit (0, 12, juce::roundToInt (v))]); }
                if (unit == "cents") return juce::String (juce::roundToInt (v)) + " cents";
                if (unit == "voices") return juce::String (juce::roundToInt (v)) + " VOICES";
                if (unit == "%") return juce::String (juce::roundToInt (fraction ? v * 100 : v)) + "%";
                if (unit == "Hz" && v >= 1000) return juce::String (v / 1000.0, v >= 10000 ? 1 : 2) + " kHz";
                return juce::String (v, std::abs (v) < 10 ? 1 : 0) + (unit.isEmpty() ? "" : " " + unit);
            };
            s.setDoubleClickReturnValue (true, d.def);
            s.setTooltip (juce::String (d.name) + " (double-click: back to " + s.getTextFromValue (d.def) + ")");
            s.getProperties().set ("accent0", (juce::int64) (id == "mix" ? neo::magenta : neo::teal).getARGB());
            s.getProperties().set ("accent1", (juce::int64) (id == "mix" ? neo::magenta : neo::cyan).getARGB());
            s.setValue (f.stored (i), juce::dontSendNotification);
            s.onDragStart = [this] { undoStep(); };
            s.onValueChange = [this, k] { fx->set (k->param, (float) k->slider.getValue()); repaint(); };
            addChildComponent (s);
        }
        if (kind() == "eq")
        {   // the EQ's bands, one at a time
            for (auto* b : { "HP", "LO", "M1", "M2", "M3", "M4", "HI" })
            {
                auto* btn = bandBtns.add (new juce::TextButton (b));
                btn->getProperties().set ("accent", (juce::int64) neo::teal.getARGB());
                btn->onClick = [this, n = bandBtns.size() - 1] { band = n; showBand(); layout(); };
                addChildComponent (btn);
            }
            showBand();
        }
        open = openIds().count (fx->itemID.toString()) > 0;
        layout();
    }

    CDEffect* getEffect() { return fx.get(); }
    /** A brief amber glow round the card (it was just opened from its label on the track). */
    void flash() { flashUntil = juce::Time::getMillisecondCounter() + 1200; repaint(); }
    juce::String kind() const { return juce::String (fx->kind()); }
    bool isOpen() const { return open; }
    void setOpen (bool o)
    {
        open = o;
        if (o) openIds().insert (fx->itemID.toString()); else openIds().erase (fx->itemID.toString());
        layout();
        if (onResize) onResize();
    }

    void fillKeys()
    {
        key.clear (juce::dontSendNotification);
        keyTracks.clear();
        key.addItem (kind() == "ducker" ? "(no key: off)" : "(itself)", 1);
        for (auto* t : te::getAudioTracks (fx->edit))
            if (t != fx->getOwnerTrack()) { keyTracks.add (t); key.addItem (t->getName(), keyTracks.size() + 1); }
        auto* k = Session::keyOf (*fx);
        key.setSelectedItemIndex (k != nullptr ? keyTracks.indexOf (k) + 1 : 0, juce::dontSendNotification);
    }

    /** Follows the session (after an undo, or Claude's change). */
    void refresh()
    {
        onBtn.setToggleState (fx->isEnabled(), juce::dontSendNotification);
        if (fx->keyed() && ! key.isPopupActive()) fillKeys();
        for (auto* k : knobs)
            if (! k->slider.isMouseButtonDown()) k->slider.setValue (fx->stored (k->param), juce::dontSendNotification);
        for (auto* row : choiceRows)
        {
            const int sel = juce::roundToInt (fx->stored (row->param));
            for (int c = 0; c < row->buttons.size(); ++c) row->buttons[c]->setToggleState (c == sel, juce::dontSendNotification);
            if (row->list != nullptr && ! row->list->isPopupActive()) row->list->setSelectedId (sel + 1, juce::dontSendNotification);
        }
        repaint();
    }
    /** 20 times a second: the live readings and pictures. */
    void tick()
    {
        const float in = fx->inDb(), out = fx->outDb();
        const float change = in > -70.0f ? juce::jlimit (-24.0f, 12.0f, out - in) : 0.0f;
        history[(size_t) histPos] = isRider() ? ((RiderEffect*) fx.get())->rideDb() : change;
        histPos = (histPos + 1) % (int) history.size();
        repaint();
    }

    int heightFor (bool withMeter) const { return bodyHeight() + (withMeter ? meterH : 0); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.getMouseDownY() < headH && e.mouseWasClicked()) setOpen (! open);   // the header folds and opens it
    }

    void paint (juce::Graphics& g) override
    {
        const bool on = fx->isEnabled();
        auto card = getLocalBounds().withHeight (bodyHeight()).toFloat().reduced (1.0f);
        neo::drawPanel (g, card, 8.0f);
        if (open) { g.setColour (neo::teal.withAlpha (on ? 0.8f : 0.3f)); g.drawRoundedRectangle (card.reduced (0.5f), 8.0f, 1.2f); }
        if (const auto now = juce::Time::getMillisecondCounter(); now < flashUntil)
        {   // fading out over the glow's time
            const float a = (float) (flashUntil - now) / 1200.0f;
            g.setColour (neo::amber.withAlpha (0.9f * a)); g.drawRoundedRectangle (card.reduced (0.5f), 8.0f, 2.5f);
        }
        else if (! on) { g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (card, 8.0f); }

        // header: number, name, live reading, lamp, chevron
        auto head = juce::Rectangle<int> (0, 0, getWidth(), headH).reduced (10, 0);
        const auto titleCol = ! on ? neo::textFaint : open ? neo::cyan : neo::text;
        g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain)));
        g.setColour (open ? neo::cyan : neo::textFaint);
        g.drawText (juce::String (num), head.removeFromLeft (16), juce::Justification::centredLeft);
        auto name = fx->getName();
        juce::String sub;
        if (name.containsChar ('(')) { sub = name.fromFirstOccurrenceOf ("(", false, false).upToFirstOccurrenceOf (")", false, false); name = name.upToFirstOccurrenceOf ("(", false, false).trim(); }
        if (kind() == "leveler") sub = "leveler";
        if (kind() == "deadair") sub = "guitar gate";
        const int stage = (int) fx->state.getProperty ("cdMasterStage", -1);
        if ((bool) fx->state.getProperty ("cdMastering", false)) sub = stage > 0 ? "stage " + juce::String (stage) : "mastering";
        // right side first: chevron, lamp (and the buttons when open)
        auto right = head.removeFromRight (open ? 150 : 22);
        if (! open)
        {
            juce::Path chev; const float cx = (float) right.getCentreX(), cy = (float) right.getCentreY();
            chev.startNewSubPath (cx - 4, cy - 2); chev.lineTo (cx, cy + 2); chev.lineTo (cx + 4, cy - 2);
            g.setColour (neo::textDim); g.strokePath (chev, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            auto lamp = head.removeFromRight (16).toFloat();
            neo::drawLamp (g, lamp.getCentre(), 3.5f, on ? neo::teal : neo::textFaint, on);
        }
        g.setFont (neo::caps (11.5f)); g.setColour (titleCol);
        const int nameW = juce::jmin (head.getWidth(), juce::GlyphArrangement::getStringWidthInt (neo::caps (11.5f), name.toUpperCase()) + 6);
        g.drawText (name.toUpperCase(), head.removeFromLeft (nameW), juce::Justification::centredLeft, true);
        if (sub.isNotEmpty())
        {
            g.setFont (neo::font (10.5f)); g.setColour (neo::textDim);
            const int sw = juce::GlyphArrangement::getStringWidthInt (neo::font (10.5f), sub) + 8;
            g.drawText (sub, head.removeFromLeft (juce::jmin (sw, head.getWidth())), juce::Justification::centredLeft, true);
        }
        if (! open || head.getWidth() > 110) drawReading (g, head.reduced (4, 0), on);

        if (fx->isSectionEffect())
        {   // works on part of the track: where
            juce::StringArray parts;
            for (auto& r : fx->sections()) parts.add (timeLabel (r.getStart()) + "-" + timeLabel (r.getEnd()));
            g.setFont (neo::caps (8.0f)); g.setColour (neo::amber);
            g.drawText ("ONLY " + parts.joinIntoString (", "), juce::Rectangle<int> (26, headH - 11, getWidth() - 36, 10), juce::Justification::centredLeft, true);
        }
        if (open)
        {
            if (fx->keyed())
            {
                g.setFont (neo::font (11.0f)); g.setColour (neo::amber);
                g.drawText (kind() == "ducker" ? "Ducks under" : "Makes room for", keyArea.withWidth (96), juce::Justification::centredLeft);
            }
            if (! pictureArea.isEmpty()) drawPicture (g, pictureArea.toFloat());
            for (auto* row : choiceRows)
            {
                g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
                g.drawText (row->label.toUpperCase(), row->area.withWidth (80), juce::Justification::centredLeft, true);
            }
            if (! bandBtns.isEmpty())
            {
                g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
                g.drawText ("BAND", bandArea.withWidth (40), juce::Justification::centredLeft);
            }
            for (auto* k : knobs)
            {
                if (! k->slider.isVisible()) continue;
                auto b = k->slider.getBounds();
                g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 10.5f, juce::Font::plain)));
                g.setColour (neo::text);
                g.drawText (k->slider.getTextFromValue (k->slider.getValue()), b.getX() - 10, b.getBottom() + 1, b.getWidth() + 20, 13, juce::Justification::centred);
                g.setFont (neo::caps (8.0f)); g.setColour (neo::textFaint);
                g.drawText (k->label, b.getX() - 12, b.getBottom() + 14, b.getWidth() + 24, 11, juce::Justification::centred, true);
            }
        }
        if (showMeter)
        {   // the level coming out of this effect
            auto m = juce::Rectangle<int> (0, bodyHeight(), getWidth(), meterH).reduced (14, 0);
            g.setColour (neo::edgeHi); g.drawVerticalLine (m.getX() + 4, (float) m.getY(), (float) m.getBottom());
            m.removeFromLeft (14);
            const float db = fx->outDb();
            auto bar = m.removeFromLeft (90).withSizeKeepingCentre (90, 4).toFloat();
            g.setColour (juce::Colour (0xff1c1c20)); g.fillRoundedRectangle (bar, 2.0f);
            const float v = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
            g.setColour (db > -6.0f ? neo::bad : db > -14.0f ? neo::amber : neo::good);
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * v), 2.0f);
            g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 10.0f, juce::Font::plain)));
            g.setColour (neo::textDim);
            g.drawText (db < -90.0f ? juce::String ("-") : juce::String (db, 1) + " dB", m.withTrimmedLeft (8), juce::Justification::centredLeft);
        }
    }

    void resized() override { layout(); }
    bool showMeter = true;

private:
    struct Knob { juce::Slider slider; int param = 0; juce::String label; };
    struct ChoiceRow { int param = 0; juce::String label; juce::OwnedArray<juce::TextButton> buttons; std::unique_ptr<juce::ComboBox> list; juce::Rectangle<int> area; };

    bool isRider() const { return kind() == "leveler"; }
    bool hasPicture() const
    {
        static const juce::StringArray kinds { "eq", "ms-eq", "pitch", "leveler", "deadair", "delay", "reverb", "chorus", "compressor", "saturation", "limiter", "clipper", "dominatrix",
                                               "de-esser", "multiband", "ducker", "dynamic-eq", "gate", "transient", "resonance", "denoise" };
        return kinds.contains (kind());
    }
    float param (const char* id) const { return fx->stored (fx->indexOf (id)); }
    /** The reverb's tail: "1.5 s", or "3 beats" when it follows the tempo (whole: the seconds and the pre-delay's note too). */
    juce::String reverbTail (bool whole) const
    {
        auto* rv = (ReverbEffect*) fx.get();
        const auto t = rv->timingNow();
        const auto beats = rv->tailInBeats(), secs = juce::String (t.decay, 1) + " s";
        if (beats.isEmpty()) return whole ? secs + " tail" : secs;
        return whole ? "gone in " + beats + midDot + secs + (juce::String (t.preNote).isEmpty() ? juce::String() : midDot + "pre " + t.preNote) : beats;
    }
    juce::String choiceText (const char* id) const
    {
        const int i = fx->indexOf (id);
        if (i < 0) return {};
        auto c = juce::StringArray::fromTokens (fx->getParamDefs()[(size_t) i].unit, "|", "");
        return c[juce::jlimit (0, c.size() - 1, juce::roundToInt (fx->stored (i)))];
    }
    static juce::String hz (float v) { return v >= 1000.0f ? juce::String (v / 1000.0f, v >= 10000.0f ? 0 : 1) + "k" : juce::String (juce::roundToInt (v)); }

    /** The one-line reading: what the effect is doing now, or what it's set to. */
    void drawReading (juce::Graphics& g, juce::Rectangle<int> r, bool on)
    {
        if (! on) { g.setFont (neo::caps (9.5f)); g.setColour (neo::textFaint); g.drawText ("OFF", r, juce::Justification::centredRight); return; }
        const auto k = kind();
        auto mono = juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        auto text = [&] (const juce::String& t, juce::Colour c = neo::text)
        {
            g.setFont (mono); g.setColour (c); g.drawText (t, r, juce::Justification::centredRight, true);
        };
        const float change = fx->inDb() > -70.0f ? juce::jlimit (-24.0f, 12.0f, fx->outDb() - fx->inDb()) : 0.0f;
        auto reductionBar = [&] (float db)
        {   // how much it's turning down, a bar growing from the right, and the number
            auto num = r.removeFromRight (54);
            auto bar = r.removeFromRight (juce::jmin (90, r.getWidth() - 4)).withSizeKeepingCentre (juce::jmin (90, r.getWidth() - 4), 6).toFloat();
            g.setColour (juce::Colour (0xff1c1c20)); g.fillRoundedRectangle (bar, 3.0f);
            const float v = juce::jlimit (0.0f, 1.0f, -db / 12.0f);
            g.setColour (neo::red); g.fillRoundedRectangle (bar.withLeft (bar.getRight() - bar.getWidth() * v), 3.0f);
            g.setFont (mono); g.setColour (neo::text);
            g.drawText (std::abs (db) < 0.05f ? juce::String ("0.0 dB") : juce::String (db, 1) + " dB", num, juce::Justification::centredRight);
        };
        if (k == "trim") text ((param ("gain_db") >= 0 ? "+" : "") + juce::String (param ("gain_db"), 1) + " dB");
        else if (k == "cleanup")
        {
            const auto [secs, breaths] = ((CleanupEffect*) fx.get())->totals();
            text (secs <= 0.0 && breaths == 0 ? juce::String ("NOTHING TO CLEAN")
                                              : juce::String (secs, 1) + " s SILENCED" + (breaths > 0 ? midDot + juce::String (breaths) + " BREATHS" : juce::String()),
                  neo::textDim);
        }
        else if (k == "eq")
        {
            juce::StringArray bits;
            if (param ("highpass_hz") > 20.5f) bits.add ("HP " + hz (param ("highpass_hz")));
            if (param ("lowpass_hz") < 19990.0f) bits.add ("LP " + hz (param ("lowpass_hz")));
            int moved = 0;
            for (auto* id : { "low_db", "mid1_db", "mid2_db", "mid3_db", "mid4_db", "high_db" }) if (std::abs (param (id)) > 0.05f) ++moved;
            if (moved > 0) bits.add (juce::String (moved) + (moved == 1 ? " band" : " bands"));
            text (bits.isEmpty() ? juce::String ("flat") : bits.joinIntoString (midDot), neo::textDim);
        }
        else if (k == "pitch") text (((PitchEffect*) fx.get())->summary(), neo::textDim);
        else if (k == "saturation")
        {
            auto* sa = (SaturationEffect*) fx.get();
            text ((sa->fromBeforeModes() ? juce::String ("CLASSIC") : juce::String (sat::modeName (sa->settings().mode)).toUpperCase()) + midDot
                  + juce::String (param ("drive_db"), 1) + " dB" + midDot + juce::String (juce::roundToInt (param ("mix") * 100)) + "%", neo::textDim);
        }
        else if (k == "leveler")
        {
            const float f = ((RiderEffect*) fx.get())->rideDb();
            text ("FADER " + juce::String (f >= 0 ? "+" : "") + juce::String (f, 1) + " dB", neo::amber);
        }
        else if (k == "deadair")
        {
            const int st = ((DeadAirEffect*) fx.get())->gateState();
            static const char* names[] { "LISTENING", "PLAYING", "LETTING GO", "DEAD AIR" };
            text (names[juce::jlimit (0, 3, st)], st == 1 ? neo::good : st == 3 ? neo::textDim : neo::amber);
        }
        else if (k == "reverb") text (choiceText ("space") + midDot + reverbTail (false) + midDot
                                      + juce::String (juce::roundToInt (param ("mix") * 100)) + "%", neo::textDim);
        else if (k == "chorus") text (choiceText ("mode") + midDot + juce::String (juce::roundToInt (param ("voices"))) + " voices" + midDot
                                      + juce::String (param ("rate_hz"), 2) + " Hz" + midDot + juce::String (juce::roundToInt (param ("mix") * 100)) + "%", neo::textDim);
        else if (k == "delay") text (choiceText ("mode") + midDot + (juce::roundToInt (param ("sync")) == 0 ? juce::String (juce::roundToInt (param ("time_ms"))) + " ms" : choiceText ("sync"))
                                     + midDot + juce::String (juce::roundToInt (param ("mix") * 100)) + "%", neo::textDim);
        else if (juce::StringArray { "compressor", "limiter", "clipper", "dominatrix", "de-esser", "multiband", "ducker", "dynamic-eq", "gate", "denoise", "resonance" }.contains (k))
        {
            if (k == "multiband")
            {
                g.setFont (neo::caps (8.5f)); g.setColour (neo::textDim);
                g.drawText (choiceText ("mode").toUpperCase() + midDot + "3 BANDS", r, juce::Justification::centredLeft, true);
            }
            if (k == "compressor")
            {   // the mode first, faint
                g.setFont (neo::caps (8.5f)); g.setColour (neo::textDim);
                auto s = ((CompressorEffect*) fx.get())->settings();
                g.drawText (juce::String (comp::modeName (s.mode)).toUpperCase() + (comp::allButtons (s) ? " ALL" : ""), r, juce::Justification::centredLeft, true);
            }
            reductionBar (juce::jmin (0.0f, change));
        }
        else text ("MIX " + juce::String (juce::roundToInt (param ("mix") * 100)) + "%", neo::textDim);
    }

    /** The open card's picture: what the effect is doing. */
    void drawPicture (juce::Graphics& g, juce::Rectangle<float> r)
    {
        neo::drawWell (g, r, 6.0f);
        auto plot = r.reduced (8.0f, 6.0f);
        const auto k = kind();
        auto caption = [&] (const juce::String& left, const juce::String& rightText = {}, juce::Colour rc = neo::amber)
        {
            g.setFont (neo::caps (8.0f)); g.setColour (neo::textFaint);
            g.drawText (left, plot.removeFromTop (0).withHeight (11).toNearestInt(), juce::Justification::centredLeft);
            if (rightText.isNotEmpty()) { g.setColour (rc); g.drawText (rightText, plot.withHeight (11).toNearestInt(), juce::Justification::centredRight); }
        };
        auto xOfHz = [&] (double f) { return plot.getX() + (float) (std::log (f / 20.0) / std::log (1000.0)) * plot.getWidth(); };
        if (k == "saturation")
        {   // the curve: what a wave going in (across) comes out as (up), at this drive; the straight line is no change
            auto* sa = (SaturationEffect*) fx.get();
            const auto st = sa->settings();
            const bool old = sa->fromBeforeModes();
            caption (juce::String ("THE CURVE") + midDot + (old ? juce::String ("CLASSIC") : juce::String (sat::modeName (st.mode)).toUpperCase()),
                     juce::String (st.driveDb, 1) + " dB DRIVE");
            auto area = plot.withTrimmedTop (14);
            auto sq = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), area.getHeight() * 2.0f), area.getHeight());
            g.setColour (juce::Colour (0xff2c2c32));
            g.drawHorizontalLine ((int) sq.getCentreY(), sq.getX(), sq.getRight()); g.drawVerticalLine ((int) sq.getCentreX(), sq.getY(), sq.getBottom());
            g.drawLine (sq.getX(), sq.getBottom(), sq.getRight(), sq.getY(), 1.0f);
            const float drive = juce::Decibels::decibelsToGain (st.driveDb);
            // shown as loud as it goes in (what AUTO GAIN keeps): the shape, not the level
            float peak = 1.0e-6f;
            for (int i = -50; i <= 50; ++i) peak = juce::jmax (peak, std::abs (old ? std::tanh (drive * i / 50.0f) : sat::shape (st.mode, drive * i / 50.0f)));
            juce::Path c;
            for (int i = -50; i <= 50; ++i)
            {
                const float x = i / 50.0f;
                const float y = (old ? std::tanh (drive * x) : sat::shape (st.mode, drive * x)) / peak;
                const juce::Point<float> pt (sq.getCentreX() + x * sq.getWidth() * 0.5f, sq.getCentreY() - y * sq.getHeight() * 0.5f);
                if (i == -50) c.startNewSubPath (pt); else c.lineTo (pt);
            }
            g.setColour (neo::red); g.strokePath (c, juce::PathStrokeType (1.6f));
            return;
        }
        if (k == "pitch")
        {   // the sung pitch (grey) and where it ends up (red), over the notes of the key, around the playhead
            auto* pf = (PitchEffect*) fx.get();
            pf->ensureRead();
            pf->checkSettings();
            auto cv = pf->curve();
            const double now = fx->edit.getTransport().getPosition().inSeconds(), span = 4.0, from = now - span * 0.25;
            const int f0 = (int) std::floor (from / PitchEffect::hop), f1 = (int) std::ceil ((from + span) / PitchEffect::hop);
            float lo = 1000, hi = -1000;
            if (cv != nullptr)
                for (int f = juce::jmax (0, f0); f < juce::jmin ((int) cv->sung.size(), f1); ++f)
                    if (cv->sung[(size_t) f] > 0) { lo = juce::jmin (lo, cv->sung[(size_t) f]); hi = juce::jmax (hi, cv->sung[(size_t) f]); }
            const bool nothing = hi < lo;
            if (nothing) { lo = 55; hi = 67; }
            const float mid = 0.5f * (lo + hi), half = juce::jmax (3.0f, 0.5f * (hi - lo) + 1.0f);
            auto yOf = [&] (double midi) { return plot.getCentreY() - (float) ((midi - mid) / half) * plot.getHeight() * 0.5f; };
            auto xOf = [&] (double t) { return plot.getX() + (float) ((t - from) / span) * plot.getWidth(); };
            const auto scale = pf->scaleNotes();
            static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
            g.setFont (neo::caps (7.0f));
            for (int n = (int) std::floor (mid - half); n <= (int) std::ceil (mid + half); ++n)
            {
                const bool inKey = scale[(size_t) (((n % 12) + 12) % 12)];
                g.setColour (juce::Colour (inKey ? 0xff2c2c32 : 0xff17171a));
                g.drawHorizontalLine ((int) yOf (n), plot.getX(), plot.getRight());
                if (inKey && std::abs (yOf (n) - yOf (n + 1)) >= 8.0f)
                { g.setColour (neo::textFaint); g.drawText (names[((n % 12) + 12) % 12], juce::Rectangle<float> (plot.getX(), yOf (n) - 5, 16, 10).toNearestInt(), juce::Justification::centredLeft); }
            }
            if (cv != nullptr)
                for (int which : { 0, 1 })
                {
                    juce::Path p; bool open = false;
                    for (int f = juce::jmax (0, f0); f < juce::jmin ((int) cv->sung.size(), f1); ++f)
                    {
                        const float sung = cv->sung[(size_t) f];
                        if (sung <= 0) { open = false; continue; }
                        const double m = which == 0 ? sung : sung + cv->cents[(size_t) f] / 100.0;
                        const float x = xOf (f * PitchEffect::hop), y = yOf (m);
                        if (! open) { p.startNewSubPath (x, y); open = true; } else p.lineTo (x, y);
                    }
                    g.setColour (which == 0 ? neo::textDim.withAlpha (0.7f) : neo::red);
                    g.strokePath (p, juce::PathStrokeType (which == 0 ? 1.2f : 1.8f));
                }
            g.setColour (neo::amber.withAlpha (0.6f));
            g.drawVerticalLine ((int) xOf (now), plot.getY(), plot.getBottom());
            if (cv == nullptr || nothing)
            {
                g.setFont (neo::caps (8.0f)); g.setColour (neo::textFaint);
                g.drawText (cv == nullptr ? "READING THE TAKE" : "NOTHING SUNG HERE", plot.toNearestInt(), juce::Justification::centred);
            }
            g.setFont (neo::caps (8.0f));
            g.setColour (neo::textDim); g.drawText ("SUNG", plot.toNearestInt().removeFromTop (11).withTrimmedLeft (20), juce::Justification::topLeft);
            g.setColour (neo::red); g.drawText ("CORRECTED", plot.toNearestInt().removeFromTop (11).withTrimmedLeft (56), juce::Justification::topLeft);
            return;
        }
        if (k == "ms-eq")
        {   // the mid's curve (white) and the sides' (red)
            auto yOf = [&] (double db) { return plot.getCentreY() - (float) (juce::jlimit (-12.0, 12.0, db) / 12.0) * plot.getHeight() * 0.5f; };
            g.setColour (juce::Colour (0xff1d1d22));
            for (double f : { 100.0, 1000.0, 10000.0 }) g.drawVerticalLine ((int) xOfHz (f), plot.getY(), plot.getBottom());
            g.setColour (juce::Colour (0xff2c2c32)); g.drawHorizontalLine ((int) yOf (0), plot.getX(), plot.getRight());
            auto* ms = (MidSideEqEffect*) fx.get();
            for (int which : { 1, 0 })
            {
                juce::Path curve;
                for (int i = 0; i <= 140; ++i)
                {
                    const double f = 20.0 * std::pow (1000.0, i / 140.0);
                    const float x = plot.getX() + plot.getWidth() * (float) i / 140.0f, y = yOf (ms->responseDb (which, f));
                    if (i == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
                }
                g.setColour (which == 0 ? neo::text : neo::red);
                g.strokePath (curve, juce::PathStrokeType (1.8f));
            }
            g.setFont (neo::caps (8.0f));
            g.setColour (neo::text); g.drawText ("MID", plot.toNearestInt().removeFromTop (11), juce::Justification::topLeft);
            g.setColour (neo::red); g.drawText ("SIDES", plot.toNearestInt().removeFromTop (11).withTrimmedLeft (30), juce::Justification::topLeft);
            return;
        }
        if (k == "eq")
        {
            auto yOf = [&] (double db) { return plot.getCentreY() - (float) (juce::jlimit (-18.0, 18.0, db) / 18.0) * plot.getHeight() * 0.5f; };
            g.setColour (juce::Colour (0xff1d1d22));
            for (double f : { 100.0, 1000.0, 10000.0 }) g.drawVerticalLine ((int) xOfHz (f), plot.getY(), plot.getBottom());
            for (double db : { -12.0, -6.0, 6.0, 12.0 }) g.drawHorizontalLine ((int) yOf (db), plot.getX(), plot.getRight());
            g.setColour (juce::Colour (0xff2c2c32)); g.drawHorizontalLine ((int) yOf (0), plot.getX(), plot.getRight());
            juce::Path curve, fill;
            for (int i = 0; i <= 140; ++i)
            {
                const double f = 20.0 * std::pow (1000.0, i / 140.0);
                const float x = plot.getX() + plot.getWidth() * (float) i / 140.0f, y = yOf (EqResponse::db (*fx, f));
                if (i == 0) { curve.startNewSubPath (x, y); fill.startNewSubPath (x, yOf (0)); } else curve.lineTo (x, y);
                fill.lineTo (x, y);
            }
            fill.lineTo (plot.getRight(), yOf (0)); fill.closeSubPath();
            g.setColour (neo::teal.withAlpha (0.12f)); g.fillPath (fill);
            g.setColour (neo::teal); g.strokePath (curve, juce::PathStrokeType (1.8f));
            // the band shown below
            static const char* hzIds[] { "highpass_hz", "low_hz", "mid1_hz", "mid2_hz", "mid3_hz", "mid4_hz", "high_hz" };
            const float bx = xOfHz (param (hzIds[juce::jlimit (0, 6, band)]));
            const float by = yOf (EqResponse::db (*fx, param (hzIds[juce::jlimit (0, 6, band)])));
            g.setColour (neo::panel); g.fillEllipse (bx - 5, by - 5, 10, 10);
            g.setColour (neo::cyan); g.drawEllipse (bx - 5, by - 5, 10, 10, 1.8f);
            g.setFont (neo::caps (8.0f)); g.setColour (neo::textFaint);
            for (auto m : { std::pair<double, const char*> { 100.0, "100" }, { 1000.0, "1K" }, { 10000.0, "10K" } })
                g.drawText (m.second, juce::Rectangle<float> (xOfHz (m.first) + 2, plot.getBottom() - 10, 30, 10).toNearestInt(), juce::Justification::centredLeft);
            return;
        }
        if (k == "deadair")
        {
            auto* da = (DeadAirEffect*) fx.get();
            const int nb = da->bins();
            const float bhz = da->binHz();
            caption ("THE AIR BETWEEN NOTES", da->knowsTheNoise() ? "NOISE " + juce::String (juce::roundToInt (da->noiseFloorDb())) + " dBFS" : juce::String ("LEARNING THE NOISE"), neo::red);
            auto area = plot.withTrimmedTop (12);
            auto yOf = [&] (float db) { return area.getY() + juce::jlimit (0.0f, 1.0f, (-30.0f - db) / 90.0f) * area.getHeight(); };
            if (nb > 8 && bhz > 0)
            {
                juce::Path pin, pout, pnoise;
                bool started = false;
                for (int i = 0; i <= 120; ++i)
                {
                    const double f = 20.0 * std::pow (1000.0, i / 120.0);
                    const int b = juce::jlimit (1, nb - 1, (int) std::round (f / bhz));
                    const float x = area.getX() + area.getWidth() * (float) i / 120.0f;
                    if (! started) { pin.startNewSubPath (x, yOf (da->inBinDb (b))); pout.startNewSubPath (x, yOf (da->outBinDb (b)));
                                     pnoise.startNewSubPath (x, area.getBottom()); started = true; }
                    pin.lineTo (x, yOf (da->inBinDb (b))); pout.lineTo (x, yOf (da->outBinDb (b))); pnoise.lineTo (x, yOf (da->noiseBinDb (b)));
                }
                pnoise.lineTo (area.getRight(), area.getBottom()); pnoise.closeSubPath();
                g.setColour (neo::red.withAlpha (0.28f)); g.fillPath (pnoise);
                g.setColour (neo::textFaint); g.strokePath (pin, juce::PathStrokeType (1.2f));
                g.setColour (juce::Colour (0xfff3e6c8)); g.strokePath (pout, juce::PathStrokeType (1.6f));
            }
            return;
        }
        if (k == "chorus")
        {   // each voice's delay swaying over two cycles, coloured by its side (red left, cyan right), the playhead's
            // place in the sway moving through it
            auto* ch = dynamic_cast<ChorusEffect*> (fx.get());
            const int n = juce::jlimit (2, ChorusEffect::maxVoices, juce::roundToInt (param ("voices")));
            caption (choiceText ("mode").toUpperCase() + midDot + juce::String (n) + " VOICES" + midDot + juce::String (param ("rate_hz"), 2) + " HZ");
            auto area = plot.withTrimmedTop (14);
            const float lo = 0.0f, hi = 40.0f;
            for (int v = 0; v < n && ch != nullptr; ++v)
            {
                juce::Path path;
                for (int x = 0; x <= 80; ++x)
                {
                    const double ph = 2.0 * x / 80.0;
                    const float ms = ch->voiceDelayMs (v, n, ph);
                    const float y = area.getBottom() - area.getHeight() * juce::jlimit (0.0f, 1.0f, (ms - lo) / (hi - lo));
                    const float px = area.getX() + area.getWidth() * (float) x / 80.0f;
                    if (x == 0) path.startNewSubPath (px, y); else path.lineTo (px, y);
                }
                const float pan = ChorusEffect::voicePan (v, n) * param ("width");
                const auto col = pan < -0.05f ? neo::red : pan > 0.05f ? neo::cyan : neo::text;
                g.setColour (col.withAlpha (0.35f + 0.5f * std::abs (pan)));
                g.strokePath (path, juce::PathStrokeType (1.4f));
            }
            return;
        }
        if (k == "delay")
        {
            caption ("ECHOES" + midDot + (juce::roundToInt (param ("sync")) == 0 ? juce::String (juce::roundToInt (param ("time_ms"))) + " MS" : choiceText ("sync").toUpperCase()));
            auto area = plot.withTrimmedTop (14);
            const float fb = juce::jlimit (0.0f, 0.95f, param ("feedback"));
            const bool pp = choiceText ("mode") == "Ping-pong";
            for (int t = 0; t < 8; ++t)
            {
                const float h = area.getHeight() * std::pow (juce::jmax (0.05f, fb), (float) t);
                if (h < 2.0f) break;
                const float x = area.getX() + 8 + t * (area.getWidth() - 16) / 7.0f;
                auto bar = juce::Rectangle<float> (x - 3, area.getBottom() - h, 6, h);
                g.setColour (t == 0 ? neo::text : (pp && t % 2 == 0 ? neo::cyan : neo::red).withAlpha (0.9f - t * 0.1f));
                g.fillRoundedRectangle (bar, 2.0f);
            }
            return;
        }
        if (k == "reverb")
        {
            const auto timing = ((ReverbEffect*) fx.get())->timingNow();
            const double decay = timing.decay;
            caption (choiceText ("space").toUpperCase() + midDot + reverbTail (true).toUpperCase());
            auto area = plot.withTrimmedTop (14);
            const float pre = juce::jlimit (0.0f, 0.3f, (float) timing.predelayMs / 1000.0f);
            const float span = (float) juce::jmax (1.0, decay * 1.2 + pre);
            juce::Path tail;
            tail.startNewSubPath (area.getX(), area.getBottom());
            const float x0 = area.getX() + area.getWidth() * pre / span;
            tail.lineTo (x0, area.getBottom()); tail.lineTo (x0, area.getY() + 4);
            for (int i = 1; i <= 60; ++i)
            {
                const float t = (float) i / 60.0f * (span - pre);
                const float lvl = std::pow (10.0f, -3.0f * t / (float) decay);   // -60 dB at the decay time
                tail.lineTo (x0 + (area.getRight() - x0) * (float) i / 60.0f, area.getBottom() - (area.getHeight() - 4) * lvl);
            }
            tail.lineTo (area.getRight(), area.getBottom()); tail.closeSubPath();
            g.setColour (neo::red.withAlpha (0.25f)); g.fillPath (tail);
            g.setColour (neo::red); g.strokePath (tail, juce::PathStrokeType (1.2f));
            return;
        }
        // dynamics and the leveler: how far it moved the level over the last ten seconds
        const bool rider = isRider();
        caption ((rider ? juce::String ("THE LINE") : juce::String ("TURNED DOWN")) + midDot + "LAST 10 S",
                 rider ? "FADER " + juce::String (((RiderEffect*) fx.get())->rideDb(), 1) + " dB" : juce::String());
        auto area = plot.withTrimmedTop (14);
        if (kind() == "compressor")
        {   // the compressor's curve for its mode: level in (across) to level out (up), -60 to 0 dBFS, and the threshold
            auto* co = (CompressorEffect*) fx.get();
            const auto s = co->settings();
            auto sq = area.removeFromLeft (juce::jmin (area.getHeight(), area.getWidth() * 0.4f));
            area.removeFromLeft (10.0f);
            g.setColour (juce::Colour (0xff2c2c32)); g.drawRect (sq, 1.0f);
            auto xy = [&] (float in, float out) { return juce::Point<float> (sq.getX() + (in + 60.0f) / 60.0f * sq.getWidth(),
                                                                             sq.getBottom() - juce::jlimit (0.0f, 1.0f, (out + 60.0f) / 60.0f) * sq.getHeight()); };
            g.drawLine ({ xy (-60.0f, -60.0f), xy (0.0f, 0.0f) }, 1.0f);   // no compression
            const float tx = xy (s.thresholdDb, s.thresholdDb).x;
            g.setColour (neo::amber.withAlpha (0.35f)); g.drawVerticalLine ((int) tx, sq.getY(), sq.getBottom());
            juce::Path c;
            for (int i = 0; i <= 60; ++i)
            {
                const float in = -60.0f + (float) i;
                const auto pt = xy (in, in + comp::reductionFor (in, s));
                if (i == 0) c.startNewSubPath (pt); else c.lineTo (pt);
            }
            g.setColour (neo::cyan); g.strokePath (c, juce::PathStrokeType (1.6f));
            g.setFont (neo::caps (7.5f)); g.setColour (neo::textFaint);
            g.drawText (juce::String (comp::modeName (s.mode)).toUpperCase() + (comp::allButtons (s) ? " ALL" : ""), sq.reduced (4.0f).toNearestInt(), juce::Justification::topLeft);
        }
        const float range = rider ? juce::jmax (3.0f, param ("range_db")) : 12.0f;
        auto yOf = [&] (float db) { return rider ? area.getCentreY() - db / range * area.getHeight() * 0.5f
                                                 : area.getY() + juce::jlimit (0.0f, 1.0f, -db / range) * area.getHeight(); };
        g.setColour (juce::Colour (0xff2c2c32)); g.drawHorizontalLine ((int) yOf (0.0f), area.getX(), area.getRight());
        juce::Path p;
        const int n = (int) history.size();
        for (int i = 0; i < n; ++i)
        {
            const float v = history[(size_t) ((histPos + i) % n)];
            const float x = area.getX() + area.getWidth() * (float) i / (float) (n - 1), y = yOf (rider ? v : juce::jmin (0.0f, v));
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (rider ? neo::amber : neo::red); g.strokePath (p, juce::PathStrokeType (1.6f));
    }

    int bodyHeight() const
    {
        if (! open) return headH;
        int h = headH + 2;
        if (fx->keyed()) h += 30;
        if (hasPicture()) h += pictureH + 8;
        if (! bandBtns.isEmpty()) h += choiceH + 4;
        h += (int) choiceRows.size() * (choiceH + 4);
        int shown = 0; for (auto* k : knobs) if (knobShown (*k)) ++shown;
        const int perRow = juce::jmax (1, (getWidth() - 16) / knobW);
        h += ((shown + perRow - 1) / perRow) * knobH;
        return h + 8;
    }
    bool knobShown (const Knob& k) const
    {
        if (bandBtns.isEmpty()) return true;
        const juce::String id (fx->getParamDefs()[(size_t) k.param].id);
        if (id == "mix") return true;
        static const char* prefixes[] { "pass", "low_", "mid1_", "mid2_", "mid3_", "mid4_", "high_" };
        if (band == 0) return id == "highpass_hz" || id == "lowpass_hz";
        return id.startsWith (prefixes[band]);
    }
    void showBand()
    {
        for (int b = 0; b < bandBtns.size(); ++b) bandBtns[b]->setToggleState (b == band, juce::dontSendNotification);
        repaint();
    }
    void layout()
    {
        const int w = getWidth();
        if (w <= 0) return;
        for (auto* b : { &onBtn, &upBtn, &downBtn, &removeBtn }) b->setVisible (open);
        auto head = juce::Rectangle<int> (0, 0, w, headH).reduced (10, 8);
        removeBtn.setBounds (head.removeFromRight (24)); head.removeFromRight (3);
        downBtn.setBounds (head.removeFromRight (24)); head.removeFromRight (3);
        upBtn.setBounds (head.removeFromRight (24)); head.removeFromRight (6);
        onBtn.setBounds (head.removeFromRight (40));
        auto body = juce::Rectangle<int> (8, headH + 2, w - 16, 10000);
        key.setVisible (open && fx->keyed());
        if (fx->keyed()) { keyArea = body.removeFromTop (26); key.setBounds (keyArea.withTrimmedLeft (100)); body.removeFromTop (4); }
        pictureArea = {};
        if (hasPicture()) { pictureArea = body.removeFromTop (pictureH); body.removeFromTop (8); }
        bandArea = {};
        if (! bandBtns.isEmpty())
        {
            bandArea = body.removeFromTop (choiceH);
            auto row = bandArea.withTrimmedLeft (40);
            const int bw = row.getWidth() / bandBtns.size();
            for (auto* b : bandBtns) { b->setVisible (open); b->setBounds (row.removeFromLeft (bw).reduced (1, 2)); }
            body.removeFromTop (4);
        }
        for (auto* rowp : choiceRows)
        {
            rowp->area = body.removeFromTop (choiceH);
            if (rowp->list != nullptr)
            {
                rowp->list->setVisible (open); rowp->list->setBounds (rowp->area.withTrimmedLeft (64).reduced (1, 2));
                body.removeFromTop (4);
                continue;
            }
            auto row = rowp->area.withTrimmedLeft (rowp->buttons.size() >= 5 ? 64 : 80);
            // each button as wide as its name needs (a long name like VARI-MU doesn't get cut off next to FET)
            float total = 0;
            for (auto* b : rowp->buttons) total += (float) (juce::jmax (3, b->getButtonText().length()) + 2);
            const float unit = (float) row.getWidth() / juce::jmax (1.0f, total);
            for (int bi = 0; bi < rowp->buttons.size(); ++bi)
            {
                auto* b = rowp->buttons[bi];
                const int w = bi == rowp->buttons.size() - 1 ? row.getWidth() : juce::roundToInt (unit * (float) (juce::jmax (3, b->getButtonText().length()) + 2));
                b->setVisible (open); b->setBounds (row.removeFromLeft (w).reduced (1, 2));
            }
            body.removeFromTop (4);
        }
        const int perRow = juce::jmax (1, body.getWidth() / knobW);
        const int cellW = body.getWidth() / perRow;
        int i = 0;
        for (auto* k : knobs)
        {
            const bool shown = open && knobShown (*k);
            k->slider.setVisible (shown);
            if (! shown) continue;
            const int rowN = i / perRow, col = i % perRow;
            k->slider.setBounds (body.getX() + col * cellW + (cellW - 46) / 2, body.getY() + rowN * knobH + 2, 46, 46);
            ++i;
        }
        refresh();
    }

    void undoStep() { fx->edit.getUndoManager().beginNewTransaction ("Effect"); }
    juce::ReferenceCountedObjectPtr<CDEffect> fx;
    juce::uint32 flashUntil = 0;
    int num;
    juce::Colour colour;
    bool open = false;
    int band = 2;
    juce::TextButton onBtn { "ON" }, upBtn { "^" }, downBtn { "v" }, removeBtn { "X" };
    juce::OwnedArray<Knob> knobs;
    juce::OwnedArray<ChoiceRow> choiceRows;
    juce::OwnedArray<juce::TextButton> bandBtns;
    juce::ComboBox key;
    juce::Array<te::AudioTrack*> keyTracks;
    juce::Rectangle<int> keyArea, pictureArea, bandArea;
    std::array<float, 200> history {};
    int histPos = 0;
};

class ChainPanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int width = 360;
    ChainPanel()
    {
        addAndMakeVisible (role);
        role.addItemList (trackRoles(), 1);
        role.setTooltip ("What's on this track: it tells Claude what the track should sound like and what its chain needs");
        role.onChange = [this]
        {
            if (track == nullptr || role.getSelectedItemIndex() < 0) return;
            track->edit.getUndoManager().beginNewTransaction ("Track type");
            Session::setRole (*track, role.getText());
        };
        addAndMakeVisible (addBtn);
        addBtn.setTooltip ("Add an effect to the end of this track's chain");
        addBtn.onClick = [this]
        {
            if (track == nullptr && master == nullptr && folder == nullptr) return;
            juce::PopupMenu m;
            int id = 1;
            for (auto& et : effectTypes()) m.addItem (id++, et.display);
            juce::Component::SafePointer<ChainPanel> safe (this);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addBtn), [safe] (int r)
            {
                if (safe == nullptr || r <= 0) return;
                const auto kind = effectTypes()[(size_t) r - 1].kind;
                CDEffect* made = nullptr;
                if (safe->master != nullptr)
                {
                    safe->master->edit().getUndoManager().beginNewTransaction ("Add master effect");
                    made = safe->master->addMasterEffect (kind);
                }
                else if (safe->folder != nullptr)
                {
                    safe->folder->edit.getUndoManager().beginNewTransaction ("Add folder effect");
                    made = Session::addBusEffect (*safe->folder, kind);
                }
                else if (safe->track != nullptr)
                {
                    safe->track->edit.getUndoManager().beginNewTransaction ("Add effect");
                    made = Session::addEffect (*safe->track, kind);
                }
                if (made != nullptr) EffectCard::openIds().insert (made->itemID.toString());   // a new effect opens, ready to set
            });
        };
        viewport.setViewedComponent (&cards, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (6);
        addAndMakeVisible (viewport);
        startTimerHz (20);
    }

    /** Something pinned under the chain (the spectrum of what you hear): the chain scrolls above it. */
    void setFooter (juce::Component* c, int h) { footer = c; footerH = h; if (c != nullptr) addAndMakeVisible (c); resized(); }

    void showTrack (te::AudioTrack* t)
    {
        if (t != track.get() || master != nullptr || folder != nullptr) { track = t; master = nullptr; folder = nullptr; cardList.clear(); }
        role.setVisible (true);
        refresh();
    }
    /** Opens one effect's card and scrolls the chain to it (a click on its label on the track), with a brief glow. */
    void reveal (CDEffect* fx)
    {
        if (fx == nullptr) return;
        EffectCard::openIds().insert (fx->itemID.toString());
        refresh();
        for (auto* c : cardList)
            if (c->getEffect() == fx)
            {
                c->setOpen (true);
                layoutCards();
                viewport.setViewPosition (0, juce::jmax (0, c->getY() - 4));
                c->flash();
                return;
            }
    }
    /** Lets go of every effect it shows, before the session's Edit is swapped (another project, a version, a recovered
        autosave): a card keeps its effect alive, and an effect that outlives its Edit crashes when it goes (build 84,
        Dec 21: the mastering page's cards were still the old Edit's when MASTER opened it in Lazy Mode). */
    void release()
    {
        track = nullptr; master = nullptr; folder = nullptr;
        cardList.clear();
        repaint();
    }
    /** The master's chain: every track summed, before the master level. */
    void showMaster (Session& s)
    {
        if (master != &s || track != nullptr || folder != nullptr) { track = nullptr; folder = nullptr; master = &s; cardList.clear(); }
        role.setVisible (false);
        refresh();
    }
    /** A folder's own chain (its bus): its tracks summed, before the folder's level. */
    void showFolder (te::FolderTrack* f)
    {
        if (f != folder.get() || track != nullptr || master != nullptr) { track = nullptr; master = nullptr; folder = f; cardList.clear(); }
        role.setVisible (false);
        refresh();
    }
    bool showingMaster() const { return master != nullptr; }
    te::FolderTrack* getFolder() { return folder.get(); }
    te::AudioTrack* getTrack() { return track.get(); }
    int numCards() const { return cardList.size(); }
    EffectCard* card (int i) { return cardList[i]; }

    /** Follows the session: rebuilds the cards if the chain changed, else updates their values. */
    void refresh()
    {
        if (track == nullptr && master == nullptr && folder == nullptr) { cardList.clear(); repaint(); return; }
        if (track != nullptr)
        {
            const auto r = Session::role (*track);
            if (role.getText() != r) role.setSelectedItemIndex (trackRoles().indexOf (r), juce::dontSendNotification);
        }
        auto c = master != nullptr ? master->masterChain() : folder != nullptr ? Session::busChain (*folder) : Session::chain (*track);
        bool same = c.size() == cardList.size();
        for (int i = 0; same && i < c.size(); ++i) same = cardList[i]->getEffect() == c[i];
        if (! same)
        {
            cardList.clear();
            const auto col = master != nullptr ? neo::amber : folder != nullptr ? folder->getColour() : track != nullptr ? track->getColour() : neo::teal;
            for (int i = 0; i < c.size(); ++i)
            {
                auto* card = cardList.add (new EffectCard (*c[i], i + 1, col));
                card->onResize = [this] { layoutCards(); };
                cards.addAndMakeVisible (card);
            }
        }
        else
            for (auto* card : cardList) card->refresh();
        layoutCards();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff131315), 0, 0, juce::Colour (0xff0c0c0d), 0, (float) getHeight(), false));
        g.fillRect (getLocalBounds());
        g.setColour (neo::edge); g.drawVerticalLine (0, 0, (float) getHeight());
        auto r = getLocalBounds().reduced (12, 8);
        g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
        if (master != nullptr)
        {
            g.drawText ("ALL TRACKS", r.removeFromTop (14), juce::Justification::centredLeft);
            g.setFont (neo::caps (15.0f)); g.setColour (neo::amber);
            g.drawText ("MASTER", r.removeFromTop (24), juce::Justification::centredLeft);
            g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
            g.drawText ("LEVEL " + juce::String (master->masterVolumeDb(), 1) + " DB   (MIX ENDS AT -6 DBFS PEAK)", r.removeFromTop (18), juce::Justification::bottomLeft);
            r.removeFromTop (30);
            g.drawText ("CHAIN" + midDot + juce::String (cardList.size()) + " EFFECTS", r.removeFromTop (22), juce::Justification::centredLeft, true);
        }
        else if (folder != nullptr)
        {
            g.drawText ("FOLDER (BUS)", r.removeFromTop (14), juce::Justification::centredLeft);
            g.setFont (neo::caps (15.0f)); g.setColour (folder->getColour());
            g.drawText (folder->getName().toUpperCase(), r.removeFromTop (24), juce::Justification::centredLeft, true);
            g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
            const int n = folder->getAllSubTracks (false).size();
            g.drawText (juce::String (n) + (n == 1 ? " TRACK" : " TRACKS") + " SUMMED" + midDot + "LEVEL " + juce::String (Session::folderVolumeDb (*folder), 1) + " DB",
                        r.removeFromTop (18), juce::Justification::bottomLeft);
            r.removeFromTop (30);
            g.drawText ("CHAIN" + midDot + juce::String (cardList.size()) + (cardList.size() == 1 ? " EFFECT" : " EFFECTS"), r.removeFromTop (22), juce::Justification::centredLeft, true);
        }
        else
        {
            g.drawText ("TRACK", r.removeFromTop (14), juce::Justification::centredLeft);
            g.setFont (neo::caps (15.0f)); g.setColour (track ? track->getColour() : neo::textDim);
            g.drawText (track ? track->getName().toUpperCase() : "NO TRACK SELECTED", r.removeFromTop (24), juce::Justification::centredLeft, true);
            g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
            g.drawText ("WHAT'S ON IT", r.removeFromTop (18), juce::Justification::bottomLeft);
            r.removeFromTop (30);
            g.drawText ("CHAIN" + midDot + juce::String (cardList.size()) + (cardList.size() == 1 ? " EFFECT" : " EFFECTS"), r.removeFromTop (22), juce::Justification::centredLeft, true);
        }
        if ((track != nullptr || master != nullptr || folder != nullptr) && cardList.isEmpty())
        {
            g.setFont (neo::font (12.5f)); g.setColour (neo::textDim);
            g.drawFittedText ("No effects yet. Add one, or ask Claude to fill the chain to match your reference.",
                              viewport.getBounds().withHeight (60), juce::Justification::centredTop, 3);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        if (footer != nullptr) { footer->setBounds (r.removeFromBottom (footerH)); r.removeFromBottom (8); }
        r.removeFromTop (14 + 24 + 18);
        role.setBounds (r.removeFromTop (26));
        r.removeFromTop (4);
        auto chainRow = r.removeFromTop (22);
        addBtn.setBounds (chainRow.removeFromRight (110));
        r.removeFromTop (6);
        viewport.setBounds (r.withTrimmedRight (-6));
        layoutCards();
    }

private:
    void timerCallback() override
    {
        if (! isShowing()) return;
        for (auto* c : cardList) c->tick();
    }
    void layoutCards()
    {
        int y = 0;
        const int w = juce::jmax (200, viewport.getMaximumVisibleWidth() - 6);
        for (int i = 0; i < cardList.size(); ++i)
        {
            auto* c = cardList[i];
            c->showMeter = i < cardList.size() - 1;
            c->setBounds (0, y, w, c->heightFor (false));   // the width first: the knob rows depend on it
            const int h = c->heightFor (c->showMeter);
            c->setBounds (0, y, w, h);
            y += h + (c->showMeter ? 0 : 6);
        }
        cards.setSize (w, juce::jmax (y, 10));
    }

    te::AudioTrack::Ptr track;
    te::FolderTrack::Ptr folder;
    Session* master = nullptr;
    juce::ComboBox role;
    juce::TextButton addBtn { "+ ADD EFFECT" };
    juce::Viewport viewport;
    juce::Component cards;
    juce::OwnedArray<EffectCard> cardList;
    juce::Component* footer = nullptr;
    int footerH = 0;
};
} // namespace cdd

namespace cdd
{
/** The changes, Crucible's and Claude's (marked), newest first, each with its reason. Nothing to approve: the user changes anything they like on the tracks. */
class ChangesPanel : public juce::Component
{
public:
    /** keep / reject: (command, change id or "all") -> runs it through the DAW's commands */
    std::function<void(const juce::String&, const juce::String&)> onDecide;
    /** The suggestions' PLAY: the player, and what a press does (the view stops the song first). */
    PreviewPlayer* previewPlayer = nullptr;
    std::function<void (const juce::File&)> onPlayPreview;
    /** Claude's recommended vocal placement on the suggestions card: what USE does, and the current one. */
    std::function<void (const juce::String&)> onUseVocals;
    std::function<juce::String()> currentVocals;
    /** USE on a built-in sound (SUGGEST's list). */
    std::function<void (int)> onUseSound;
    /** Claude's review over the reference check and the suggestions (the mastering page). */
    bool reviewFirst = false;
    /** SEND TO CASTLE DANGER on Claude's review (the view shows what goes, and asks). */
    std::function<void()> onSendReview;
    /** What's playing changed: the PLAY buttons follow. */
    void previewChanged() { if (songs != nullptr) songs->update(); }

    explicit ChangesPanel (Session& s) : session (s)
    {
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
    }

    void refresh()
    {
        rows.clear();
        review.reset();
        songs.reset();
        sounds.reset();
        refCheck.reset();
        if ((bool) session.edit().state["cdSoundsShown"] && session.edit().state["cdStage"].toString().isEmpty())
        {   // SUGGEST: what's built in comes before what has to be bought
            sounds = std::make_unique<SoundsCard> (session);
            sounds->onUse = [this] (int i) { if (onUseSound) onUseSound (i); };
            list.addAndMakeVisible (*sounds);
        }
        auto rc = session.edit().state.getChildWithName ("CDREFCHECK");
        if (rc.isValid() && rc.getNumChildren() > 0)
        {
            refCheck = std::make_unique<RefCheckCard> (rc);
            list.addAndMakeVisible (*refCheck);
        }
        auto sg = session.edit().state.getChildWithName ("CDSUGGEST");
        if (sg.isValid() && sg.getNumChildren() > 0)
        {
            songs = std::make_unique<SongsCard> (sg, previewPlayer);
            songs->onPlay = [this] (const juce::File& f) { if (onPlayPreview) onPlayPreview (f); };
            songs->currentVocals = currentVocals;
            if (onUseVocals) songs->onUseVocals = [this] (const juce::String& v) { onUseVocals (v); };
            songs->update();
            list.addAndMakeVisible (*songs);
        }
        auto rv = session.edit().state.getChildWithName ("CDREVIEW");
        if (rv.isValid() && rv.getNumChildren() + rv["summary"].toString().length() > 0)
        {
            review = std::make_unique<ReviewCard> (rv);
            review->send.onClick = [this] { if (onSendReview) onSendReview(); };
            list.addAndMakeVisible (*review);
        }
        for (int i = session.changes.size(); --i >= 0;)
        {
            auto* row = rows.add (new Row (session.changes.getReference (i)));
            list.addAndMakeVisible (row);
        }
        layoutRows();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        if (rows.isEmpty() && review == nullptr && songs == nullptr && sounds == nullptr && refCheck == nullptr)
        {
            g.setFont (neo::font (12.5f)); g.setColour (neo::textDim);
            g.drawFittedText ("Nothing yet. When Claude changes the mix, each change shows here with its reason. "
                              "Change anything you like on the tracks afterwards.",
                              getLocalBounds().reduced (16, 0).withTrimmedTop (60).withHeight (80), juce::Justification::centredTop, 4);
        }
    }
    void resized() override
    {
        viewport.setBounds (getLocalBounds().reduced (padX, 6));
        layoutRows();
    }
    static constexpr int padX = 12;

private:
    /** Claude's review of the mix: what it heard, as findings, at the top of the list. */
    struct ReviewCard : public juce::Component
    {
        explicit ReviewCard (juce::ValueTree v) : review (v)
        {
            const bool sent = review["sent"].toString().isNotEmpty();
            send.setButtonText (sent ? "SENT, THANK YOU" : "SEND TO CASTLE DANGER");
            send.setEnabled (! sent);
            send.setTooltip ("Send this review to Castle Danger Music Company, to help make Crucible better. You see everything that goes first.");
            addAndMakeVisible (send);
        }
        juce::ValueTree review;
        juce::TextButton send;
        static constexpr int sendH = 26;
        void resized() override { send.setBounds (14, getHeight() - 12 - sendH, juce::jmin (210, getWidth() - 28), sendH); }
        static juce::String stageName (const juce::String& s)
        {
            return s == "before_mix" ? "BEFORE MIX" : s == "after_master" ? "AFTER MASTER" : "AFTER MIX";
        }
        juce::AttributedString text (int) const
        {
            juce::AttributedString a;
            if (review["summary"].toString().isNotEmpty()) a.append (review["summary"].toString() + "\n", neo::font (12.5f), neo::text);
            for (auto f : review)
            {
                const auto kind = f["kind"].toString();
                const auto col = kind == "good" ? neo::good : kind == "issue" ? neo::amber : neo::cyan;
                a.append ("\n" + juce::String (kind == "good" ? "+  " : kind == "issue" ? "!  " : ">  "), neo::font (12.0f, true), col);
                if (f["track"].toString().isNotEmpty()) a.append (f["track"].toString() + ": ", neo::font (12.0f, true), neo::text);
                a.append (f["text"].toString(), neo::font (12.0f), neo::textDim);
            }
            return a;
        }
        int heightFor (int w) const
        {
            juce::TextLayout t; t.createLayout (text (w), (float) (w - 28));
            return 34 + (int) std::ceil (t.getHeight()) + 12 + 10 + sendH;
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            neo::drawPanel (g, r, 6.0f);
            g.setColour (neo::teal); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.2f);
            auto area = getLocalBounds().reduced (14, 8);
            g.setFont (neo::caps (10.5f)); g.setColour (neo::teal);
            g.drawText ((getWidth() < 320 ? "CLAUDE  /  " : "CLAUDE'S REVIEW  /  ") + stageName (review["stage"].toString()), area.removeFromTop (18), juce::Justification::centredLeft);
            g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
            g.drawText (review["when"].toString(), getLocalBounds().reduced (14, 8).removeFromTop (18), juce::Justification::centredRight);
            area.removeFromTop (6);
            juce::TextLayout t; t.createLayout (text (getWidth()), (float) area.getWidth());
            t.draw (g, area.toFloat());
        }
    };
    std::unique_ptr<ReviewCard> review;

    /** The built-in sounds in SUGGEST's list: the best fit first, each with USE. */
    struct SoundsCard : public juce::Component
    {
        explicit SoundsCard (Session& s) : now (s.sound()), best (s.bestFit()), why (s.bestFitWhy())
        {
            if (best > 0) order.add (best);
            for (int i = 1; i <= (int) soundProfiles().size(); ++i) order.addIfNotAlreadyThere (i);
            for (int i : order)
            {
                auto* b = buttons.add (new juce::TextButton (i == now ? "IN USE" : "USE"));
                b->setEnabled (i != now);
                b->onClick = [this, i] { auto f = onUse; juce::MessageManager::callAsync ([f, i] { if (f) f (i); }); };   // (the card is rebuilt by it)
                addAndMakeVisible (b);
            }
        }
        std::function<void (int)> onUse;
        int now, best;
        juce::String why;
        juce::Array<int> order;
        juce::OwnedArray<juce::TextButton> buttons;
        static constexpr int buttonW = 58;
        juce::AttributedString text (int i) const
        {
            juce::AttributedString a;
            a.append (soundProfiles()[(size_t) (i - 1)].name, neo::font (12.5f, true), neo::text);
            if (i == best) a.append ("   Best fit", neo::font (11.5f, true), neo::amber);
            a.append ("\n" + juce::String (soundProfiles()[(size_t) (i - 1)].words) + ".", neo::font (12.0f), neo::textDim);
            if (i == best && why.isNotEmpty()) a.append ("\nWhy: " + why + ".", neo::font (11.5f), neo::textDim);
            return a;
        }
        int rowHeight (int i, int w) const
        {
            juce::TextLayout t; t.createLayout (text (i), (float) (w - 28 - buttonW - 8));
            return juce::jmax (24, (int) std::ceil (t.getHeight())) + 12;
        }
        int heightFor (int w) const { int h = 40; for (int i : order) h += rowHeight (i, w); return h; }
        void resized() override
        {
            int y = 32;
            for (int k = 0; k < order.size(); ++k) { buttons[k]->setBounds (getWidth() - 14 - buttonW, y, buttonW, 22); y += rowHeight (order[k], getWidth()); }
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            neo::drawPanel (g, r, 6.0f);
            g.setColour (neo::red); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.2f);
            g.setFont (neo::caps (10.5f)); g.setColour (neo::text);
            g.drawText ("SOUNDS  /  BUILT IN, NOTHING TO BUY", getLocalBounds().reduced (14, 8).removeFromTop (18), juce::Justification::centredLeft, true);
            int y = 32;
            for (int i : order)
            {
                juce::TextLayout t; t.createLayout (text (i), (float) (getWidth() - 28 - buttonW - 8));
                t.draw (g, juce::Rectangle<float> (14.0f, (float) y, (float) (getWidth() - 28 - buttonW - 8), t.getHeight()));
                y += rowHeight (i, getWidth());
            }
        }
    };
    std::unique_ptr<SoundsCard> sounds;

    /** Claude's reference suggestions: songs in the stems' own genre, each with why it fits, and PLAY for the
        30-second preview each was checked on. */
    struct SongsCard : public juce::Component
    {
        SongsCard (juce::ValueTree v, PreviewPlayer* p) : songs (v), player (p)
        {
            for (auto s : songs)
            {
                auto* b = buttons.add (new juce::TextButton ("PLAY"));
                const juce::File f (s["preview"].toString());
                const bool can = player != nullptr && s["preview"].toString().isNotEmpty() && f.existsAsFile();
                b->setEnabled (can);
                b->setTooltip (can ? "Play the 30-second preview Crucible checked this song on (your song stops while it plays)"
                                   : "No preview kept for this one");
                b->onClick = [this, f]
                {
                    if (player == nullptr) return;
                    if (player->current() == f) player->stop();
                    else if (onPlay) onPlay (f);
                };
                addAndMakeVisible (b);
            }
            if (songs["vocals"].toString().isNotEmpty())
            {   // Claude's recommendation for where the vocals sit: USE moves them (after a mix, right away)
                useVocals.setTooltip ("Set Mix > Vocal Placement to this");
                useVocals.onClick = [this] { if (onUseVocals) onUseVocals (songs["vocals"].toString()); };
                addAndMakeVisible (useVocals);
            }
            update();
        }
        juce::TextButton useVocals { "USE" };
        std::function<void (const juce::String&)> onUseVocals;
        std::function<juce::String()> currentVocals;
        juce::AttributedString vocalsText() const
        {
            juce::AttributedString a;
            if (songs["vocals"].toString().isEmpty()) return a;
            a.append ("Vocals: " + songs["vocals"].toString(), neo::font (12.0f, true), neo::amber);
            if (songs["vocals_why"].toString().isNotEmpty()) a.append ("\n" + songs["vocals_why"].toString(), neo::font (11.5f), neo::textDim);
            a.append ("\nClaude's recommendation for where the vocals sit (Mix > Vocal Placement).", neo::font (11.0f), neo::textFaint);
            return a;
        }
        int vocalsHeight (int w) const { return songs["vocals"].toString().isEmpty() ? 0 : juce::jmax (24, layoutHeight (vocalsText(), w - 28 - buttonW - 8)) + 14; }
        juce::ValueTree songs;
        PreviewPlayer* player = nullptr;
        std::function<void (const juce::File&)> onPlay;   // stops the song, then plays the preview
        juce::OwnedArray<juce::TextButton> buttons;
        static constexpr int buttonW = 58;

        /** The buttons follow what's playing. */
        void update()
        {
            if (songs["vocals"].toString().isNotEmpty())
            {
                const bool inUse = currentVocals && currentVocals().equalsIgnoreCase (songs["vocals"].toString());
                useVocals.setButtonText (inUse ? "IN USE" : "USE");
                useVocals.setEnabled (! inUse && onUseVocals != nullptr);
            }
            int i = 0;
            for (auto s : songs)
                if (auto* b = buttons[i++])
                {
                    const bool on = player != nullptr && s["preview"].toString().isNotEmpty() && player->current() == juce::File (s["preview"].toString());
                    b->setButtonText (on ? "STOP" : "PLAY");
                    b->setToggleState (on, juce::dontSendNotification);
                }
            repaint();
        }
        static juce::AttributedString songText (const juce::ValueTree& s)
        {
            juce::AttributedString a;
            a.append (s["artist"].toString() + "  /  " + s["title"].toString(), neo::font (12.5f, true), neo::text);
            juce::StringArray more;
            if (s["album"].toString().isNotEmpty()) more.add (s["album"].toString());
            if (s["year"].toString().isNotEmpty()) more.add (s["year"].toString());
            if (! more.isEmpty()) a.append ("\n" + more.joinIntoString (", "), neo::font (11.5f), neo::textFaint);
            if (s["why"].toString().isNotEmpty()) a.append ("\n" + s["why"].toString(), neo::font (12.0f), neo::textDim);
            if (s["checked"].toString().isNotEmpty()) a.append ("\n" + s["checked"].toString().substring (0, 1).toUpperCase() + s["checked"].toString().substring (1), neo::font (11.0f), neo::textFaint);
            return a;
        }
        static juce::AttributedString footText()
        {
            juce::AttributedString a;
            a.append ("You'll need your own copy: drop it on the SOUND lane to use it. PLAY lets you hear one before you buy it.", neo::font (11.5f), neo::textFaint);
            return a;
        }
        static int layoutHeight (const juce::AttributedString& a, int w) { juce::TextLayout t; t.createLayout (a, (float) w); return (int) std::ceil (t.getHeight()); }
        int heightFor (int w) const
        {
            const int tw = w - 28 - buttonW - 8;
            int h = 34 + vocalsHeight (w);
            for (auto s : songs) h += juce::jmax (24, layoutHeight (songText (s), tw)) + 14;
            return h + layoutHeight (footText(), w - 28) + 12;
        }
        void resized() override
        {
            const int tw = getWidth() - 28 - buttonW - 8;
            int y = 8 + 18 + 6, i = 0;
            if (songs["vocals"].toString().isNotEmpty()) { useVocals.setBounds (getWidth() - 14 - buttonW, y, buttonW, 22); y += vocalsHeight (getWidth()); }
            for (auto s : songs)
            {
                if (auto* b = buttons[i++]) b->setBounds (getWidth() - 14 - buttonW, y, buttonW, 22);
                y += juce::jmax (24, layoutHeight (songText (s), tw)) + 14;
            }
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            neo::drawPanel (g, r, 6.0f);
            g.setColour (neo::amber); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.2f);
            auto area = getLocalBounds().reduced (14, 8);
            const auto genre = songs["genre"].toString();
            g.setFont (neo::caps (10.5f)); g.setColour (neo::amber);
            g.drawText ("REFERENCE SONGS" + (genre.isEmpty() ? juce::String() : "  /  " + genre.toUpperCase()), area.removeFromTop (18), juce::Justification::centredLeft, true);
            area.removeFromTop (6);
            const int tw = area.getWidth() - buttonW - 8;
            if (const int vh = vocalsHeight (getWidth()); vh > 0)
            {
                juce::TextLayout t; t.createLayout (vocalsText(), (float) tw);
                t.draw (g, area.removeFromTop (vh - 14).withWidth (tw).toFloat());
                area.removeFromTop (6);
                g.setColour (neo::edge); g.drawHorizontalLine (area.getY(), (float) area.getX(), (float) area.getRight());
                area.removeFromTop (8);
            }
            int i = 0;
            for (auto s : songs)
            {
                const auto a = songText (s);
                const int h = juce::jmax (24, layoutHeight (a, tw));
                juce::TextLayout t; t.createLayout (a, (float) tw);
                t.draw (g, area.removeFromTop (h).withWidth (tw).toFloat());
                if (player != nullptr && s["preview"].toString().isNotEmpty() && player->current() == juce::File (s["preview"].toString()))
                {   // how far through the preview
                    if (auto* b = buttons[i])
                    {
                        auto bar = b->getBounds().toFloat().withY ((float) b->getBottom() + 3.0f).withHeight (2.0f);
                        g.setColour (neo::textFaint.withAlpha (0.4f)); g.fillRect (bar);
                        g.setColour (neo::amber); g.fillRect (bar.withWidth (bar.getWidth() * (float) juce::jlimit (0.0, 1.0, player->progress())));
                    }
                }
                area.removeFromTop (14);
                ++i;
            }
            juce::TextLayout t; t.createLayout (footText(), (float) area.getWidth());
            t.draw (g, area.toFloat());
        }
    };
    std::unique_ptr<SongsCard> songs;

    /** The reference may not fit the song: a gap a mix can't close, found when it was added, or a band MIX or REFINE
        couldn't bring closer pass after pass. At the top of the list, in amber, until a reference that fits is picked. */
    struct RefCheckCard : public juce::Component
    {
        explicit RefCheckCard (juce::ValueTree v) : check (v) {}
        juce::ValueTree check;
        juce::AttributedString text() const
        {
            juce::AttributedString a;
            a.append ("\"" + check["reference"].toString() + "\" may not suit this song. Crucible mixes toward it, so a mix that can't "
                      "get close gets pushed too far.", neo::font (12.5f), neo::text);
            for (auto c : check)
            {
                a.append ("\n!  ", neo::font (12.0f, true), neo::amber);
                a.append (c["text"].toString(), neo::font (12.0f), neo::textDim);
            }
            a.append ("\n\nTry a song with the same line-up playing through most of it (SUGGEST can find some), then MIX again.",
                      neo::font (11.5f), neo::textFaint);
            return a;
        }
        int heightFor (int w) const
        {
            juce::TextLayout t; t.createLayout (text(), (float) (w - 28));
            return 34 + (int) std::ceil (t.getHeight()) + 12;
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            neo::drawPanel (g, r, 6.0f);
            g.setColour (neo::amber); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.2f);
            auto area = getLocalBounds().reduced (14, 8);
            g.setFont (neo::caps (10.5f)); g.setColour (neo::amber);
            g.drawText ("REFERENCE CHECK", area.removeFromTop (18), juce::Justification::centredLeft);
            g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
            g.drawText (check["when"].toString(), getLocalBounds().reduced (14, 8).removeFromTop (18), juce::Justification::centredRight);
            area.removeFromTop (6);
            juce::TextLayout t; t.createLayout (text(), (float) area.getWidth());
            t.draw (g, area.toFloat());
        }
    };
    std::unique_ptr<RefCheckCard> refCheck;

    struct Row : public juce::Component
    {
        explicit Row (const Change& c) : change (c) {}
        Change change;

        int heightFor (int w) const
        {
            juce::AttributedString a; a.append (change.reason.isEmpty() ? "(no reason given)" : change.reason, neo::font (12.0f));
            juce::TextLayout t; t.createLayout (a, (float) (w - 24));
            return 26 + juce::jmax (16, (int) std::ceil (t.getHeight())) + 10;
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            neo::drawPanel (g, r, 6.0f);
            // Crucible's own changes in its red; Claude's (from a review, or Claude working through Overlord) in amber, marked
            const auto col = change.status == Change::rejected ? neo::textFaint : change.byClaude ? neo::amber : neo::teal;
            g.setColour (col); g.fillRoundedRectangle (r.removeFromLeft (4.0f).reduced (0, 5.0f), 2.0f);
            auto area = getLocalBounds().reduced (12, 6);
            g.setFont (neo::font (12.0f, true));
            g.setColour (change.status == Change::rejected ? neo::textFaint : neo::text);
            g.drawText (change.what, area.removeFromTop (18).withTrimmedRight (change.byClaude ? 110 : (change.status == Change::rejected ? 80 : 0)),
                        juce::Justification::centredLeft, true);
            if (change.status == Change::rejected || change.byClaude)
            {   // taken back at the user's request; or made by Claude
                g.setFont (neo::caps (9.0f)); g.setColour (col);
                g.drawText (change.status == Change::rejected ? (change.byClaude ? "BY CLAUDE, TAKEN BACK" : "TAKEN BACK") : "BY CLAUDE",
                            getLocalBounds().reduced (12, 6).removeFromTop (18), juce::Justification::centredRight);
            }
            g.setFont (neo::font (12.0f)); g.setColour (neo::textDim);
            g.drawFittedText (change.reason.isEmpty() ? "(no reason given)" : change.reason, area, juce::Justification::topLeft, 8, 1.0f);
        }
    };

    void layoutRows()
    {
        const int w = juce::jmax (200, viewport.getMaximumVisibleWidth());
        int y = 0;
        auto placeReview = [&] { const int h = review->heightFor (w); review->setBounds (0, y, w, h); y += h + 8; };
        if (review != nullptr && reviewFirst) placeReview();
        if (refCheck != nullptr) { const int h = refCheck->heightFor (w); refCheck->setBounds (0, y, w, h); y += h + 8; }
        if (sounds != nullptr) { const int h = sounds->heightFor (w); sounds->setBounds (0, y, w, h); y += h + 8; }
        if (songs != nullptr) { const int h = songs->heightFor (w); songs->setBounds (0, y, w, h); y += h + 8; }
        if (review != nullptr && ! reviewFirst) placeReview();
        for (auto* r : rows) { const int h = r->heightFor (w); r->setBounds (0, y, w, h); y += h + 4; }
        list.setSize (w, juce::jmax (y, 10));
    }

    Session& session;
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;
};

/** The right side: the selected track's chain, or the changes. */
class SidePanel : public juce::Component
{
public:
    static constexpr int width = ChainPanel::width;
    explicit SidePanel (Session& s) : session (s), changes (s)
    {
        for (auto* b : { &chainTab, &changesTab })
        {
            b->setClickingTogglesState (true);
            b->setRadioGroupId (77);
            addAndMakeVisible (*b);
        }
        chainTab.setToggleState (true, juce::dontSendNotification);
        chainTab.onClick = [this] { show (false); };
        changesTab.onClick = [this] { show (true); };
        addAndMakeVisible (chain);
        addChildComponent (changes);
    }
    ChainPanel& getChain() { return chain; }
    ChangesPanel& getChanges() { return changes; }
    void show (bool changesShown)
    {
        chainTab.setToggleState (! changesShown, juce::dontSendNotification);
        changesTab.setToggleState (changesShown, juce::dontSendNotification);
        chain.setVisible (! changesShown);
        changes.setVisible (changesShown);
        if (changesShown) changes.refresh();
    }
    void refreshChanges()
    {
        int n = 0;   // every change Claude made that still stands (it stays after the run ends)
        for (auto& c : session.changes) if (c.status != Change::rejected) ++n;
        changesTab.setButtonText (n > 0 ? "CHANGES (" + juce::String (n) + ")" : "CHANGES");
        changes.refresh();
        if (onRefreshed) onRefreshed (n);
    }
    std::function<void (int)> onRefreshed;   // the mastering page's box follows (with how many there are)
    void paint (juce::Graphics& g) override
    {
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff131315), 0, 0, juce::Colour (0xff0c0c0d), 0, (float) getHeight(), false));
        g.fillRect (getLocalBounds());
        g.setColour (neo::edge); g.drawVerticalLine (0, 0, (float) getHeight());
    }
    void resized() override
    {
        auto r = getLocalBounds();
        auto tabs = r.removeFromTop (34).reduced (10, 5);
        chainTab.setBounds (tabs.removeFromLeft (tabs.getWidth() * 2 / 5));
        tabs.removeFromLeft (4);
        changesTab.setBounds (tabs);
        chain.setBounds (r);
        changes.setBounds (r);
    }
private:
    Session& session;
    juce::TextButton chainTab { "CHAIN" }, changesTab { "CHANGES" };
    ChainPanel chain;
    ChangesPanel changes;
};
} // namespace cdd
