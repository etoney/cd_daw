#pragma once
// The selected track's chain: what's on the track, its effects in order, each with an on/off, a MIX and its settings.
#include "Session.h"
#include "NeonTheme.h"

namespace cdd
{
inline juce::String timeLabel (double s)
{
    s = juce::jmax (0.0, s);
    return juce::String ((int) (s / 60.0)) + ":" + juce::String::formatted ("%04.1f", std::fmod (s, 60.0));
}
class EffectCard : public juce::Component
{
public:
    static constexpr int rowH = 24, headH = 30;
    EffectCard (CDEffect& f, int number) : fx (&f), num (number)
    {
        for (auto* b : { &onBtn, &upBtn, &downBtn, &removeBtn }) addAndMakeVisible (*b);
        onBtn.setClickingTogglesState (true);
        onBtn.setToggleState (f.isEnabled(), juce::dontSendNotification);
        onBtn.onClick = [this] { undoStep(); fx->setOn (onBtn.getToggleState()); };
        onBtn.setTooltip ("On / off");
        upBtn.setTooltip ("Earlier in the chain");
        downBtn.setTooltip ("Later in the chain");
        removeBtn.setTooltip ("Remove this effect");
        upBtn.onClick = [this] { undoStep(); Session::moveEffect (*fx, num - 2); };
        downBtn.onClick = [this] { undoStep(); Session::moveEffect (*fx, num); };
        removeBtn.onClick = [this]
        {
            auto f = fx;
            juce::MessageManager::callAsync ([f] { f->edit.getUndoManager().beginNewTransaction ("Remove effect"); Session::removeEffect (*f); });
        };
        if (f.keyed())
        {   // what it listens to
            addAndMakeVisible (key);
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
        // MIX first, then the rest
        std::vector<int> order;
        if (juce::String (f.kind()) != "trim") order.push_back (f.indexOf ("mix"));   // a trim has no wet/dry
        for (int i = 0; i < (int) defs.size(); ++i) if (juce::String (defs[(size_t) i].id) != "mix") order.push_back (i);
        for (int i : order)
        {
            auto* s = sliders.add (new juce::Slider());
            auto& d = defs[(size_t) i];
            s->setScrollWheelEnabled (false);   // scrolling the chain never turns a control
            s->setSliderStyle (juce::Slider::LinearHorizontal);
            s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 18);
            const juce::String unit (d.unit);
            const auto choices = juce::StringArray::fromTokens (unit, "|", "");   // "Master|Aggressive": a choice, in steps
            s->setRange (d.min, d.max, choices.size() > 1 ? 1.0 : 0.0);
            if (d.mid > d.min && d.mid < d.max) s->setSkewFactorFromMidPoint (d.mid);
            const bool fraction = d.max <= 1.5f;   // a "%" stored 0..1 (most) or already in percent (width: 0..200)
            s->textFromValueFunction = [unit, choices, fraction] (double v)
            {
                if (choices.size() > 1) return choices[juce::jlimit (0, choices.size() - 1, juce::roundToInt (v))];
                if (unit == "%") return juce::String (juce::roundToInt (fraction ? v * 100 : v)) + "%";
                if (unit == "Hz" && v >= 1000) return juce::String (v / 1000.0, 2) + " kHz";
                return juce::String (v, std::abs (v) < 10 ? 2 : (std::abs (v) < 100 ? 1 : 0)) + (unit.isEmpty() ? "" : " " + unit);
            };
            s->setDoubleClickReturnValue (true, d.def);
            s->getProperties().set ("accent0", (juce::int64) (juce::String (d.id) == "mix" ? neo::magenta : neo::cyan).getARGB());
            s->setValue (f.stored (i), juce::dontSendNotification);
            s->updateText();
            s->onDragStart = [this] { undoStep(); };
            s->onValueChange = [this, i, s] { fx->set (i, (float) s->getValue()); };
            addAndMakeVisible (s);
            labels.add (d.name);
            paramIndex.push_back (i);
        }
        setSize (300, headH + keyH() + rowH * (int) order.size() + 8);
    }
    int keyH() const { return fx->keyed() ? rowH + 4 : 0; }
    void fillKeys()
    {
        key.clear (juce::dontSendNotification);
        keyTracks.clear();
        key.addItem (juce::String (fx->kind()) == "ducker" ? "(no key: off)" : "(itself)", 1);
        for (auto* t : te::getAudioTracks (fx->edit))
            if (t != fx->getOwnerTrack()) { keyTracks.add (t); key.addItem (t->getName(), keyTracks.size() + 1); }
        auto* k = Session::keyOf (*fx);
        key.setSelectedItemIndex (k != nullptr ? keyTracks.indexOf (k) + 1 : 0, juce::dontSendNotification);
    }

