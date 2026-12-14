#pragma once
// The window: drop stems in, line them up, play, set levels, save and export the mix.
#include "Session.h"
#include "NeonTheme.h"
#include "ChainPanel.h"
#include "ReferencePlayer.h"
#include "ProjectsScreen.h"
#include "MeterBar.h"
#include "DawControl.h"
#include "StageBar.h"
#include "HeaderParts.h"
#include "CrucibleAssets.h"

namespace cdd
{
//==============================================================================
/** What the timeline shows: where it starts and how many pixels a second takes. */
struct View
{
    double start = 0.0;            // seconds at the left edge of the lanes
    double pps = 40.0;             // pixels per second
    bool snap = true;
    te::Clip* selected = nullptr;
    te::AudioTrack* selectedTrack = nullptr;   // its chain shows on the right
    std::function<void()> changed;

    int x (double t) const { return (int) std::round ((t - start) * pps); }
    double t (int px) const { return start + px / pps; }
    void select (te::Clip* c) { selected = c; if (changed) changed(); }
};

inline juce::String timeString (double s, bool ms = true)
{
    s = juce::jmax (0.0, s);
    const int m = (int) (s / 60.0);
    const double r = s - m * 60.0;
    return ms ? juce::String::formatted ("%d:%06.3f", m, r) : juce::String::formatted ("%d:%02d", m, (int) r);
}

class DawLookAndFeel : public neo::LookAndFeel
{
public:
    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minP, float maxP,
                           juce::Slider::SliderStyle st, juce::Slider& s) override
    {
        if (st != juce::Slider::LinearHorizontal) { neo::LookAndFeel::drawLinearSlider (g, x, y, w, h, pos, minP, maxP, st, s); return; }
        const float cy = (float) y + (float) h * 0.5f;
        g.setColour (juce::Colour (0xff26262b)); g.fillRoundedRectangle ((float) x, cy - 2.0f, (float) w, 4.0f, 2.0f);
        const auto c = juce::Colour ((juce::uint32) (juce::int64) s.getProperties().getWithDefault ("accent0", (juce::int64) neo::teal.getARGB()));
        const bool centred = s.getMinimum() < 0 && s.getMaximum() > 0 && (bool) s.getProperties().getWithDefault ("centred", false);
        const float from = centred ? (float) x + (float) w * 0.5f : (float) x;
        g.setColour (c.withAlpha (s.isEnabled() ? 0.9f : 0.3f));
        g.fillRect (juce::Rectangle<float> (juce::jmin (from, pos), cy - 2.0f, std::abs (pos - from), 4.0f));
        auto thumb = juce::Rectangle<float> (pos - 4.5f, cy - 7.0f, 9.0f, 14.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xfff2f2f4), thumb.getX(), thumb.getY(), juce::Colour (0xffa4a4ab), thumb.getX(), thumb.getBottom(), false));
        g.fillRoundedRectangle (thumb, 2.5f);
        g.setColour (juce::Colours::black.withAlpha (0.55f)); g.drawRoundedRectangle (thumb, 2.5f, 0.8f);
    }
};

//==============================================================================
class ClipView : public juce::Component, private juce::Timer
{
public:
    ClipView (Session& s, View& v, te::Clip& c, std::function<te::AudioTrack*(int screenY)> trackAt)
        : session (s), view (v), clip (&c), findTrack (std::move (trackAt))
    {
        setWantsKeyboardFocus (true);
        if (auto* w = dynamic_cast<te::WaveAudioClip*> (&c))
            thumb = std::make_unique<te::SmartThumbnail> (c.edit.engine, w->getPlaybackFile(), *this, &c.edit);
        startTimerHz (4);   // until the waveform has been read
    }

    te::Clip& getClip() { return *clip; }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f, 2.0f);
        auto* tr = dynamic_cast<te::Track*> (clip->getClipTrack());
        const auto col = tr != nullptr ? tr->getColour() : neo::teal;
        const bool sel = view.selected == clip.get();
        auto* at = dynamic_cast<te::AudioTrack*> (tr);
        bool anySolo = false;
        for (auto* t : te::getAudioTracks (clip->edit)) anySolo = anySolo || t->isSolo (false);
        const bool heard = at == nullptr || (! at->isMuted (true) && (! anySolo || at->isSolo (false)));
        if (! heard) g.beginTransparencyLayer (0.35f);
        g.setColour (col.withAlpha (sel ? 0.30f : 0.18f)); g.fillRoundedRectangle (r, 5.0f);
        g.setColour (col.withAlpha (sel ? 1.0f : 0.55f)); g.drawRoundedRectangle (r, 5.0f, sel ? 2.0f : 1.0f);
        auto head = r.removeFromTop (17.0f);
        g.setColour (col.withAlpha (0.35f)); g.fillRoundedRectangle (head.reduced (1.0f, 1.0f), 4.0f);
        g.setColour (neo::text); g.setFont (neo::font (11.5f, true));
        g.drawText (clip->getName(), head.reduced (7.0f, 0).toNearestInt(), juce::Justification::centredLeft, true);
        if (thumb != nullptr && thumb->getTotalLength() > 0)
        {
            const auto pos = clip->getPosition();
            const double off = pos.getOffset().inSeconds();
            const auto area = r.reduced (0, 2.0f).toNearestInt();
            g.setColour (col.brighter (0.4f).withAlpha (0.85f));
            const te::TimeRange range (te::TimePosition::fromSeconds (off), te::TimePosition::fromSeconds (off + pos.getLength().inSeconds()));
            if (thumb->getNumChannels() > 1)
            {
                auto a = area;
                thumb->drawChannel (g, a.removeFromTop (a.getHeight() / 2), range, 0, 1.0f);
                thumb->drawChannel (g, a, range, 1, 1.0f);
            }
            else
                thumb->drawChannel (g, area, range, 0, 1.0f);
        }
        if (! heard) g.endTransparencyLayer();
        if (dragging)
        {
            auto tag = getLocalBounds().removeFromTop (17).removeFromRight (120).reduced (2);
            g.setColour (neo::bg.withAlpha (0.85f)); g.fillRoundedRectangle (tag.toFloat(), 3.0f);
            g.setColour (snappedNow ? neo::amber : neo::cyan); g.setFont (neo::font (11.0f, true));
            g.drawText ((snappedNow ? "SNAP " : "") + timeString (clip->getPosition().getStart().inSeconds()), tag, juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        view.select (clip.get());
        if (e.mods.isPopupMenu()) { showMenu(); return; }
        dragStart = clip->getPosition().getStart().inSeconds();
        dragging = false;
        clip->edit.getUndoManager().beginNewTransaction ("Move clip");
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        if (! dragging && e.getDistanceFromDragStart() < 3) return;
        dragging = true;
        double want = juce::jmax (0.0, dragStart + e.getDistanceFromDragStartX() / view.pps);
        snappedNow = false;
        if (view.snap && ! e.mods.isShiftDown())   // Shift: free, no snapping
        {
            const double len = clip->getPosition().getLength().inSeconds();
            const double within = 8.0 / view.pps;
            double best = within;
            for (auto p : session.snapPoints (clip.get()))
                for (double edge : { 0.0, len })   // the clip's start or its end lands on the point
                {
                    const double d = std::abs ((want + edge) - p.inSeconds());
                    if (d < best) { best = d; want = p.inSeconds() - edge; snappedNow = true; }
                }
            want = juce::jmax (0.0, want);
        }
        Session::moveClip (*clip, te::TimePosition::fromSeconds (want));
        // up or down onto another track
        if (auto* t = findTrack (e.getScreenY()))
            if (t != clip->getClipTrack())
                clip->moveTo (*t);
        if (auto* p = getParentComponent()) p->resized();
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override { dragging = false; snappedNow = false; repaint(); }

    bool keyPressed (const juce::KeyPress& k) override
    {
        const double step = k.getModifiers().isShiftDown() ? 0.010 : 0.001;   // 1 ms, Shift 10 ms
        auto start = clip->getPosition().getStart().inSeconds();
        if (k.getKeyCode() == juce::KeyPress::leftKey)  { nudge (start - step); return true; }
        if (k.getKeyCode() == juce::KeyPress::rightKey) { nudge (start + step); return true; }
        if (k.getKeyCode() == juce::KeyPress::deleteKey || k.getKeyCode() == juce::KeyPress::backspaceKey)
        { deleteClip(); return true; }
        return false;
    }

private:
    void nudge (double s)
    {
        Session::moveClip (*clip, te::TimePosition::fromSeconds (s));
        if (auto* p = getParentComponent()) p->resized();
        repaint();
    }
    void deleteClip()
    {
        auto c = clip;
        view.select (nullptr);
        c->removeFromParent();   // the lanes rebuild and delete this view
    }
    void showMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "Start at 0:00");
        m.addItem (2, "Start at the playhead");
        m.addSeparator();
        m.addItem (3, "Delete clip");
        juce::Component::SafePointer<ClipView> safe (this);
        m.showMenuAsync ({}, [safe] (int r)
        {
            if (safe == nullptr) return;
            if (r == 1) safe->nudge (0.0);
            if (r == 2) safe->nudge (safe->session.transport().getPosition().inSeconds());
            if (r == 3) safe->deleteClip();
        });
    }
    void timerCallback() override
    {
        repaint();
        if (thumb == nullptr || thumb->isFullyLoaded()) stopTimer();
    }

    Session& session;
    View& view;
    te::Clip::Ptr clip;
    std::function<te::AudioTrack*(int)> findTrack;
    std::unique_ptr<te::SmartThumbnail> thumb;
    double dragStart = 0.0;
    bool dragging = false, snappedNow = false;
};

