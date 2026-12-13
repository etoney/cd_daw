#pragma once
// The selected track's chain: what's on the track, its effects in order, each with an on/off, a MIX and its settings.
#include "Session.h"
#include "NeonTheme.h"

namespace cdd
{
class EffectCard : public juce::Component
{
public:
    static constexpr int rowH = 24, headH = 30;
    EffectCard (te::AudioTrack& t, CDEffect& f, int number) : track (&t), fx (&f), num (number)
    {
        for (auto* b : { &onBtn, &upBtn, &downBtn, &removeBtn }) addAndMakeVisible (*b);
        onBtn.setClickingTogglesState (true);
        onBtn.setToggleState (f.isEnabled(), juce::dontSendNotification);
        onBtn.onClick = [this] { undoStep(); fx->setOn (onBtn.getToggleState()); };
        onBtn.setTooltip ("On / off");
        upBtn.setTooltip ("Earlier in the chain");
        downBtn.setTooltip ("Later in the chain");
        removeBtn.setTooltip ("Remove this effect");
        upBtn.onClick = [this] { undoStep(); Session::moveEffect (*track, *fx, num - 2); };
        downBtn.onClick = [this] { undoStep(); Session::moveEffect (*track, *fx, num); };
        removeBtn.onClick = [this]
        {
            auto t = track; auto f = fx;
            juce::MessageManager::callAsync ([t, f] { t->edit.getUndoManager().beginNewTransaction ("Remove effect"); Session::removeEffect (*f); });
        };
        auto& defs = f.getParamDefs();
        // MIX first, then the rest
        std::vector<int> order { f.indexOf ("mix") };
        for (int i = 0; i < (int) defs.size(); ++i) if (juce::String (defs[(size_t) i].id) != "mix") order.push_back (i);
        for (int i : order)
        {
            auto* s = sliders.add (new juce::Slider());
            auto& d = defs[(size_t) i];
            s->setSliderStyle (juce::Slider::LinearHorizontal);
            s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 18);
            s->setRange (d.min, d.max, 0.0);
            if (d.mid > d.min && d.mid < d.max) s->setSkewFactorFromMidPoint (d.mid);
            const juce::String unit (d.unit);
            s->textFromValueFunction = [unit] (double v)
            {
                if (unit == "%") return juce::String (juce::roundToInt (v * 100)) + "%";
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
        setSize (300, headH + rowH * (int) order.size() + 8);
    }

    CDEffect* getEffect() { return fx.get(); }
    void refresh()
    {
        onBtn.setToggleState (fx->isEnabled(), juce::dontSendNotification);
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
        g.drawText (juce::String (num) + "  " + fx->getName().toUpperCase(), juce::Rectangle<int> (12, 0, 150, headH), juce::Justification::centredLeft);
        g.setFont (neo::font (11.0f));
        for (int k = 0; k < labels.size(); ++k)
        {
            g.setColour (k == 0 ? neo::magenta.withAlpha (0.9f) : neo::textDim);
            g.drawText (labels[k], 12, headH + k * rowH, 96, rowH, juce::Justification::centredLeft);
        }
    }
    void resized() override
    {
        auto head = juce::Rectangle<int> (0, 4, getWidth() - 8, headH - 8);
        removeBtn.setBounds (head.removeFromRight (22)); head.removeFromRight (3);
        downBtn.setBounds (head.removeFromRight (22)); head.removeFromRight (3);
        upBtn.setBounds (head.removeFromRight (22)); head.removeFromRight (6);
        onBtn.setBounds (head.removeFromRight (38));
        for (int k = 0; k < sliders.size(); ++k)
            sliders[k]->setBounds (108, headH + k * rowH, getWidth() - 116, rowH);
    }

private:
    void undoStep() { track->edit.getUndoManager().beginNewTransaction ("Effect"); }
    te::AudioTrack::Ptr track;
    juce::ReferenceCountedObjectPtr<CDEffect> fx;
    int num;
    juce::TextButton onBtn { "ON" }, upBtn { "^" }, downBtn { "v" }, removeBtn { "X" };
    juce::OwnedArray<juce::Slider> sliders;
    juce::StringArray labels;
    std::vector<int> paramIndex;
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
            if (track == nullptr) return;
            juce::PopupMenu m;
            int id = 1;
            for (auto& et : effectTypes()) m.addItem (id++, et.display);
            juce::Component::SafePointer<ChainPanel> safe (this);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addBtn), [safe] (int r)
            {
                if (safe == nullptr || safe->track == nullptr || r <= 0) return;
                safe->track->edit.getUndoManager().beginNewTransaction ("Add effect");
                Session::addEffect (*safe->track, effectTypes()[(size_t) r - 1].kind);
            });
        };
        viewport.setViewedComponent (&cards, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
    }

    void showTrack (te::AudioTrack* t)
    {
        if (t != track.get()) { track = t; cardList.clear(); }
        refresh();
    }
    te::AudioTrack* getTrack() { return track.get(); }

    /** Follows the session: rebuilds the cards if the chain changed, else updates their values. */
    void refresh()
    {
        if (track == nullptr) { cardList.clear(); repaint(); return; }
        const auto r = Session::role (*track);
        if (role.getText() != r) role.setSelectedItemIndex (trackRoles().indexOf (r), juce::dontSendNotification);
        auto c = Session::chain (*track);
        bool same = c.size() == cardList.size();
        for (int i = 0; same && i < c.size(); ++i) same = cardList[i]->getEffect() == c[i];
        if (! same)
        {
            cardList.clear();
            for (int i = 0; i < c.size(); ++i)
                cards.addAndMakeVisible (cardList.add (new EffectCard (*track, *c[i], i + 1)));
        }
        else
            for (auto* card : cardList) card->refresh();
        layoutCards();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (neo::bgTop.withAlpha (0.92f)); g.fillRect (getLocalBounds());
        g.setColour (neo::edge); g.drawVerticalLine (0, 0, (float) getHeight());
        auto r = getLocalBounds().reduced (12, 8);
        g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
        g.drawText ("TRACK", r.removeFromTop (14), juce::Justification::centredLeft);
        g.setFont (neo::caps (15.0f)); g.setColour (track ? track->getColour() : neo::textDim);
        g.drawText (track ? track->getName().toUpperCase() : "NO TRACK SELECTED", r.removeFromTop (24), juce::Justification::centredLeft, true);
        g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
        g.drawText ("WHAT'S ON IT", r.removeFromTop (18), juce::Justification::bottomLeft);
        r.removeFromTop (30);
        g.drawText ("CHAIN  (BEFORE LEVEL AND PAN)", r.removeFromTop (22), juce::Justification::centredLeft);
        if (track != nullptr && cardList.isEmpty())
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
    juce::ComboBox role;
    juce::TextButton addBtn { "+ ADD EFFECT" };
    juce::Viewport viewport;
    juce::Component cards;
    juce::OwnedArray<EffectCard> cardList;
};
} // namespace cdd