    CDEffect* getEffect() { return fx.get(); }
    void refresh()
    {
        onBtn.setToggleState (fx->isEnabled(), juce::dontSendNotification);
        if (fx->keyed() && ! key.isPopupActive()) fillKeys();
        for (size_t k = 0; k < paramIndex.size(); ++k)
            if (! sliders[(int) k]->isMouseButtonDown())
                sliders[(int) k]->setValue (fx->stored (paramIndex[k]), juce::dontSendNotification);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        neo::drawPanel (g, r, 7.0f);
        const auto col = fx->isEnabled() ? neo::teal : neo::textFaint;
        g.setColour (col); g.setFont (neo::caps (11.5f));
        const int stage = (int) fx->state.getProperty ("cdMasterStage", -1);
        const juce::String tag = ! (bool) fx->state.getProperty ("cdMastering", false) ? juce::String()
                               : stage > 0 ? "STAGE " + juce::String (stage) + "  " : "MASTERING  ";
        g.drawText (juce::String (num) + "  " + tag + fx->getName().toUpperCase(), juce::Rectangle<int> (12, 0, 200, fx->isSectionEffect() ? headH - 10 : headH), juce::Justification::centredLeft);
        if (fx->isSectionEffect())
        {   // works on part of the track: where
            juce::StringArray parts;
            for (auto& r : fx->sections()) parts.add (timeLabel (r.getStart()) + "-" + timeLabel (r.getEnd()));
            g.setFont (neo::caps (8.5f)); g.setColour (neo::amber);
            g.drawText ("ONLY " + parts.joinIntoString (", "), juce::Rectangle<int> (12, headH - 11, getWidth() - 24, 10), juce::Justification::centredLeft, true);
            g.setFont (neo::font (11.0f));
        }
        g.setFont (neo::font (11.0f));
        if (fx->keyed())
        {
            g.setColour (neo::amber); g.drawText (juce::String (fx->kind()) == "ducker" ? "Ducks under" : "Makes room for", 12, headH, 96, rowH, juce::Justification::centredLeft);
        }
        for (int k = 0; k < labels.size(); ++k)
        {
            g.setColour (k == 0 ? neo::magenta.withAlpha (0.9f) : neo::textDim);
            g.drawText (labels[k], 12, headH + keyH() + k * rowH, 96, rowH, juce::Justification::centredLeft);
        }
    }
    void resized() override
    {
        auto head = juce::Rectangle<int> (0, 4, getWidth() - 8, headH - 8);
        removeBtn.setBounds (head.removeFromRight (22)); head.removeFromRight (3);
        downBtn.setBounds (head.removeFromRight (22)); head.removeFromRight (3);
        upBtn.setBounds (head.removeFromRight (22)); head.removeFromRight (6);
        onBtn.setBounds (head.removeFromRight (38));
        if (fx->keyed()) key.setBounds (108, headH + 1, getWidth() - 116, rowH - 2);
        for (int k = 0; k < sliders.size(); ++k)
            sliders[k]->setBounds (108, headH + keyH() + k * rowH, getWidth() - 116, rowH);
    }

private:
    void undoStep() { fx->edit.getUndoManager().beginNewTransaction ("Effect"); }
    juce::ReferenceCountedObjectPtr<CDEffect> fx;
    int num;
    juce::TextButton onBtn { "ON" }, upBtn { "^" }, downBtn { "v" }, removeBtn { "X" };
    juce::OwnedArray<juce::Slider> sliders;
    juce::ComboBox key;
    juce::Array<te::AudioTrack*> keyTracks;
    juce::StringArray labels;
    std::vector<int> paramIndex;
};

/** The first EQ in a chain, drawn as its curve on an LCD: what it does to each frequency, 20 Hz to 20 kHz. */
class EqCurve : public juce::Component
{
public:
    static constexpr int height = 104;
    void show (CDEffect* fx, juce::Colour c) { eq = fx; colour = c; repaint(); }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        neo::drawWell (g, r, 7.0f);
        auto plot = r.reduced (10.0f, 14.0f).withTrimmedTop (4.0f);
        g.setFont (neo::caps (7.5f)); g.setColour (neo::textFaint);
        g.drawText ("EQ", r.reduced (10.0f, 4.0f).removeFromTop (10.0f).toNearestInt(), juce::Justification::centredLeft);
        auto xOf = [&] (double hz) { return plot.getX() + (float) (std::log (hz / 20.0) / std::log (1000.0)) * plot.getWidth(); };
        auto yOf = [&] (double db) { return plot.getCentreY() - (float) (juce::jlimit (-18.0, 18.0, db) / 18.0) * plot.getHeight() * 0.5f; };
        g.setColour (juce::Colour (0xff232327));
        for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 }) g.drawVerticalLine ((int) xOf (hz), plot.getY(), plot.getBottom());
        for (double db : { -12.0, -6.0, 6.0, 12.0 }) g.drawHorizontalLine ((int) yOf (db), plot.getX(), plot.getRight());
        g.setColour (juce::Colour (0xff35353b)); g.drawHorizontalLine ((int) yOf (0), plot.getX(), plot.getRight());
        g.setColour (neo::textFaint);
        const std::pair<double, const char*> marks[] { { 100.0, "100" }, { 1000.0, "1K" }, { 10000.0, "10K" } };
        for (auto& m : marks)
            g.drawText (m.second, juce::Rectangle<float> (xOf (m.first) - 15.0f, plot.getBottom() + 1.0f, 30.0f, 10.0f).toNearestInt(), juce::Justification::centred);
        if (eq == nullptr) return;
        juce::Path curve, fill;
        constexpr int n = 160;
        const double sr = 48000.0;
        for (int i = 0; i <= n; ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, i / (double) n);
            const float x = plot.getX() + plot.getWidth() * (float) i / n, y = yOf (responseDb (hz, sr));
            if (i == 0) { curve.startNewSubPath (x, y); fill.startNewSubPath (x, yOf (0)); }
            else curve.lineTo (x, y);
            fill.lineTo (x, y);
        }
        fill.lineTo (plot.getRight(), yOf (0)); fill.closeSubPath();
        g.setColour (colour.withAlpha (0.16f)); g.fillPath (fill);
        juce::DropShadow (colour.withAlpha (0.6f), 6, {}).drawForPath (g, curve);
        g.setColour (colour.brighter (0.2f)); g.strokePath (curve, juce::PathStrokeType (1.8f));
    }