//==============================================================================
/** The track's type, under its name: click it to pick another (the colour and Claude's starting chain follow it). */
class RoleTag : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit RoleTag (te::AudioTrack& t) : track (&t)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setTooltip ("What's on this track: click to change it. Its colour, and the chain Claude and MIX start it with, follow it.");
    }
    std::function<void()> onChanged;
    int idealWidth() const
    {
        return juce::GlyphArrangement::getStringWidthInt (neo::caps (9.5f), Session::role (*track).toUpperCase()) + 18;
    }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        const auto col = track->getColour();
        if (isMouseOver() || open) { g.setColour (col.withAlpha (0.16f)); g.fillRoundedRectangle (r, 3.0f); }
        g.setColour (col.brighter (0.2f)); g.setFont (neo::caps (9.5f));
        g.drawText (Session::role (*track).toUpperCase(), r.withTrimmedLeft (3).withTrimmedRight (13).toNearestInt(), juce::Justification::centredLeft, false);
        juce::Path arrow;   // the menu arrow
        const float ax = r.getRight() - 9.0f, ay = r.getCentreY();
        arrow.addTriangle (ax - 3.0f, ay - 1.5f, ax + 3.0f, ay - 1.5f, ax, ay + 2.0f);
        g.fillPath (arrow);
    }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { repaint(); }
    void mouseDown (const juce::MouseEvent&) override  { showMenu (this); }
    /** The menu of track types, grouped; `target` is where it opens. */
    void showMenu (juce::Component* target)
    {
        const auto now = Session::role (*track);
        juce::PopupMenu m;
        int id = 1;
        juce::StringArray order;
        auto group = [&] (const char* title, std::initializer_list<const char*> roles)
        {
            m.addSectionHeader (title);
            for (auto* r : roles) { order.add (r); m.addItem (id++, r, true, now == r); }
        };
        group ("Drums", { "Kick", "Snare", "Toms", "Overheads", "Room", "Drums", "Percussion" });
        group ("Guitars", { "Lead Guitar", "Rhythm Guitar", "Acoustic Guitar" });
        group ("Bass", { "Bass" });
        group ("Vocals", { "Lead Vocal", "Backing Vocal" });
        group ("Keys and synths", { "Keys", "Piano", "Synth", "Strings" });
        group ("Other", { "FX", "Other" });
        open = true; repaint();
        juce::Component::SafePointer<RoleTag> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target), [safe, order] (int r)
        {
            if (safe == nullptr) return;
            safe->open = false; safe->repaint();
            if (r <= 0 || order[r - 1] == Session::role (*safe->track)) return;
            safe->track->edit.getUndoManager().beginNewTransaction ("Track type");
            Session::setRole (*safe->track, order[r - 1]);
            if (safe->onChanged) safe->onChanged();
        });
    }
private:
    te::AudioTrack::Ptr track;
    bool open = false;
};

//==============================================================================
class TrackHeader : public juce::Component
{
public:
    TrackHeader (te::AudioTrack& t) : track (&t)
    {
        name.setText (t.getName(), juce::dontSendNotification);
        name.setEditable (false, true);
        name.setFont (neo::font (13.0f, true));
        name.onTextChange = [this] { track->setName (name.getText()); };
        addAndMakeVisible (name);
        addAndMakeVisible (roleTag);
        roleTag.onChanged = [this] { refresh(); resized(); repaint(); if (onRoleChanged) onRoleChanged (*track); };
        for (auto* b : { &mute, &solo })
        {
            b->setClickingTogglesState (true);
            addAndMakeVisible (*b);
        }
        mute.setColour (juce::TextButton::buttonOnColourId, neo::amber.withAlpha (0.8f));
        solo.setColour (juce::TextButton::buttonOnColourId, neo::cyan.withAlpha (0.8f));
        mute.setColour (juce::TextButton::textColourOnId, neo::amber);
        solo.setColour (juce::TextButton::textColourOnId, neo::cyan);
        mute.setToggleState (t.isMuted (false), juce::dontSendNotification);
        solo.setToggleState (t.isSolo (false), juce::dontSendNotification);
        mute.onClick = [this] { track->edit.getUndoManager().beginNewTransaction ("Mute"); Session::setMute (*track, mute.getToggleState()); if (onMuteSolo) onMuteSolo(); };
        solo.onClick = [this] { track->edit.getUndoManager().beginNewTransaction ("Solo"); Session::setSolo (*track, solo.getToggleState()); if (onMuteSolo) onMuteSolo(); };
        mute.setTooltip ("Mute"); solo.setTooltip ("Solo");

        volume.setScrollWheelEnabled (false);   // scrolling over a track moves the list, never its level or pan
        pan.setScrollWheelEnabled (false);
        volume.setSliderStyle (juce::Slider::LinearHorizontal);
        volume.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 18);
        volume.setRange (-60.0, 6.0, 0.1);
        volume.setSkewFactorFromMidPoint (-12.0);
        volume.setDoubleClickReturnValue (true, 0.0);
        volume.setTextValueSuffix (" dB");
        volume.getProperties().set ("accent0", (juce::int64) t.getColour().getARGB());
        volume.setTooltip ("Level (double-click: 0 dB)");
        pan.setSliderStyle (juce::Slider::LinearHorizontal);
        pan.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 18);
        pan.setRange (-1.0, 1.0, 0.01);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.getProperties().set ("centred", true);
        pan.getProperties().set ("accent0", (juce::int64) juce::Colour (0xffb9b9c0).getARGB());
        pan.textFromValueFunction = [] (double v) { return std::abs (v) < 0.005 ? juce::String ("C") : (v < 0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (v) * 100)); };
        pan.setTooltip ("Pan (double-click: centre)");
        volume.setValue (Session::volumeDb (t), juce::dontSendNotification);
        pan.setValue (Session::pan (t), juce::dontSendNotification);
        pan.updateText();
        volume.onDragStart = [this] { track->edit.getUndoManager().beginNewTransaction ("Level"); };
        pan.onDragStart = [this] { track->edit.getUndoManager().beginNewTransaction ("Pan"); };
        volume.onValueChange = [this] { Session::setVolumeDb (*track, volume.getValue()); };
        pan.onValueChange = [this] { Session::setPan (*track, pan.getValue()); };
        addAndMakeVisible (volume);
        addAndMakeVisible (pan);
    }

    te::AudioTrack& getTrack() { return *track; }
    /** Shows what the session says now (after Claude or an undo changed it). */
    void refresh()
    {
        if (! name.isBeingEdited()) name.setText (track->getName(), juce::dontSendNotification);
        mute.setToggleState (track->isMuted (false), juce::dontSendNotification);
        solo.setToggleState (track->isSolo (false), juce::dontSendNotification);
        if (! volume.isMouseButtonDown()) volume.setValue (Session::volumeDb (*track), juce::dontSendNotification);
        if (! pan.isMouseButtonDown()) pan.setValue (Session::pan (*track), juce::dontSendNotification);
        volume.getProperties().set ("accent0", (juce::int64) track->getColour().getARGB());
        roleTag.setBounds (roleTag.getBounds().withWidth (juce::jmin (getWidth() - 130, roleTag.idealWidth())));
        volume.repaint(); roleTag.repaint();
    }
    std::function<void(te::AudioTrack&)> onDelete;
    std::function<void()> onMuteSolo;
    std::function<void(te::AudioTrack&)> onSelect;
    std::function<void(te::AudioTrack&)> onRoleChanged;
    bool selected = false;

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (4.0f, 2.0f);
        const auto col = track->getColour();
        g.setGradientFill (juce::ColourGradient (juce::Colour (selected ? 0xff1f1f23 : 0xff19191c), r.getX(), r.getY(),
                                                 juce::Colour (0xff111113), r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (selected ? col.withAlpha (0.85f) : neo::edge); g.drawRoundedRectangle (r.reduced (0.5f), 7.0f, selected ? 1.5f : 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.05f)); g.drawLine (r.getX() + 7.0f, r.getY() + 1.0f, r.getRight() - 7.0f, r.getY() + 1.0f, 1.0f);
        {   // the colour strip, glowing
            auto strip = r.removeFromLeft (5.0f).reduced (0, 6.0f).translated (3.0f, 0);
            juce::Path sp; sp.addRoundedRectangle (strip, 2.0f);
            juce::DropShadow (col.withAlpha (0.7f), 9, {}).drawForPath (g, sp);
            g.setColour (col); g.fillPath (sp);
        }
        ui::drawRoleIcon (g, iconArea.toFloat(), Session::role (*track), col);
        auto rows = getLocalBounds().reduced (16, 6);
        rows.removeFromTop (24);
        const int fx = Session::chain (*track).size();
        g.setColour (neo::textDim); g.setFont (neo::caps (9.5f));
        if (fx > 0)   // the type is the tag (a menu); its effects follow it
            g.drawText (juce::String (fx) + (fx == 1 ? " EFFECT" : " EFFECTS"),
                        rows.removeFromTop (16).withTrimmedLeft (roleTag.getRight() - rows.getX() + 6), juce::Justification::centredLeft, true);
        else rows.removeFromTop (16);
        g.setColour (neo::textFaint);
        g.drawText ("VOL", rows.removeFromTop (22).removeFromLeft (30), juce::Justification::centredLeft);
        g.drawText ("PAN", rows.removeFromTop (22).removeFromLeft (30), juce::Justification::centredLeft);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (16, 6);
        iconArea = juce::Rectangle<int> (r.getX(), r.getY() + 3, 30, 30);
        auto top = r.removeFromTop (24);
        top.removeFromLeft (38);
        auto typeRow = r.removeFromTop (16);   // what's on it (a menu), and its effects
        typeRow.removeFromLeft (38);
        roleTag.setBounds (typeRow.withWidth (juce::jmin (typeRow.getWidth() - 60, roleTag.idealWidth())).translated (-3, 0));
        solo.setBounds (top.removeFromRight (24).reduced (1));
        top.removeFromRight (3);
        mute.setBounds (top.removeFromRight (24).reduced (1));
        name.setBounds (top);
        auto v = r.removeFromTop (22); v.removeFromLeft (30); volume.setBounds (v);
        auto p = r.removeFromTop (22); p.removeFromLeft (30); pan.setBounds (p);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (onSelect) onSelect (*track);
        if (! e.mods.isPopupMenu()) return;
        juce::PopupMenu m;
        m.addItem (1, "Rename");
        m.addItem (3, "Track type...");
        m.addItem (2, "Delete track");
        juce::Component::SafePointer<TrackHeader> safe (this);
        m.showMenuAsync ({}, [safe] (int r)
        {
            if (safe == nullptr) return;
            if (r == 1) safe->name.showEditor();
            if (r == 3) safe->roleTag.showMenu (&safe->roleTag);
            if (r == 2 && safe->onDelete) safe->onDelete (*safe->track);
        });
    }