private:
    CDEffect* eq = nullptr;
    juce::Colour colour { neo::teal };
    double responseDb (double hz, double sr) const
    {
        using C = juce::dsp::IIR::Coefficients<float>;
        auto v = [this] (const juce::String& id) { return eq->stored (eq->indexOf (id)); };
        auto gain = [] (float db) { return juce::Decibels::decibelsToGain (db); };
        const double nyq = sr * 0.49;
        auto f = [nyq] (float x) { return (float) juce::jmin ((double) x, nyq); };
        double mag = 1.0;
        if (v ("highpass_hz") > 20.5f) mag *= C::makeHighPass (sr, f (v ("highpass_hz")))->getMagnitudeForFrequency (hz, sr);
        mag *= C::makeLowShelf (sr, f (v ("low_hz")), 0.71f, gain (v ("low_db")))->getMagnitudeForFrequency (hz, sr);
        for (juce::String b : { "mid1", "mid2", "mid3", "mid4" })
            mag *= C::makePeakFilter (sr, f (v (b + "_hz")), v (b + "_q"), gain (v (b + "_db")))->getMagnitudeForFrequency (hz, sr);
        mag *= C::makeHighShelf (sr, f (v ("high_hz")), 0.71f, gain (v ("high_db")))->getMagnitudeForFrequency (hz, sr);
        if (v ("lowpass_hz") < 19990.0f) mag *= C::makeLowPass (sr, f (v ("lowpass_hz")))->getMagnitudeForFrequency (hz, sr);
        return juce::Decibels::gainToDecibels (mag, -60.0);
    }
};