private:
    te::AudioTrack::Ptr track;
    juce::Rectangle<int> iconArea;
    juce::Label name;
    RoleTag roleTag { *track };
    juce::TextButton mute { "M" }, solo { "S" };
    juce::Slider volume, pan;
};

//==============================================================================
/** The lanes: one row per track, holding its clips. Lives inside a vertical Viewport with the headers. */
class Lanes : public juce::Component
{
public:
    static constexpr int rowH = 100;
    Lanes (Session& s, View& v) : session (s), view (v) {}

    void rebuild()
    {
        // keep the view of every clip that's still there (a clip being dragged keeps its view, even onto another track)
        juce::Array<te::Clip*> now;
        for (auto* t : session.tracks())
            for (auto* c : t->getClips())
                now.add (c);
        for (int i = clips.size(); --i >= 0;)
            if (! now.contains (&clips[i]->getClip()))
                clips.remove (i);
        for (auto* c : now)
        {
            bool have = false;
            for (auto* cv : clips) have = have || &cv->getClip() == c;
            if (have) continue;
            auto* cv = clips.add (new ClipView (session, view, *c, [this] (int sy) { return trackAtScreenY (sy); }));
            addAndMakeVisible (cv);
        }
        resized();
    }

    void clear() { clips.clear(); }
    void repaintClips() { for (auto* c : clips) c->repaint(); }

    te::AudioTrack* trackAtScreenY (int screenY)
    {
        const int y = getLocalPoint (nullptr, juce::Point<int> (0, screenY)).y;
        auto all = session.tracks();
        const int i = y / rowH;
        return juce::isPositiveAndBelow (i, all.size()) ? all[i] : nullptr;
    }
    int rowOf (const te::Track* t)
    {
        return session.tracks().indexOf (const_cast<te::AudioTrack*> (dynamic_cast<const te::AudioTrack*> (t)));
    }

    void paint (juce::Graphics& g) override
    {
        auto all = session.tracks();
        for (int i = 0; i < all.size(); ++i)
        {
            auto row = juce::Rectangle<int> (0, i * rowH, getWidth(), rowH);
            g.setColour (i % 2 ? neo::panel.withAlpha (0.55f) : neo::panel.withAlpha (0.35f));
            g.fillRect (row.reduced (0, 1));
        }
        // seconds grid
        const double step = view.pps >= 60 ? 1.0 : view.pps >= 15 ? 5.0 : view.pps >= 4 ? 15.0 : 60.0;
        g.setColour (neo::edge.withAlpha (0.5f));
        for (double t = std::floor (view.start / step) * step; view.x (t) < getWidth(); t += step)
            if (t >= 0) g.drawVerticalLine (view.x (t), 0.0f, (float) getHeight());
        g.setColour (neo::textFaint.withAlpha (0.6f));
        g.drawVerticalLine (view.x (0.0), 0.0f, (float) getHeight());
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        if (session.looping())
        {
            const auto lp = session.loop();
            const int x1 = view.x (lp.first), x2 = view.x (lp.second);
            if (x2 > x1)
            {
                g.setColour (neo::red.withAlpha (0.06f)); g.fillRect (x1, 0, x2 - x1, getHeight());
                g.setColour (neo::red.withAlpha (0.45f)); g.drawVerticalLine (x1, 0.0f, (float) getHeight()); g.drawVerticalLine (x2, 0.0f, (float) getHeight());
            }
        }
        const int px = view.x (session.transport().getPosition().inSeconds());
        g.setColour (neo::red.withAlpha (0.35f)); g.fillRect (px - 1, 0, 4, getHeight());
        g.setColour (neo::teal); g.fillRect (px, 0, 2, getHeight());
    }

    void resized() override
    {
        for (auto* cv : clips)
        {
            auto& c = cv->getClip();
            const int row = rowOf (c.getClipTrack() != nullptr ? dynamic_cast<te::Track*> (c.getClipTrack()) : nullptr);
            const auto pos = c.getPosition();
            const int x1 = view.x (pos.getStart().inSeconds()), x2 = view.x (pos.getEnd().inSeconds());
            cv->setBounds (x1, row * rowH + 2, juce::jmax (4, x2 - x1), rowH - 4);
            cv->setVisible (row >= 0 && x2 > 0 && x1 < getWidth());
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        view.select (nullptr);
        session.transport().setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, view.t (e.x))));
        repaint();
    }

private:
    Session& session;
    View& view;
    juce::OwnedArray<ClipView> clips;
};

//==============================================================================
class Ruler : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr int loopH = 11;   // the loop strip along the top
    Ruler (Session& s, View& v) : session (s), view (v)
    {
        setTooltip ("Click or drag to move the playhead. Drag along the top strip to set the loop (it snaps to beats); "
                    "click the loop to turn it on or off (L).");
    }
    void paint (juce::Graphics& g) override
    {
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff151517), 0, 0, juce::Colour (0xff0d0d0f), 0, (float) getHeight(), false));
        g.fillRect (getLocalBounds());
        g.setColour (juce::Colour (0xff0a0a0b)); g.fillRect (0, 0, getWidth(), loopH);
        g.setColour (neo::edge); g.drawHorizontalLine (loopH, 0, (float) getWidth()); g.drawHorizontalLine (getHeight() - 1, 0, (float) getWidth());
        // bars, faintly, from the song's tempo
        {
            auto& ts = session.edit().tempoSequence;
            const double barSec = ts.getTimeSig (0)->numerator.get() * 60.0 / juce::jmax (20.0, session.tempo()) * 4.0 / juce::jmax (1, ts.getTimeSig (0)->denominator.get());
            int every = 1;
            while (barSec * every * view.pps < 24.0) every *= 2;
            g.setColour (neo::edgeHi.withAlpha (0.8f));
            for (int bar = juce::jmax (0, (int) std::floor (view.start / barSec)); ; bar += 1)
            {
                const double t = bar * barSec;
                const int x = view.x (t);
                if (x > getWidth()) break;
                if (bar % every == 0) g.drawVerticalLine (x, (float) loopH + 1, (float) loopH + 5);
            }
        }
        const double step = view.pps >= 60 ? 1.0 : view.pps >= 15 ? 5.0 : view.pps >= 4 ? 15.0 : 60.0;
        g.setFont (neo::font (10.5f));
        for (double t = std::floor (view.start / step) * step; view.x (t) < getWidth(); t += step)
        {
            if (t < 0) continue;
            const int x = view.x (t);
            g.setColour (neo::edgeHi); g.drawVerticalLine (x, (float) getHeight() - 7, (float) getHeight());
            g.setColour (neo::textDim); g.drawText (timeString (t, false), x + 3, loopH + 1, 60, getHeight() - loopH - 3, juce::Justification::centredLeft);
        }
        // the loop
        const auto lp = session.loop();
        if (lp.second - lp.first > 0.01)
        {
            const int x1 = view.x (lp.first), x2 = view.x (lp.second);
            auto bar = juce::Rectangle<float> ((float) x1, 2.0f, (float) juce::jmax (2, x2 - x1), (float) loopH - 4.0f);
            if (session.looping())
            {
                juce::Path p; p.addRoundedRectangle (bar, 2.5f);
                juce::DropShadow (neo::red.withAlpha (0.5f), 6, {}).drawForPath (g, p);
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xffff4a4f), 0, bar.getY(), juce::Colour (0xffb5161b), 0, bar.getBottom(), false));
                g.fillPath (p);
            }
            else
            {
                g.setColour (juce::Colour (0xff3a3a40)); g.fillRoundedRectangle (bar, 2.5f);
            }
        }
        const int px = view.x (session.transport().getPosition().inSeconds());
        juce::Path tri; tri.addTriangle ((float) px - 6, (float) loopH + 1, (float) px + 7, (float) loopH + 1, (float) px + 0.5f, (float) loopH + 10);
        g.setColour (neo::teal); g.fillPath (tri);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        inLoop = e.y <= loopH + 1;
        if (! inLoop) { mouseDrag (e); return; }
        const auto lp = session.loop();
        const int x1 = view.x (lp.first), x2 = view.x (lp.second);
        const bool has = lp.second - lp.first > 0.01;
        downLoop = lp;
        grab = ! has ? newRange : std::abs (e.x - x1) <= 5 ? startEdge : std::abs (e.x - x2) <= 5 ? endEdge
             : (e.x > x1 && e.x < x2) ? whole : newRange;
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! inLoop)
        {
            session.transport().setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, view.t (e.x))));
            if (auto* p = getParentComponent()) p->repaint();
            return;
        }
        if (e.getDistanceFromDragStart() < 3) return;
        const double t = snapBeat (view.t (e.x)), t0 = snapBeat (view.t (e.getMouseDownX()));
        switch (grab)
        {
            case newRange:  session.setLoop (juce::jmin (t0, t), juce::jmax (t0, t)); session.setLooping (true); break;
            case startEdge: session.setLoop (t, downLoop.second); break;
            case endEdge:   session.setLoop (downLoop.first, t); break;
            case whole:
            {
                const double d = snapBeat (downLoop.first + view.t (e.x) - view.t (e.getMouseDownX())) - downLoop.first;
                const double len = downLoop.second - downLoop.first;
                const double from = juce::jmax (0.0, downLoop.first + d);
                session.setLoop (from, from + len);
                break;
            }
        }
        if (auto* p = getParentComponent()) p->repaint();
        repaint();
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (inLoop && e.getDistanceFromDragStart() < 3 && grab == whole) session.setLooping (! session.looping());   // click the loop: on or off
        if (auto* p = getParentComponent()) p->repaint();
        repaint();
    }
    std::function<void()> onLoopChanged;
private:
    Session& session;
    View& view;
    enum Grab { newRange, startEdge, endEdge, whole } grab = newRange;
    bool inLoop = false;
    std::pair<double, double> downLoop;
    double snapBeat (double t) const
    {
        t = juce::jmax (0.0, t);
        if (! view.snap) return t;
        auto& ts = session.edit().tempoSequence;
        const auto b = ts.toBeats (te::TimePosition::fromSeconds (t));
        return ts.toTime (te::BeatPosition::fromBeats (std::round (b.inBeats()))).inSeconds();
    }
};