class ChainPanel : public juce::Component
{
public:
    static constexpr int width = 330;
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
            if (track == nullptr && master == nullptr) return;
            juce::PopupMenu m;
            int id = 1;
            for (auto& et : effectTypes()) m.addItem (id++, et.display);
            juce::Component::SafePointer<ChainPanel> safe (this);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addBtn), [safe] (int r)
            {
                if (safe == nullptr || r <= 0) return;
                const auto kind = effectTypes()[(size_t) r - 1].kind;
                if (safe->master != nullptr)
                {
                    safe->master->edit().getUndoManager().beginNewTransaction ("Add master effect");
                    safe->master->addMasterEffect (kind);
                }
                else if (safe->track != nullptr)
                {
                    safe->track->edit.getUndoManager().beginNewTransaction ("Add effect");
                    Session::addEffect (*safe->track, kind);
                }
            });
        };
        viewport.setViewedComponent (&cards, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
        addChildComponent (eqCurve);
    }

    void showTrack (te::AudioTrack* t)
    {
        if (t != track.get() || master != nullptr) { track = t; master = nullptr; cardList.clear(); }
        role.setVisible (true);
        refresh();
    }
    /** The master's chain: every track summed, before the master level. */
    void showMaster (Session& s)
    {
        if (master != &s || track != nullptr) { track = nullptr; master = &s; cardList.clear(); }
        role.setVisible (false);
        refresh();
    }
    bool showingMaster() const { return master != nullptr; }
    te::AudioTrack* getTrack() { return track.get(); }

    /** Follows the session: rebuilds the cards if the chain changed, else updates their values. */
    void refresh()
    {
        if (track == nullptr && master == nullptr) { cardList.clear(); repaint(); return; }
        if (track != nullptr)
        {
            const auto r = Session::role (*track);
            if (role.getText() != r) role.setSelectedItemIndex (trackRoles().indexOf (r), juce::dontSendNotification);
        }
        auto c = master != nullptr ? master->masterChain() : Session::chain (*track);
        bool same = c.size() == cardList.size();
        for (int i = 0; same && i < c.size(); ++i) same = cardList[i]->getEffect() == c[i];
        if (! same)
        {
            cardList.clear();
            for (int i = 0; i < c.size(); ++i)
                cards.addAndMakeVisible (cardList.add (new EffectCard (*c[i], i + 1)));
        }
        else
            for (auto* card : cardList) card->refresh();
        CDEffect* eq = nullptr;
        for (auto* fx : c) if (eq == nullptr && juce::String (fx->kind()) == "eq") eq = fx;
        eqCurve.show (eq, master != nullptr ? neo::amber : track != nullptr ? track->getColour() : neo::teal);
        if (eqCurve.isVisible() != (eq != nullptr)) { eqCurve.setVisible (eq != nullptr); resized(); }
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
            if (eqCurve.isVisible()) r.removeFromTop (EqCurve::height + 6);
            g.drawText ("CHAIN  (BEFORE THE MASTER LEVEL)", r.removeFromTop (22), juce::Justification::centredLeft);
        }
        else
        {
            g.drawText ("TRACK", r.removeFromTop (14), juce::Justification::centredLeft);
            g.setFont (neo::caps (15.0f)); g.setColour (track ? track->getColour() : neo::textDim);
            g.drawText (track ? track->getName().toUpperCase() : "NO TRACK SELECTED", r.removeFromTop (24), juce::Justification::centredLeft, true);
            g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
            g.drawText ("WHAT'S ON IT", r.removeFromTop (18), juce::Justification::bottomLeft);
            r.removeFromTop (30);
            if (eqCurve.isVisible()) r.removeFromTop (EqCurve::height + 6);
            g.drawText ("CHAIN  (BEFORE LEVEL AND PAN)", r.removeFromTop (22), juce::Justification::centredLeft);
        }
        if ((track != nullptr || master != nullptr) && cardList.isEmpty())
        {
            g.setFont (neo::font (12.5f)); g.setColour (neo::textDim);
            g.drawFittedText ("No effects yet. Add one, or ask Claude to fill the chain to match your reference.",
                              getLocalBounds().reduced (16, 0).withTrimmedTop (160).withHeight (60), juce::Justification::centredTop, 3);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        r.removeFromTop (14 + 24 + 18);
        role.setBounds (r.removeFromTop (26));
        r.removeFromTop (4);
        if (eqCurve.isVisible()) { eqCurve.setBounds (r.removeFromTop (EqCurve::height)); r.removeFromTop (6); }
        auto chainRow = r.removeFromTop (22);
        addBtn.setBounds (chainRow.removeFromRight (110));
        r.removeFromTop (6);
        viewport.setBounds (r);
        layoutCards();
    }