//==============================================================================
/** Headers on the left and lanes on the right, scrolling up and down together. */
class TracksArea : public juce::Component
{
public:
    static constexpr int headerW = 280;
    TracksArea (Session& s, View& v) : session (s), lanes (s, v) { addAndMakeVisible (lanes); }

    void rebuild()
    {
        headers.clear();
        for (auto* t : session.tracks())
        {
            auto* h = headers.add (new TrackHeader (*t));
            h->onDelete = [this] (te::AudioTrack& tr)
            {
                juce::MessageManager::callAsync ([this, safe = juce::Component::SafePointer<TracksArea> (this), p = te::Track::Ptr (&tr)]
                {
                    if (safe == nullptr) return;
                    session.edit().deleteTrack (p.get());
                    if (onTracksChanged) onTracksChanged();
                });
            };
            h->onMuteSolo = [this] { lanes.repaintClips(); };
            h->onSelect = [this] (te::AudioTrack& tr) { if (onSelectTrack) onSelectTrack (tr); };
            h->onRoleChanged = [this] (te::AudioTrack& tr) { lanes.repaintClips(); if (onSelectTrack) onSelectTrack (tr); };
            addAndMakeVisible (h);
        }
        lanes.rebuild();
        resized();
    }
    void clear() { headers.clear(); lanes.clear(); }
    void refresh() { for (auto* h : headers) { h->refresh(); h->repaint(); } lanes.resized(); lanes.repaintClips(); }
    int contentHeight() const { return headers.size() * Lanes::rowH; }
    Lanes& getLanes() { return lanes; }
    std::function<void()> onTracksChanged;
    std::function<void(te::AudioTrack&)> onSelectTrack;
    void markSelected (te::AudioTrack* t)
    {
        for (auto* h : headers) { const bool s = &h->getTrack() == t; if (s != h->selected) { h->selected = s; h->repaint(); } }
    }

    void resized() override
    {
        for (int i = 0; i < headers.size(); ++i)
            headers[i]->setBounds (0, i * Lanes::rowH, headerW, Lanes::rowH);
        lanes.setBounds (headerW, 0, juce::jmax (0, getWidth() - headerW), juce::jmax (getHeight(), contentHeight()));
    }

private:
    Session& session;
    Lanes lanes;
    juce::OwnedArray<TrackHeader> headers;
};

//==============================================================================
/** The reference lane: the session's reference songs, under the tracks. Never in the mix. */
class ReferenceLane : public juce::Component, private juce::Timer
{
public:
    static constexpr int height = 64;
    ReferenceLane (Session& s, View& v, ReferencePlayer& p) : session (s), view (v), player (p)
    {
        addAndMakeVisible (choose); addAndMakeVisible (add); addAndMakeVisible (remove);
        choose.setTextWhenNothingSelected ("No reference yet");
        choose.onChange = [this]
        {
            auto refs = session.references();
            const int i = choose.getSelectedItemIndex();
            if (juce::isPositiveAndBelow (i, refs.size())) { session.setActiveReference (refs[i]); updateThumb(); if (onChanged) onChanged(); }
        };
        add.setTooltip ("Add reference songs (they're never part of the mix)");
        remove.setTooltip ("Remove this reference from the session");
        add.onClick = [this] { if (onAdd) onAdd(); };
        remove.onClick = [this]
        {
            auto f = session.activeReference();
            if (f == juce::File()) return;
            session.removeReference (f);
            refresh();
            if (onChanged) onChanged();
        };
        startTimerHz (4);
    }
    std::function<void()> onAdd, onChanged;
    bool listening = false;

    void refresh()
    {
        auto refs = session.references();
        if (refs == shownRefs && session.activeReference() == shownActive) { updateThumb(); repaint(); return; }
        shownRefs = refs; shownActive = session.activeReference();
        choose.clear (juce::dontSendNotification);
        const auto active = session.activeReference();
        for (int i = 0; i < refs.size(); ++i) choose.addItem (refs[i].getFileNameWithoutExtension(), i + 1);
        choose.setSelectedItemIndex (refs.indexOf (active), juce::dontSendNotification);
        remove.setEnabled (! refs.isEmpty());
        updateThumb();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds();
        g.setColour (neo::well.withAlpha (0.9f)); g.fillRect (r);
        g.setColour (neo::edge); g.drawHorizontalLine (0, 0, (float) getWidth());
        auto left = r.removeFromLeft (TracksArea::headerW);
        g.setFont (neo::caps (9.5f)); g.setColour (listening ? neo::magenta : neo::textFaint);
        g.drawText (listening ? "HEARING THE REFERENCE" : "REFERENCE", left.reduced (16, 4).removeFromTop (14), juce::Justification::centredLeft);
        if (listening && std::abs (player.getMatchDb (ReferencePlayer::reference)) > 0.05)
            g.drawText ("MATCHED " + juce::String (player.getMatchDb (ReferencePlayer::reference), 1) + " DB", left.reduced (16, 4).removeFromTop (14), juce::Justification::centredRight);
        // its waveform along the timeline, from 0:00 like the stems
        auto lane = r.reduced (0, 6);
        g.saveState();
        g.reduceClipRegion (lane);
        if (thumb != nullptr && thumb->getTotalLength() > 0)
        {
            const double len = thumb->getTotalLength();
            auto area = juce::Rectangle<int> (lane.getX() + view.x (0.0), lane.getY(), (int) std::round (len * view.pps), lane.getHeight());
            g.setColour ((listening ? neo::magenta : neo::textFaint).withAlpha (listening ? 0.22f : 0.10f));
            g.fillRoundedRectangle (area.toFloat(), 4.0f);
            juce::Path outline; outline.addRoundedRectangle (area.toFloat().reduced (0.5f), 4.0f);
            juce::Path dashed; const float dash[] { 6.0f, 4.0f };
            juce::PathStrokeType (1.0f).createDashedStroke (dashed, outline, dash, 2);
            g.setColour (neo::red.withAlpha (listening ? 0.9f : 0.55f)); g.fillPath (dashed);
            g.setColour ((listening ? neo::magenta : neo::textDim).withAlpha (0.8f));
            thumb->drawChannel (g, area.reduced (0, 3), { 0s, te::TimePosition::fromSeconds (len) }, 0, 1.0f);
        }
        else
        {
            g.setColour (neo::textFaint); g.setFont (neo::font (12.0f));
            g.drawText ("Add a song you'd like your mix to sound like. Hold REF (or R) to hear it in place of your mix, matched in loudness.",
                        lane.reduced (12, 0), juce::Justification::centredLeft, true);
        }
        g.restoreState();
    }
    void resized() override
    {
        auto left = getLocalBounds().removeFromLeft (TracksArea::headerW).reduced (12, 6);
        left.removeFromTop (16);
        auto row = left.removeFromTop (26);
        remove.setBounds (row.removeFromRight (26)); row.removeFromRight (4);
        add.setBounds (row.removeFromRight (26)); row.removeFromRight (4);
        choose.setBounds (row);
    }

private:
    void updateThumb()
    {
        auto f = session.activeReference();
        if (f == thumbFile) return;
        thumbFile = f;
        thumb.reset();
        if (f.existsAsFile())
            thumb = std::make_unique<te::SmartThumbnail> (session.edit().engine, te::AudioFile (session.edit().engine, f), *this, &session.edit());
    }
    void timerCallback() override { if (thumb != nullptr && ! thumb->isFullyLoaded()) repaint(); }

    Session& session;
    View& view;
    ReferencePlayer& player;
    juce::ComboBox choose;
    juce::TextButton add { "+" }, remove { "X" };
    std::unique_ptr<te::SmartThumbnail> thumb;
    juce::File thumbFile, shownActive;
    juce::Array<juce::File> shownRefs;
};

//==============================================================================
/** A button that's on only while it's held down. */
class HoldButton : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    std::function<void (bool)> onHold;
    void buttonStateChanged() override
    {
        juce::TextButton::buttonStateChanged();
        const bool down = isDown();
        if (down != wasDown) { wasDown = down; if (onHold) onHold (down); }
    }
private:
    bool wasDown = false;
};