private:
    void layoutCards()
    {
        int y = 0;
        const int w = juce::jmax (200, viewport.getMaximumVisibleWidth());
        for (auto* c : cardList) { c->setBounds (0, y, w, c->getHeight()); y += c->getHeight() + 6; }
        cards.setSize (w, juce::jmax (y, 10));
    }

    te::AudioTrack::Ptr track;
    Session* master = nullptr;
    juce::ComboBox role;
    juce::TextButton addBtn { "+ ADD EFFECT" };
    juce::Viewport viewport;
    juce::Component cards;
    juce::OwnedArray<EffectCard> cardList;
    EqCurve eqCurve;
};
} // namespace cdd

namespace cdd
{
/** Claude's changes, newest first, each with its reason. Nothing to approve: the user changes anything they like on the tracks. */
class ChangesPanel : public juce::Component
{
public:
    /** keep / reject: (command, change id or "all") -> runs it through the DAW's commands */
    std::function<void(const juce::String&, const juce::String&)> onDecide;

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
        auto sg = session.edit().state.getChildWithName ("CDSUGGEST");
        if (sg.isValid() && sg.getNumChildren() > 0)
        {
            songs = std::make_unique<SongsCard> (sg);
            list.addAndMakeVisible (*songs);
        }
        auto rv = session.edit().state.getChildWithName ("CDREVIEW");
        if (rv.isValid() && rv.getNumChildren() + rv["summary"].toString().length() > 0)
        {
            review = std::make_unique<ReviewCard> (rv);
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
        if (rows.isEmpty() && review == nullptr && songs == nullptr)
        {
            g.setFont (neo::font (12.5f)); g.setColour (neo::textDim);
            g.drawFittedText ("Nothing yet. When Claude changes the mix, each change shows here with its reason. "
                              "Change anything you like on the tracks afterwards.",
                              getLocalBounds().reduced (16, 0).withTrimmedTop (60).withHeight (80), juce::Justification::centredTop, 4);
        }
    }
    void resized() override
    {
        viewport.setBounds (getLocalBounds().reduced (12, 6));
        layoutRows();
    }

private:
    /** Claude's review of the mix: what it heard, as findings, at the top of the list. */
    struct ReviewCard : public juce::Component
    {
        explicit ReviewCard (juce::ValueTree v) : review (v) {}
        juce::ValueTree review;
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
            return 34 + (int) std::ceil (t.getHeight()) + 12;
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            neo::drawPanel (g, r, 6.0f);
            g.setColour (neo::teal); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.2f);
            auto area = getLocalBounds().reduced (14, 8);
            g.setFont (neo::caps (10.5f)); g.setColour (neo::teal);
            g.drawText ("CLAUDE'S REVIEW  /  " + stageName (review["stage"].toString()), area.removeFromTop (18), juce::Justification::centredLeft);
            g.setFont (neo::caps (8.5f)); g.setColour (neo::textFaint);
            g.drawText (review["when"].toString(), getLocalBounds().reduced (14, 8).removeFromTop (18), juce::Justification::centredRight);
            area.removeFromTop (6);
            juce::TextLayout t; t.createLayout (text (getWidth()), (float) area.getWidth());
            t.draw (g, area.toFloat());
        }
    };
    std::unique_ptr<ReviewCard> review;

    /** Claude's reference suggestions: songs in the stems' own genre, each with why it fits. */
    struct SongsCard : public juce::Component
    {
        explicit SongsCard (juce::ValueTree v) : songs (v) {}
        juce::ValueTree songs;
        juce::AttributedString text() const
        {
            juce::AttributedString a;
            bool first = true;
            for (auto s : songs)
            {
                a.append (juce::String (first ? "" : "\n\n") + s["artist"].toString() + "  /  " + s["title"].toString(), neo::font (12.5f, true), neo::text);
                juce::StringArray more;
                if (s["album"].toString().isNotEmpty()) more.add (s["album"].toString());
                if (s["year"].toString().isNotEmpty()) more.add (s["year"].toString());
                if (! more.isEmpty()) a.append ("\n" + more.joinIntoString (", "), neo::font (11.5f), neo::textFaint);
                if (s["why"].toString().isNotEmpty()) a.append ("\n" + s["why"].toString(), neo::font (12.0f), neo::textDim);
                first = false;
            }
            a.append ("\n\nDrop your copy of one on the REFERENCE lane to use it.", neo::font (11.5f), neo::textFaint);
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
            const auto genre = songs["genre"].toString();
            g.setFont (neo::caps (10.5f)); g.setColour (neo::amber);
            g.drawText ("REFERENCE SUGGESTIONS" + (genre.isEmpty() ? juce::String() : "  /  " + genre.toUpperCase()), area.removeFromTop (18), juce::Justification::centredLeft, true);
            area.removeFromTop (6);
            juce::TextLayout t; t.createLayout (text(), (float) area.getWidth());
            t.draw (g, area.toFloat());
        }
    };
    std::unique_ptr<SongsCard> songs;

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
            const auto col = change.status == Change::rejected ? neo::textFaint : neo::teal;
            g.setColour (col); g.fillRoundedRectangle (r.removeFromLeft (4.0f).reduced (0, 5.0f), 2.0f);
            auto area = getLocalBounds().reduced (12, 6);
            g.setFont (neo::font (12.0f, true));
            g.setColour (change.status == Change::rejected ? neo::textFaint : neo::text);
            g.drawText (change.what, area.removeFromTop (18), juce::Justification::centredLeft, true);
            if (change.status == Change::rejected)
            {   // taken back by Claude at the user's request
                g.setFont (neo::caps (9.0f)); g.setColour (col);
                g.drawText ("TAKEN BACK", getLocalBounds().reduced (12, 6).removeFromTop (18), juce::Justification::centredRight);
            }
            g.setFont (neo::font (12.0f)); g.setColour (neo::textDim);
            g.drawFittedText (change.reason.isEmpty() ? "(no reason given)" : change.reason, area, juce::Justification::topLeft, 8, 1.0f);
        }
    };

    void layoutRows()
    {
        const int w = juce::jmax (200, viewport.getMaximumVisibleWidth());
        int y = 0;
        if (songs != nullptr) { const int h = songs->heightFor (w); songs->setBounds (0, y, w, h); y += h + 8; }
        if (review != nullptr) { const int h = review->heightFor (w); review->setBounds (0, y, w, h); y += h + 8; }
        for (auto* r : rows) { const int h = r->heightFor (w); r->setBounds (0, y, w, h); y += h + 4; }
        list.setSize (w, juce::jmax (y, 10));
    }

    Session& session;
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;
};

/** The right side: the selected track's chain, or Claude's changes. */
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
        changesTab.setButtonText (n > 0 ? "CLAUDE'S CHANGES (" + juce::String (n) + ")" : "CLAUDE'S CHANGES");
        changes.refresh();
    }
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
    juce::TextButton chainTab { "CHAIN" }, changesTab { "CLAUDE'S CHANGES" };
    ChainPanel chain;
    ChangesPanel changes;
};
} // namespace cdd