class DawView : public juce::Component,
                public juce::FileDragAndDropTarget,
                private juce::Timer,
                private juce::ScrollBar::Listener,
                private te::ValueTreeAllEventListener
{
public:
    DawView (te::Engine& e, Session& s) : engine (e), session (s), ruler (s, view), area (s, view)
    {
        setLookAndFeel (&laf);
        view.changed = [this] { repaintAll(); };
        session.onEditChanged = [this] { attach(); };
        session.onEditAboutToChange = [this] { autoMix.cancel(); detach(); };
        addAndMakeVisible (stageBar);
        control.onStage = [this] (const juce::String& c, const juce::var& a) { return autoMix.command (c, a); };
        autoMix.onProgress = [this] { needsRefresh = true; stageBar.refresh(); };

        for (auto* b : std::initializer_list<juce::Button*> { &audioBtn, &toStartBtn, &stopBtn, &playBtn, &loopBtn, &snapBtn, &addBtn })
            addAndMakeVisible (*b);
        logo = juce::ImageCache::getFromMemory (CrucibleAssets::cruciblelogo_png, CrucibleAssets::cruciblelogo_pngSize);
        stopBtn.onClick = [this] { startedByHold = false; session.transport().stop (false, false); repaintAll(); };
        loopBtn.onClick = [this] { toggleLoop(); };
        stopBtn.setTooltip ("Stop");
        loopBtn.setTooltip ("Loop (L). Drag along the top of the ruler to set where.");
        addChildComponent (updateLamp);
        updateLamp.onShown = [this] { repaint (logoArea); };
        stageBar.onVersions = [this] { showVersions(); };
        stageBar.onExport = [this] { exportMix(); };
        meters.statusText = [this] { return footerStatus(); };
        meters.onStatusClick = [this] { saveSession (false); };
        audioBtn.onClick = [this] { showAudioSettings(); };
        addBtn.onClick = [this] { browseStems(); };
        toStartBtn.onClick = [this] { session.transport().setPosition (0s); repaintAll(); };
        playBtn.onClick = [this] { togglePlay(); };
        snapBtn.setClickingTogglesState (true);
        snapBtn.setToggleState (true, juce::dontSendNotification);
        snapBtn.setColour (juce::TextButton::buttonOnColourId, neo::amber.withAlpha (0.55f));
        snapBtn.onClick = [this] { view.snap = snapBtn.getToggleState(); };
        snapBtn.setTooltip ("Clips snap to 0:00, the playhead and other clips' starts and ends. Hold Shift while dragging for free movement.");
        toStartBtn.setTooltip ("Back to 0:00 (Home)");
        playBtn.setTooltip ("Play / pause (Space)");
        addBtn.setTooltip ("Add stems from a file browser (or drop them anywhere)");

        zoom.setSliderStyle (juce::Slider::LinearHorizontal);
        zoom.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        zoom.setRange (std::log (2.0), std::log (2000.0));
        zoom.setValue (std::log (view.pps), juce::dontSendNotification);
        zoom.getProperties().set ("accent0", (juce::int64) neo::cyan.getARGB());
        zoom.onValueChange = [this] { setZoom (std::exp (zoom.getValue()), lanesWidth() / 2); };
        zoom.setTooltip ("Zoom (Ctrl/Cmd + mouse wheel)");
        addAndMakeVisible (zoom);

        addAndMakeVisible (ruler);
        viewport.setViewedComponent (&area, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
        hbar.setAutoHide (false);
        hbar.addListener (this);
        addAndMakeVisible (hbar);
        area.onTracksChanged = [this] { rebuild(); };
        area.onSelectTrack = [this] (te::AudioTrack& t) { selectTrack (&t); };
        addAndMakeVisible (side);
        addAndMakeVisible (refLane);
        side.getChanges().onDecide = [this] (const juce::String& cmd, const juce::String& id)
        {
            try { control.run (cmd, obj ({ { "change", id } })); } catch (const std::exception&) {}
            needsRefresh = true;
            side.refreshChanges();
        };
        session.onChangesChanged = [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<DawView> (this)] { if (safe) safe->side.refreshChanges(); }); };
        refLane.onAdd = [this] { browseReferences(); };
        refLane.onChanged = [this] { refPlayer.setReference (session.activeReference()); };
        for (auto* b : { (juce::Component*) &beforeBtn, (juce::Component*) &refBtn }) addAndMakeVisible (*b);
        beforeBtn.setColour (juce::TextButton::buttonOnColourId, neo::amber.withAlpha (0.55f));
        beforeBtn.setColour (juce::TextButton::buttonDown, neo::amber.withAlpha (0.55f));
        refBtn.setColour (juce::TextButton::buttonOnColourId, neo::magenta.withAlpha (0.55f));
        refBtn.setColour (juce::TextButton::buttonDown, neo::magenta.withAlpha (0.55f));
        beforeBtn.setTooltip ("Hold to hear BEFORE: the stems as they came in (no effects, every level at 0 dB, centred), "
                              "matched to the mix's loudness. Let go to hear the mix again. Hold B does the same.");
        refBtn.setTooltip ("Hold to hear the reference song from the same spot, matched in loudness. Let go to hear the mix again. Hold R does the same.");
        beforeBtn.onHold = [this] (bool down) { if (down) holdStart (ReferencePlayer::before, 0); else holdEnd (0); };
        refBtn.onHold = [this] (bool down) { if (down) holdStart (ReferencePlayer::reference, 0); else holdEnd (0); };
        addAndMakeVisible (masterBtn);
        addAndMakeVisible (meters);
        for (auto* c : std::initializer_list<juce::Component*> { &snapBtn, &zoom, &audioBtn }) c->toFront (false);   // they sit in the footer
        masterBtn.setClickingTogglesState (false);
        masterBtn.setColour (juce::TextButton::buttonOnColourId, neo::amber.withAlpha (0.55f));
        masterBtn.setTooltip ("The master: its chain (glue compression and other mix-bus work) and its level. "
                              "Claude ends a mix with its peaks at -6 dBFS, leaving headroom for mastering.");
        masterBtn.onClick = [this] { selectMaster(); };

        setWantsKeyboardFocus (true);
        attach();
        startTimerHz (30);
    }
    ~DawView() override
    {
        session.onEditChanged = nullptr;
        session.onEditAboutToChange = nullptr;
        session.onChangesChanged = nullptr;
        if (watched.isValid()) watched.removeListener (this);
        if (tkJob != nullptr) tkJob->stopThread (5000);
        setLookAndFeel (nullptr);
    }

    //==============================================================================
    static constexpr int headerH = 74, stemsBarH = 30;

    void paint (juce::Graphics& g) override
    {
        neo::fillBackground (g, getLocalBounds().toFloat());
        auto top = getLocalBounds().removeFromTop (headerH).toFloat();
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c1c1f), 0, 0, juce::Colour (0xff0e0e10), 0, top.getBottom(), false));
        g.fillRect (top);
        g.setColour (juce::Colours::black); g.drawHorizontalLine (headerH - 1, 0, (float) getWidth());
        g.setColour (juce::Colours::white.withAlpha (0.04f)); g.drawHorizontalLine (0, 0, (float) getWidth());

        // the logo, and who made it (click: the Projects screen)
        if (logo.isValid())
        {
            auto lr = logoArea.toFloat();
            const float h = juce::jmin (34.0f, lr.getHeight() - 14.0f), w = h * (float) logo.getWidth() / (float) logo.getHeight();
            g.setOpacity (1.0f);
            g.drawImage (logo, juce::Rectangle<float> (lr.getX(), lr.getY(), juce::jmin (w, lr.getWidth()), h), juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yTop);
            g.setFont (neo::caps (7.5f)); g.setColour (updateLamp.isVisible() ? juce::Colours::transparentBlack : neo::textFaint);
            g.drawText ("BY CASTLE DANGER MUSIC COMPANY", logoArea.withTrimmedTop ((int) h + 3).withTrimmedLeft (2), juce::Justification::topLeft, true);
        }

        // the clock: time, then bar, beat and tempo
        {
            const double pos = session.transport().getPosition().inSeconds();
            neo::drawWell (g, clockArea.toFloat(), 7.0f);
            auto c = clockArea.reduced (10, 5);
            g.setColour (session.transport().isPlaying() ? neo::teal : neo::text);
            g.setFont (ui::mono (22.0f));
            g.drawText (timeString (pos), c.removeFromTop (c.getHeight() - 14), juce::Justification::centred);
            const auto w = refPlayer.hearing();
            const bool waiting = heldWhich == ReferencePlayer::before && w != ReferencePlayer::before;
            g.setFont (neo::caps (8.0f));
            if (w != ReferencePlayer::live || waiting)
            {   // what you're hearing
                g.setColour (w == ReferencePlayer::reference ? neo::magenta : neo::amber);
                g.drawText (waiting ? "BEFORE IS STILL BEING MADE" : w == ReferencePlayer::before ? "HEARING BEFORE" : "HEARING THE REFERENCE", c, juce::Justification::centred);
            }
            else
            {
                const auto bb = session.barBeat (pos);
                g.setColour (neo::textDim);
                g.drawText ("BAR " + juce::String (bb.first) + "  |  BEAT " + juce::String (bb.second) + "  |  " + juce::String (session.tempo(), 2) + " BPM",
                            c, juce::Justification::centred);
            }
        }
        // time signature, tempo, key (click to change)
        const bool reading = tkJob != nullptr && tkJob->isThreadRunning();
        ui::drawLcd (g, sigArea, "TIME SIG", session.timeSig(), neo::text, 15.0f, hoverArea == sigArea);
        ui::drawLcd (g, tempoArea, "TEMPO", reading && session.tempoKeySource().isEmpty() ? juce::String ("...") : juce::String (session.tempo(), 2),
                     neo::text, 15.0f, hoverArea == tempoArea);
        ui::drawLcd (g, keyArea, "KEY", session.key().isNotEmpty() ? session.key() : reading ? juce::String ("...") : juce::String ("-"),
                     neo::text, 15.0f, hoverArea == keyArea);
        // what you hear, left and right
        if (! meterArea.isEmpty())
            ui::drawStereoMeter (g, meterArea, refPlayer.output().levelL.load(), refPlayer.output().levelR.load());

        // Claude: lit while Overlord is connected; what it just did shows under it
        {
            auto ai = aiArea;
            neo::drawWell (g, ai.toFloat(), 7.0f);
            auto in = ai.reduced (12, 6);
            neo::drawLamp (g, { (float) in.getX() + 5.0f, (float) in.getCentreY() }, 4.5f, aiShown ? neo::teal : neo::textFaint, aiShown);
            in.removeFromLeft (18);
            g.setFont (neo::caps (11.0f)); g.setColour (aiShown ? neo::text : neo::textDim);
            g.drawText ("CLAUDE", in.removeFromTop (in.getHeight() / 2), juce::Justification::bottomLeft);
            const bool busy = activityUntil > 0;
            g.setFont (neo::caps (8.0f));
            g.setColour (busy && ! activityOk ? neo::bad : aiShown ? neo::teal : neo::textFaint);
            g.drawText (busy ? activity.toUpperCase() : (aiShown ? "CONNECTED" : "NOT CONNECTED"), in.withTrimmedTop (2), juce::Justification::topLeft, true);
        }

        // the stems bar over the track headers
        {
            auto bar = juce::Rectangle<int> (0, headerH + StageBar::height, TracksArea::headerW, stemsBarH);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff161618), 0, (float) bar.getY(), juce::Colour (0xff0e0e10), 0, (float) bar.getBottom(), false));
            g.fillRect (bar);
            g.setColour (neo::edge); g.drawHorizontalLine (bar.getBottom() - 1, 0, (float) bar.getRight());
            g.drawVerticalLine (bar.getRight() - 1, (float) bar.getY(), (float) bar.getBottom());
            g.setFont (neo::caps (10.0f)); g.setColour (neo::textDim);
            const int n = session.tracks().size();
            g.drawText ("STEMS" + (n > 0 ? "  " + juce::String (n) : juce::String()), bar.reduced (14, 0), juce::Justification::centredLeft);
        }

        if (session.tracks().isEmpty()) drawDropHint (g);
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        if (! dropping) return;
        auto r = getLocalBounds().withTrimmedTop (headerH + StageBar::height).toFloat().reduced (10);
        g.setColour (neo::teal.withAlpha (0.08f)); g.fillRoundedRectangle (r, 12.0f);
        juce::Path p; p.addRoundedRectangle (r, 12.0f);
        juce::Path d; const float dash[] { 10.0f, 7.0f };
        juce::PathStrokeType (2.0f).createDashedStroke (d, p, dash, 2);
        g.setColour (neo::teal); g.fillPath (d);
        g.setFont (neo::caps (16.0f));
        g.drawText (dropLane != nullptr ? "DROP ON " + dropLane->getName().toUpperCase() : "DROP TO ADD AS NEW TRACKS",
                    r.toNearestInt().removeFromBottom (60), juce::Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (headerH).reduced (14, 9);
        stageBar.setBounds (r.removeFromTop (StageBar::height));
        const int cy = top.getCentreY();
        auto centred = [cy] (juce::Rectangle<int> a, int h) { return a.withHeight (h).withY (cy - h / 2); };

        logoArea = top.removeFromLeft (juce::jmin (200, juce::jmax (120, top.getWidth() - 1140)));
        updateLamp.setBounds (logoArea.getX(), logoArea.getY() + 35, juce::jmin (logoArea.getWidth(), 150), 16);   // over the byline
        top.removeFromLeft (12);
        aiArea = centred (top.removeFromRight (148), 50);
        top.removeFromRight (10);
        const bool roomForMeter = top.getWidth() >= 178 + 14 + 210 + 6 + 62 + 6 + 84 + 6 + 62 + 14 + 156 + 10 + 150;
        meterArea = roomForMeter ? centred (top.removeFromRight (150), 50) : juce::Rectangle<int>();
        if (roomForMeter) top.removeFromRight (10);
        auto hold = centred (top.removeFromRight (156), 32);
        refBtn.setBounds (hold.removeFromRight (64));
        hold.removeFromRight (6);
        beforeBtn.setBounds (hold);
        top.removeFromRight (14);

        toStartBtn.setBounds (centred (top.removeFromLeft (38), 36)); top.removeFromLeft (6);
        stopBtn.setBounds (centred (top.removeFromLeft (38), 36)); top.removeFromLeft (4);
        playBtn.setBounds (centred (top.removeFromLeft (60), 60)); top.removeFromLeft (4);
        loopBtn.setBounds (centred (top.removeFromLeft (38), 36));
        top.removeFromLeft (14);
        clockArea = centred (top.removeFromLeft (juce::jmin (230, juce::jmax (170, top.getWidth() - 230))), 50);
        top.removeFromLeft (6);
        sigArea = centred (top.removeFromLeft (62), 50); top.removeFromLeft (6);
        tempoArea = centred (top.removeFromLeft (84), 50); top.removeFromLeft (6);
        keyArea = centred (top.removeFromLeft (62), 50);

        side.setBounds (r.removeFromRight (SidePanel::width));
        meters.setBounds (r.removeFromBottom (MeterBar::height));
        {   // the footer's right end: snap, zoom, audio
            auto f = meters.getBounds().reduced (12, 11);
            audioBtn.setBounds (f.removeFromRight (66)); f.removeFromRight (8);
            zoom.setBounds (f.removeFromRight (96)); f.removeFromRight (8);
            snapBtn.setBounds (f.removeFromRight (58));
            meters.reserveRight = 66 + 8 + 96 + 8 + 58 + 24;
        }
        hbar.setBounds (r.removeFromBottom (14).withTrimmedLeft (TracksArea::headerW));
        refLane.setBounds (r.removeFromBottom (ReferenceLane::height));
        auto stems = r.removeFromTop (stemsBarH);
        ruler.setBounds (stems.withTrimmedLeft (TracksArea::headerW));
        {   // the stems bar: the master's chain, and add stems
            auto sb = stems.withWidth (TracksArea::headerW).reduced (8, 4);
            addBtn.setBounds (sb.removeFromRight (92)); sb.removeFromRight (6);
            masterBtn.setBounds (sb.removeFromRight (88));
        }
        viewport.setBounds (r);
        layoutArea();
    }

    //==============================================================================
    bool isInterestedInFileDrag (const juce::StringArray& files) override { return ! audioFilesIn (files).isEmpty(); }
    void fileDragEnter (const juce::StringArray&, int x, int y) override { dropping = true; fileDragMove ({}, x, y); }
    void fileDragMove (const juce::StringArray&, int x, int y) override
    {
        auto* t = laneTrackAt ({ x, y });
        if (t != dropLane || ! dropping) { dropLane = t; dropping = true; repaint(); }
    }
    void fileDragExit (const juce::StringArray&) override { dropping = false; dropLane = nullptr; repaint(); }
    void filesDropped (const juce::StringArray& paths, int x, int y) override
    {
        dropping = false;
        auto files = audioFilesIn (paths);
        auto* t = laneTrackAt ({ x, y });
        dropLane = nullptr;
        if (t != nullptr && files.size() == 1)   // one file onto a track: there, where it was dropped
        {
            const auto lx = area.getLanes().getLocalPoint (this, juce::Point<int> (x, y)).x;
            session.addClip (*t, files[0], te::TimePosition::fromSeconds (juce::jmax (0.0, view.t (lx))));
        }
        else
            session.addStems (files);   // stems: each on its own new track, at 0:00
        rebuild();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::spaceKey) { togglePlay(); return true; }
        if (k.getModifiers().isCommandDown() == false)
        {
            const auto c = juce::CharacterFunctions::toUpperCase (k.getTextCharacter());
            if (c == 'B' || c == 'R')
            {   // held keys repeat: only the first press counts
                if (heldKey == 0) holdStart (c == 'B' ? ReferencePlayer::before : ReferencePlayer::reference, k.getKeyCode());
                return true;
            }
        }
        if (k == juce::KeyPress::homeKey || k == juce::KeyPress::returnKey) { session.transport().setPosition (0s); repaintAll(); return true; }
        if (k == juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 0)) { saveSession (false); return true; }
        if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { session.undo(); needsRefresh = true; return true; }
        if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)
            || k == juce::KeyPress ('y', juce::ModifierKeys::commandModifier, 0)) { session.redo(); needsRefresh = true; return true; }
        if (k == juce::KeyPress ('o', juce::ModifierKeys::commandModifier, 0)) { openSession(); return true; }
        if (k == juce::KeyPress ('n', juce::ModifierKeys::commandModifier, 0)) { newSession(); return true; }
        if (k == juce::KeyPress ('e', juce::ModifierKeys::commandModifier, 0)) { exportMix(); return true; }
        if (! k.getModifiers().isAnyModifierKeyDown() && juce::CharacterFunctions::toUpperCase (k.getTextCharacter()) == 'L') { toggleLoop(); return true; }
        return false;
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            const int lx = area.getLanes().getLocalPoint (this, e.getPosition()).x;
            setZoom (view.pps * std::pow (1.25, w.deltaY * 4.0), lx);
        }
        else if (w.deltaX != 0.0f || e.mods.isShiftDown())
        {
            const float d = w.deltaX != 0.0f ? w.deltaX : w.deltaY;
            setStart (view.start - d * 120.0 / view.pps);
        }
        else
            Component::mouseWheelMove (e, w);
    }

    /** Overlord's link: whether Claude is connected, for the AI lamp. */
    std::function<bool()> aiNearby;
    AutoMix& getAutoMix() { return autoMix; }
    std::function<void()> onShowProjects;   // the logo and title go back to the Projects screen
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto p = e.getPosition();
        if (logoArea.contains (p) && onShowProjects) onShowProjects();
        else if (sigArea.contains (p)) chooseTimeSig();
        else if (tempoArea.contains (p)) chooseTempo();
        else if (keyArea.contains (p)) chooseKey();
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto p = e.getPosition();
        juce::Rectangle<int> h;
        for (auto a : { sigArea, tempoArea, keyArea }) if (a.contains (p)) h = a;
        if (h != hoverArea) { repaint (hoverArea); hoverArea = h; repaint (hoverArea); }
        setMouseCursor (logoArea.contains (p) || ! h.isEmpty() ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseExit (const juce::MouseEvent&) override { if (! hoverArea.isEmpty()) { repaint (hoverArea); hoverArea = {}; } }
    /** Claude just did something: shown in the top bar for a few seconds. */
    void showActivity (const juce::String& what, bool ok)
    {
        activity = what; activityOk = ok;
        activityUntil = juce::Time::getMillisecondCounter() + 4000;
        needsRefresh = true;
        repaint();
    }

    // for the tests and the snapshot
    SidePanel& getSide() { return side; }
    UpdateLamp& getUpdateLamp() { return updateLamp; }
    Session& getSession() { return session; }
    View& getView() { return view; }
    void selectTrack (te::AudioTrack* t)
    {
        view.selectedTrack = t;
        area.markSelected (t);
        chainPanel.showTrack (t);
        masterBtn.setToggleState (false, juce::dontSendNotification);
    }
    void selectMaster()
    {
        view.selectedTrack = nullptr;
        area.markSelected (nullptr);
        side.show (false);
        chainPanel.showMaster (session);
        masterBtn.setToggleState (true, juce::dontSendNotification);
    }
    void rebuild()
    {
        area.rebuild();
        auto all = session.tracks();
        if (chainPanel.showingMaster()) chainPanel.showMaster (session);
        else
        {
            if (! all.contains (view.selectedTrack)) view.selectedTrack = all.isEmpty() ? nullptr : all[0];
            selectTrack (view.selectedTrack);
        }
        side.setVisible (! all.isEmpty());
        refLane.refresh();
        side.refreshChanges();
        viewport.setVisible (! session.tracks().isEmpty());   // empty: the drop hint shows instead
        layoutArea();
        repaintAll();
    }

    bool keyStateChanged (bool isKeyDown) override
    {
        if (! isKeyDown && heldKey != 0 && ! juce::KeyPress::isKeyCurrentlyDown (heldKey)) { holdEnd (heldKey); return true; }
        return false;
    }
    void focusLost (FocusChangeType) override { if (heldKey != 0) holdEnd (heldKey); }

private:
    void detach()
    {
        if (tkJob != nullptr) { tkJob->stopThread (5000); tkJob.reset(); }
        tkSignature = {};
        if (watched.isValid()) watched.removeListener (this);
        watched = {};
        view.selected = nullptr;
        view.selectedTrack = nullptr;
        holdEnd (-1);
        chainPanel.showTrack (nullptr);
        area.clear();
    }
    void attach()
    {
        if (watched.isValid()) watched.removeListener (this);
        watched = session.edit().state;
        watched.addListener (this);
        view.selected = nullptr;
        beforeDirty = true;
        refPlayer.setReference (session.activeReference());
        refLane.refresh();
        side.refreshChanges();
        rebuild();
    }
    // a clip or track added, moved or removed anywhere (also by undo): the lanes follow
    void valueTreeChanged() override {}
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override { triggerRebuild(); beforeDirty = true; }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override { triggerRebuild(); beforeDirty = true; }
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override { needsRefresh = true; beforeDirty = true; }
    void triggerRebuild() { needsRebuild = true; }

    void timerCallback() override
    {
        if (needsRebuild) { needsRebuild = false; needsRefresh = false; rebuild(); }
        if (needsRefresh) { needsRefresh = false; area.refresh(); chainPanel.refresh(); refLane.refresh(); setStart (view.start); }
        if (activityUntil > 0 && juce::Time::getMillisecondCounter() > activityUntil) { activityUntil = 0; repaint(); }
        const bool ai = aiNearby && aiNearby();
        if (ai != aiShown) { aiShown = ai; repaint(); }
        if (beforeDirty) { beforeDirty = false; refPlayer.sessionChanged (session); }   // remade only if the clips changed
        refPlayer.follow (session.transport().isPlaying(), session.transport().getPosition().inSeconds());
        if (heldWhich == ReferencePlayer::before && refPlayer.hearing() == ReferencePlayer::live && refPlayer.beforeReady())
            refPlayer.hold (ReferencePlayer::before);   // it was still being made when you pressed
        const bool playing = session.transport().isPlaying();
        if (playBtn.lit != playing) { playBtn.lit = playing; playBtn.repaint(); }
        if (loopBtn.lit != session.looping()) { loopBtn.lit = session.looping(); loopBtn.repaint(); area.getLanes().repaint(); ruler.repaint(); }
        if (! meterArea.isEmpty()) repaint (meterArea);
        tempoKeyTick();
        if (session.transport().isPlaying())
        {   // keep the playhead in view
            const double pos = session.transport().getPosition().inSeconds();
            const double vis = lanesWidth() / view.pps;
            if (pos > view.start + vis * 0.92 || pos < view.start) setStart (pos - vis * 0.1);
        }
        repaint (clockArea);
        ruler.repaint();
        area.getLanes().repaint();
    }
    void scrollBarMoved (juce::ScrollBar*, double newStart) override { setStart (newStart); }

    int lanesWidth() const { return juce::jmax (1, viewport.getWidth() - TracksArea::headerW - viewport.getScrollBarThickness()); }
    void setZoom (double pps, int anchorX)
    {
        const double anchorT = view.t (anchorX);
        view.pps = juce::jlimit (2.0, 2000.0, pps);
        zoom.setValue (std::log (view.pps), juce::dontSendNotification);
        setStart (anchorT - anchorX / view.pps);
    }
    void setStart (double s)
    {
        const double total = juce::jmax (session.length().inSeconds() + 30.0, lanesWidth() / view.pps);
        view.start = juce::jlimit (0.0, juce::jmax (0.0, total - lanesWidth() / view.pps), s);
        hbar.setRangeLimits (0.0, total, juce::dontSendNotification);
        hbar.setCurrentRange (view.start, lanesWidth() / view.pps, juce::dontSendNotification);
        area.getLanes().resized();
        repaintAll();
    }
    void layoutArea()
    {
        area.setBounds (0, 0, viewport.getMaximumVisibleWidth(), juce::jmax (viewport.getMaximumVisibleHeight(), area.contentHeight()));
        setStart (view.start);
    }
    void repaintAll() { repaint(); area.getLanes().repaint(); ruler.repaint(); }

    te::AudioTrack* laneTrackAt (juce::Point<int> p)
    {
        auto& lanes = area.getLanes();
        auto lp = lanes.getLocalPoint (this, p);
        if (! lanes.getLocalBounds().contains (lp) || ! viewport.getBounds().contains (p)) return nullptr;
        return lanes.trackAtScreenY (localPointToGlobal (p).y);
    }

    void drawDropHint (juce::Graphics& g)
    {
        auto r = viewport.getBounds().toFloat().reduced (40, 30);
        juce::Path p; p.addRoundedRectangle (r, 14.0f);
        juce::Path d; const float dash[] { 9.0f, 7.0f };
        juce::PathStrokeType (1.5f).createDashedStroke (d, p, dash, 2);
        g.setColour (neo::edgeHi); g.fillPath (d);
        auto c = r.withSizeKeepingCentre (560, 120);
        g.setColour (neo::text); g.setFont (neo::caps (20.0f));
        g.drawText ("DROP YOUR STEMS HERE", c.removeFromTop (40).toNearestInt(), juce::Justification::centred);
        g.setColour (neo::textDim); g.setFont (neo::font (13.5f));
        g.drawText ("WAV, AIFF, FLAC or MP3, or a whole folder. Each stem gets its own track at 0:00.",
                    c.removeFromTop (26).toNearestInt(), juce::Justification::centred);
        g.drawText ("Drag a clip to line it up. It snaps to the other clips; hold Shift to move it freely.",
                    c.removeFromTop (22).toNearestInt(), juce::Justification::centred);
    }

    //==============================================================================
    // The loop, and the song's tempo, time signature and key
    void toggleLoop()
    {
        const auto lp = session.loop();
        if (! session.looping() && lp.second - lp.first < 0.05)
        {   // no loop yet: four bars from the playhead (on a beat)
            auto& ts = session.edit().tempoSequence;
            const auto b = std::floor (ts.toBeats (session.transport().getPosition()).inBeats());
            const double from = ts.toTime (te::BeatPosition::fromBeats (b)).inSeconds();
            const double to = ts.toTime (te::BeatPosition::fromBeats (b + 4.0 * juce::jmax (1, ts.getTimeSig (0)->numerator.get()))).inSeconds();
            session.setLoop (from, to);
        }
        session.setLooping (! session.looping());
        loopBtn.lit = session.looping(); loopBtn.repaint();
        repaintAll();
    }
    void chooseTimeSig()
    {
        juce::PopupMenu m;
        const juce::StringArray sigs { "4/4", "3/4", "2/4", "5/4", "6/8", "7/8", "9/8", "12/8" };
        m.addSectionHeader ("Time signature");
        for (int i = 0; i < sigs.size(); ++i) m.addItem (i + 1, sigs[i], true, session.timeSig() == sigs[i]);
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (sigArea)), [safe, sigs] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            safe->session.setTimeSig (sigs[r - 1]);
            safe->session.setTempoKeySource ("user");
            safe->repaintAll();
        });
    }
    void chooseTempo()
    {
        auto* w = new juce::AlertWindow ("Tempo", "Beats a minute (Crucible reads it from the stems; you can set it here).", juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("bpm", juce::String (session.tempo(), 2));
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Read from the stems", 2);
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<DawView> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int r)
        {
            if (safe == nullptr) return;
            if (r == 1)
            {
                const double bpm = w->getTextEditorContents ("bpm").getDoubleValue();
                if (bpm >= 20.0 && bpm <= 300.0) { safe->session.setTempo (bpm); safe->session.setTempoKeySource ("user"); }
            }
            if (r == 2) safe->readTempoKeyAgain();
            safe->repaintAll();
        }), true);
    }
    void chooseKey()
    {
        juce::PopupMenu m, major, minor;
        int tonic = -1; bool isMinor = false;
        tempokey::parseKey (session.key(), tonic, isMinor);
        for (int i = 0; i < 12; ++i)
        {
            major.addItem (i + 1, tempokey::keyName (i, false), true, tonic == i && ! isMinor);
            minor.addItem (i + 13, tempokey::keyName (i, true), true, tonic == i && isMinor);
        }
        m.addSectionHeader ("Key");
        m.addSubMenu ("Major", major);
        m.addSubMenu ("Minor", minor);
        m.addSeparator();
        m.addItem (100, "Read tempo and key from the stems");
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (keyArea)), [safe] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (r == 100) { safe->readTempoKeyAgain(); return; }
            safe->session.setKey (tempokey::keyName ((r - 1) % 12, r > 12));
            safe->session.setTempoKeySource ("user");
            safe->repaintAll();
        });
    }
    void readTempoKeyAgain()
    {
        session.setTempoKeySource ({});
        session.edit().state.removeProperty ("cdTempoKeyFiles", nullptr);
        tkSignature = {};
        if (tkJob != nullptr) { tkJob->stopThread (5000); tkJob.reset(); }
        repaintAll();
    }

    /** Reads the tempo and key from the stems, in the background, when they haven't been read for these stems
        (and you haven't set them yourself). */
    class TempoKeyJob : public juce::Thread
    {
    public:
        TempoKeyJob (std::vector<tempokey::Stem> s, std::function<void (tempokey::Result)> d)
            : juce::Thread ("Crucible tempo and key"), stems (std::move (s)), done (std::move (d)) {}
        void run() override
        {
            auto r = tempokey::analyse (stems, [this] { return threadShouldExit(); });
            if (threadShouldExit()) return;
            juce::MessageManager::callAsync ([cb = done, r] { cb (r); });
        }
    private:
        std::vector<tempokey::Stem> stems;
        std::function<void (tempokey::Result)> done;
    };
    void tempoKeyTick()
    {
        if (++tkTick % 15 != 0) return;   // twice a second is plenty
        if (session.tracks().isEmpty() || session.tempoKeySource() == "user" || autoMix.isRunning()) return;
        if (tkJob != nullptr && tkJob->isThreadRunning()) return;
        auto stems = session.stemsForAnalysis();
        if (stems.empty()) return;
        juce::StringArray sig;
        for (auto& st : stems) sig.add (st.file.getFullPathName() + "@" + juce::String (st.offset, 2) + (st.drums ? "d" : "p"));
        sig.sort (true);
        const auto signature = juce::String::toHexString (sig.joinIntoString ("|").hashCode64());
        if (signature == tkSignature || signature == session.edit().state.getProperty ("cdTempoKeyFiles").toString()) { tkSignature = signature; return; }
        tkSignature = signature;
        juce::Component::SafePointer<DawView> safe (this);
        const auto* edit = &session.edit();
        tkJob = std::make_unique<TempoKeyJob> (std::move (stems), [safe, signature, edit] (tempokey::Result r)
        {
            if (safe == nullptr || &safe->session.edit() != edit || safe->session.tempoKeySource() == "user") return;
            if (r.bpm > 0) safe->session.setTempo (r.bpm);
            if (r.tonic >= 0) safe->session.setKey (tempokey::keyName (r.tonic, r.minor));
            safe->session.setTempoKeySource ("auto");
            safe->session.edit().state.setProperty ("cdTempoKeyFiles", signature, nullptr);
            safe->repaintAll();
        });
        tkJob->startThread (juce::Thread::Priority::low);
        repaint();
    }
    /** What the footer says at its right: the audio format and device, and whether the session is saved. */
    juce::String footerStatus()
    {
        auto& dm = engine.getDeviceManager();
        juce::String fmt = juce::String (dm.getSampleRate() / 1000.0, 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " kHz";
        if (auto* dev = dm.deviceManager.getCurrentAudioDevice())
            fmt << "  /  " << dev->getCurrentBitDepth() << "-bit  /  " << dev->getName();
        const bool saved = ! session.edit().hasChangedSinceSaved() && session.file() != juce::File();
        fmt << "  /  v" << CD_DAW_VERSION << " build " << CD_DAW_BUILD;
        return fmt + "\n" + sessionName() + (session.currentVersion().isNotEmpty() ? "  /  " + session.currentVersion().toUpperCase() : juce::String())
             + (saved ? "  -  all changes saved" : "  -  unsaved changes (click to save)");
    }

    juce::String sessionName() const
    {
        return session.file() == juce::File() ? juce::String ("UNTITLED") : session.file().getFileNameWithoutExtension().toUpperCase();
    }

    void togglePlay()
    {
        startedByHold = false;   // play/stop now belongs to you
        auto& tr = session.transport();
        if (tr.isPlaying()) tr.stop (false, false);
        else tr.play (false);
    }

    /** Hold BEFORE or REF: you hear it from the playhead, in step, until you let go. If nothing was
        playing, holding plays and letting go stops. `key` is the held key's code (0 for the mouse). */
    void holdStart (ReferencePlayer::Which w, int key)
    {
        if (w == ReferencePlayer::reference && ! session.activeReference().existsAsFile()) { browseReferences(); return; }
        if (session.tracks().isEmpty()) return;
        heldKey = key; heldWhich = w;
        auto& tr = session.transport();
        if (! tr.isPlaying()) { startedByHold = true; tr.play (false); }
        refPlayer.follow (true, tr.getPosition().inSeconds());
        if (w == ReferencePlayer::reference || refPlayer.beforeReady()) refPlayer.hold (w);
        refLane.listening = w == ReferencePlayer::reference;
        beforeBtn.setToggleState (w == ReferencePlayer::before, juce::dontSendNotification);
        refBtn.setToggleState (w == ReferencePlayer::reference, juce::dontSendNotification);
        repaintAll(); refLane.repaint();
    }
    /** Let go: straight back to the mix. -1 lets go of whatever is held. */
    void holdEnd (int key)
    {
        if (heldWhich == ReferencePlayer::live && refPlayer.hearing() == ReferencePlayer::live) return;
        if (key != -1 && key != heldKey) return;
        refPlayer.hold (ReferencePlayer::live);
        heldKey = 0; heldWhich = ReferencePlayer::live;
        if (startedByHold) { startedByHold = false; session.transport().stop (false, false); }
        refLane.listening = false;
        beforeBtn.setToggleState (false, juce::dontSendNotification);
        refBtn.setToggleState (false, juce::dontSendNotification);
        repaintAll(); refLane.repaint();
    }
    void browseReferences()
    {
        chooser = std::make_unique<juce::FileChooser> ("Add reference songs", lastFolder(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::canSelectMultipleItems,
                              [this] (const juce::FileChooser& fc)
        {
            for (auto& f : fc.getResults()) session.addReference (f);
            refLane.refresh();
        });
    }
    void showVersions()
    {
        juce::PopupMenu m;
        auto vs = session.versions();
        m.addSectionHeader ("MIX VERSIONS");
        for (int i = 0; i < vs.size(); ++i) m.addItem (100 + i, vs[i], true, vs[i] == session.currentVersion());
        if (vs.isEmpty()) m.addItem (-1, "(none yet)", false);
        m.addSeparator();
        m.addItem (1, "Save this mix as a version...");
        if (! vs.isEmpty())
        {
            juce::PopupMenu del;
            for (int i = 0; i < vs.size(); ++i) del.addItem (200 + i, vs[i]);
            m.addSubMenu ("Delete a version", del);
        }
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, vs] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (r == 1)
            {
                auto* w = new juce::AlertWindow ("Save a mix version", "Name this version (for example \"drier\" or \"vocal up\"):", juce::MessageBoxIconType::NoIcon);
                w->addTextEditor ("name", "Version " + juce::String (vs.size() + 1));
                w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
                w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
                w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int res)
                {
                    if (safe != nullptr && res == 1 && w->getTextEditorContents ("name").trim().isNotEmpty())
                    { safe->session.saveVersion (w->getTextEditorContents ("name").trim()); safe->repaint(); }
                }), true);
                return;
            }
            if (r >= 200) { safe->session.deleteVersion (vs[r - 200]); safe->repaint(); return; }
            if (r >= 100) safe->session.loadVersion (vs[r - 100]);
        });
    }

    void newSession()   // NEW: a project, with its own folder
    {
        session.transport().stop (false, false);
        NewProjectFlow::run (this, session, false, chooser, [this] (bool) { repaint(); });
    }
    void openSession()
    {
        chooser = std::make_unique<juce::FileChooser> ("Open a project", lastFolder(), "*.crucible;*.cdsession");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File() && ! session.open (fc.getResult()))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Open", "That session couldn't be opened.");
            repaint();
        });
    }
    void saveSession (bool forceChoose)
    {
        if (! forceChoose && session.save()) { repaint(); return; }
        if (! forceChoose)   // never saved: it becomes a project, with its own folder
        {
            NewProjectFlow::run (this, session, true, chooser, [this] (bool) { repaint(); });
            return;
        }
        chooser = std::make_unique<juce::FileChooser> ("Save the session", lastFolder().getChildFile ("Untitled" + sessionExtension), "*" + sessionExtension);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File() && ! session.saveAs (fc.getResult()))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Save", "The session couldn't be saved there.");
            repaint();
        });
    }
    void browseStems()
    {
        chooser = std::make_unique<juce::FileChooser> ("Add stems", lastFolder(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::canSelectMultipleItems,
                              [this] (const juce::FileChooser& fc)
        {
            juce::StringArray paths;
            for (auto& f : fc.getResults()) paths.add (f.getFullPathName());
            session.addStems (audioFilesIn (paths));
            rebuild();
        });
    }
    void exportMix()
    {
        if (session.tracks().isEmpty()) return;
        auto suggested = session.isProject() ? session.bouncesFolder().getNonexistentChildFile (session.file().getFileNameWithoutExtension(), ".wav", false)
                       : session.file() != juce::File() ? session.file().withFileExtension (".wav")
                                                        : lastFolder().getChildFile ("Mix.wav");
        chooser = std::make_unique<juce::FileChooser> ("Export the mix", suggested, "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == juce::File()) return;
            const bool ok = session.renderMix (f.withFileExtension (".wav"));
            juce::AlertWindow::showMessageBoxAsync (ok ? juce::MessageBoxIconType::InfoIcon : juce::MessageBoxIconType::WarningIcon,
                                                    "Export", ok ? "The mix is in " + f.withFileExtension (".wav").getFullPathName()
                                                                 : "The mix couldn't be exported.");
        });
    }
    void showAudioSettings()
    {
        auto* sel = new juce::AudioDeviceSelectorComponent (engine.getDeviceManager().deviceManager, 0, 2, 0, 2, false, false, true, false);
        sel->setSize (520, 420);
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (sel);
        o.dialogTitle = "Audio settings";
        o.dialogBackgroundColour = neo::panel;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }
    juce::File lastFolder() const
    {
        return session.file() != juce::File() ? session.file().getParentDirectory() : ProjectList::defaultLocation();
    }

    te::Engine& engine;
    Session& session;
    DawLookAndFeel laf;
    View view;
    Ruler ruler;
    TracksArea area;
    DawControl control { session };
    AutoMix autoMix { session, control };
    StageBar stageBar { session, autoMix };
    ReferencePlayer refPlayer { engine };
    SidePanel side { session };
    ChainPanel& chainPanel = side.getChain();
    ReferenceLane refLane { session, view, refPlayer };
    MeterBar meters { refPlayer.output() };
    juce::Viewport viewport;
    juce::ScrollBar hbar { false };
    juce::Slider zoom;
    HoldButton beforeBtn { "BEFORE" }, refBtn { "REF" };
    juce::TextButton masterBtn { "MASTER FX" };
    ReferencePlayer::Which heldWhich = ReferencePlayer::live;
    int heldKey = 0;
    bool startedByHold = false, beforeDirty = true;
    juce::TextButton audioBtn { "AUDIO" }, snapBtn { "SNAP" }, addBtn { "ADD STEMS" };
    IconButton toStartBtn { "Back to the start", IconButton::toStart }, stopBtn { "Stop", IconButton::stop },
               playBtn { "Play", IconButton::play }, loopBtn { "Loop", IconButton::loop };
    juce::Image logo;
    UpdateLamp updateLamp;
    juce::Rectangle<int> clockArea, aiArea, logoArea, sigArea, tempoArea, keyArea, meterArea, hoverArea;
    std::unique_ptr<TempoKeyJob> tkJob;
    juce::String tkSignature;
    int tkTick = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ValueTree watched;
    bool needsRebuild = false, needsRefresh = false, dropping = false, aiShown = false;
    juce::String activity;
    bool activityOk = true;
    juce::uint32 activityUntil = 0;
    te::AudioTrack* dropLane = nullptr;
};
} // namespace cdd
