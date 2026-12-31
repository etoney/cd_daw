#pragma once
// The window: drop stems in, line them up, play, set levels, save and export the mix.
#include "Session.h"
#include "NeonTheme.h"
#include "ChainPanel.h"
#include "ReferencePlayer.h"
#include "PreviewPlayer.h"
#include "ProjectsScreen.h"
#include "ClaudeApi.h"
#include "MeterBar.h"
#include "DawControl.h"
#include "StageBar.h"
#include "MasteringPage.h"
#include "HeaderParts.h"
#include "SendReview.h"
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
    juce::Array<te::AudioTrack*> selection;    // tracks picked together (Shift: a range, Option/Alt: one more)
    te::AudioTrack* anchor = nullptr;          // where a Shift range starts
    // a highlighted part of a track (drag across it): effects on just that part, a section, a note
    te::AudioTrack* hlTrack = nullptr;
    double hlStart = 0, hlEnd = 0;
    bool hasHighlight() const { return hlTrack != nullptr && hlEnd - hlStart > 0.01; }
    juce::String selectedMarker;   // a section marker picked in the ruler: Left/Right nudge it, Delete removes it
    std::function<void()> changed;
    std::function<void (te::AudioTrack*, double, double)> onHighlightMenu;   // right-click on the highlight
    // the effect labels on parts of tracks: a click on one (in the lanes' coordinates) opens that effect in the chain
    std::function<bool (juce::Point<int>)> effectLabelClick;
    std::function<void (te::AudioTrack*, CDEffect*)> showEffect;

    /** The rows, top to bottom: folders (a slim row) and the tracks in them (hidden while the folder is closed). */
    struct Row { te::Track* track = nullptr; bool folder = false; int y = 0, h = 0; };
    static constexpr int trackH = 100, folderH = 46;
    /** BUS off: the tracks listed on their own, the bus rows hidden. Only the view: the buses still sum their tracks
        through their chains, so the mix sounds exactly the same either way. Kept with the session (not an undo step). */
    static inline const juce::Identifier busViewId { "cdBusView" };
    static bool busView (Session& s) { return (bool) s.edit().state.getProperty (busViewId, true); }
    static void setBusView (Session& s, bool on) { s.edit().state.setProperty (busViewId, on, nullptr); }
    std::vector<Row> rows;
    int totalH = 0;
    void layout (Session& s)
    {
        rows.clear();
        int y = 0;
        const bool buses = busView (s);
        std::function<void (te::Track&, bool)> add = [&] (te::Track& t, bool shown)
        {
            if (auto* f = dynamic_cast<te::FolderTrack*> (&t))
            {
                if (shown && buses) { rows.push_back ({ f, true, y, folderH }); y += folderH; }
                const bool open = shown && (! buses || ! Session::folderCollapsed (*f));
                for (auto* sub : f->getAllSubTracks (false)) add (*sub, open);
            }
            else if (auto* a = dynamic_cast<te::AudioTrack*> (&t))
            {
                if (shown) { rows.push_back ({ a, false, y, trackH }); y += trackH; }
            }
        };
        for (auto* t : te::getAllTracks (s.edit()))
            if (t->getParentFolderTrack() == nullptr && (dynamic_cast<te::AudioTrack*> (t) != nullptr || dynamic_cast<te::FolderTrack*> (t) != nullptr))
                add (*t, true);
        totalH = y;
    }
    const Row* rowOf (const te::Track* t) const
    {
        for (auto& r : rows) if (r.track == t) return &r;
        return nullptr;
    }
    const Row* rowAt (int y) const
    {
        for (auto& r : rows) if (y >= r.y && y < r.y + r.h) return &r;
        return nullptr;
    }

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
            thumb = std::make_unique<te::SmartThumbnail> (c.edit.engine, w->getPlaybackFile(), *this, nullptr);   // no Edit: the picture must not outlive the session it came from (it keeps its cache in the engine's folder)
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
        g.drawText (clip->getName(), head.reduced (14.0f, 0).toNearestInt(), juce::Justification::centredLeft, true);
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
        if (at != nullptr)
            if (auto* cu = dynamic_cast<CleanupEffect*> (Session::firstOfKind (*at, "cleanup")); cu != nullptr && cu->isEnabled())
            {   // what clean-up silences shows darker (breaths a little)
                const double cs = clip->getPosition().getStart().inSeconds(), ce = clip->getPosition().getEnd().inSeconds();
                for (auto& q : cu->quiet())
                {
                    if (q.end <= cs || q.start >= ce) continue;
                    const float x0 = (float) ((juce::jmax (q.start, cs) - cs) * view.pps), x1 = (float) ((juce::jmin (q.end, ce) - cs) * view.pps);
                    if (x1 - x0 < 0.5f) continue;
                    g.setColour (neo::bg.withAlpha (q.breath ? 0.35f : 0.62f));
                    g.fillRect (juce::Rectangle<float> (r.getX() + x0, r.getY(), x1 - x0, r.getHeight()));
                }
            }
        paintFades (g, r, col);
        if (! heard) g.endTransparencyLayer();
        if (fadeDrag != 0)
        {
            auto tag = getLocalBounds().removeFromTop (17).reduced (2);
            tag = fadeDrag == 1 ? tag.removeFromLeft (110) : tag.removeFromRight (110);
            g.setColour (neo::bg.withAlpha (0.85f)); g.fillRoundedRectangle (tag.toFloat(), 3.0f);
            g.setColour (neo::cyan); g.setFont (neo::font (11.0f, true));
            const double len = fadeDrag == 1 ? Session::fadeIn (*clip) : Session::fadeOut (*clip);
            g.drawText (juce::String (fadeDrag == 1 ? "FADE IN " : "FADE OUT ") + (len < 1.0 ? juce::String (juce::roundToInt (len * 1000)) + " ms" : juce::String (len, 2) + " s"),
                        tag, juce::Justification::centred);
        }
        if (dragging)
        {
            auto tag = getLocalBounds().removeFromTop (17).removeFromRight (120).reduced (2);
            g.setColour (neo::bg.withAlpha (0.85f)); g.fillRoundedRectangle (tag.toFloat(), 3.0f);
            g.setColour (snappedNow ? neo::amber : neo::cyan); g.setFont (neo::font (11.0f, true));
            g.drawText ((snappedNow ? "SNAP " : "") + timeString (clip->getPosition().getStart().inSeconds()), tag, juce::Justification::centred);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const int h = handleAt (e.position);
        if (h != hoverHandle) { hoverHandle = h; repaint(); }
        setMouseCursor (h != 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseExit (const juce::MouseEvent&) override { hoverHandle = 0; hoverClip = false; repaint(); }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {   // double-click a fade handle: no fade
        if (const int h = handleAt (e.position); h != 0)
        {
            clip->edit.getUndoManager().beginNewTransaction ("Remove fade");
            Session::setFades (*clip, h == 1 ? 0.0 : -1.0, h == 2 ? 0.0 : -1.0);
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        fadeDrag = 0;
        if (! e.mods.isPopupMenu())
            if (const int h = handleAt (e.position); h != 0)
            {   // a fade handle: drag it in from the clip's edge
                view.select (clip.get());
                fadeDrag = h;
                clip->edit.getUndoManager().beginNewTransaction (h == 1 ? "Fade in" : "Fade out");
                // the fade starts where the sound does: silence at this end is trimmed off first (undone with the fade)
                if (Session::trimSilenceFor (*clip, h == 1, h == 2)) { if (auto* p = getParentComponent()) p->resized(); }
                repaint();
                return;
            }
        if (! e.mods.isPopupMenu() && view.effectLabelClick
            && view.effectLabelClick (e.getEventRelativeTo (getParentComponent()).getPosition())) { labelClicked = true; return; }
        labelClicked = false;
        if (! e.mods.isPopupMenu() || ! view.hasHighlight()) { grabKeyboardFocus(); view.select (clip.get()); }
        forwarding = forward && forward (e.getEventRelativeTo (getParentComponent()), 0);   // a plain drag highlights; Cmd/Ctrl-drag moves it
        if (forwarding) return;
        if (e.mods.isPopupMenu()) { showMenu(); return; }
        dragStart = clip->getPosition().getStart().inSeconds();
        dragging = false;
        clip->edit.getUndoManager().beginNewTransaction ("Move clip");
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (fadeDrag != 0)
        {
            const auto r = bodyRect();
            const double secs = juce::jmax (0.0, (fadeDrag == 1 ? e.position.x - r.getX() : r.getRight() - e.position.x) / view.pps);
            Session::setFades (*clip, fadeDrag == 1 ? secs : -1.0, fadeDrag == 2 ? secs : -1.0);
            repaint();
            return;
        }
        if (labelClicked) return;
        if (forwarding) { forward (e.getEventRelativeTo (getParentComponent()), 1); return; }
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

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (fadeDrag != 0) { fadeDrag = 0; repaint(); return; }
        if (labelClicked) { labelClicked = false; return; }
        if (forwarding) { forward (e.getEventRelativeTo (getParentComponent()), 2); forwarding = false; return; }
        dragging = false; snappedNow = false; repaint();
    }
    std::function<bool (const juce::MouseEvent&, int)> forward;   // set by the lanes

    bool keyPressed (const juce::KeyPress& k) override
    {
        const double step = k.getModifiers().isShiftDown() ? 0.010 : 0.001;   // 1 ms, Shift 10 ms
        auto start = clip->getPosition().getStart().inSeconds();
        if (k.getModifiers().isAltDown()) return false;   // Option/Alt + arrows: the pan (the view handles it)
        if (k.getKeyCode() == juce::KeyPress::leftKey)  { nudge (start - step); return true; }
        if (k.getKeyCode() == juce::KeyPress::rightKey) { nudge (start + step); return true; }
        if (k.getKeyCode() == juce::KeyPress::deleteKey || k.getKeyCode() == juce::KeyPress::backspaceKey)
        { deleteClip(); return true; }
        return false;
    }

private:
    juce::Rectangle<float> bodyRect() const { return getLocalBounds().toFloat().reduced (0.5f, 2.0f); }
    /** The fade handles: small squares on the clip's top edge, at the end of each fade (1 in, 2 out, 0 neither). */
    juce::Rectangle<float> handleRect (int which) const
    {
        const auto r = bodyRect();
        const float s = 9.0f;
        const float x = which == 1 ? r.getX() + (float) (Session::fadeIn (*clip) * view.pps)
                                   : r.getRight() - (float) (Session::fadeOut (*clip) * view.pps);
        const float cx = which == 1 ? juce::jmax (r.getX() + s * 0.5f + 1.0f, x) : juce::jmin (r.getRight() - s * 0.5f - 1.0f, x);
        return { cx - s * 0.5f, r.getY() + 1.0f, s, s };
    }
    int handleAt (juce::Point<float> p) const
    {
        if (dynamic_cast<te::AudioClipBase*> (clip.get()) == nullptr) return 0;
        // the out handle wins near the end of a short clip only when it's closer
        const auto a = handleRect (1).expanded (4.0f), b = handleRect (2).expanded (4.0f);
        const bool inA = a.contains (p), inB = b.contains (p);
        if (inA && inB) return p.getDistanceFrom (a.getCentre()) <= p.getDistanceFrom (b.getCentre()) ? 1 : 2;
        return inA ? 1 : inB ? 2 : 0;
    }
    void paintFades (juce::Graphics& g, juce::Rectangle<float> body, juce::Colour col)
    {
        auto* ac = dynamic_cast<te::AudioClipBase*> (clip.get());
        if (ac == nullptr) return;
        const auto r = bodyRect();
        const float top = body.getY(), bottom = body.getBottom();
        for (int which : { 1, 2 })
        {
            const double len = which == 1 ? ac->getFadeIn().inSeconds() : ac->getFadeOut().inSeconds();
            const float w = (float) (len * view.pps);
            if (w >= 1.0f)
            {   // the part the fade turns down, shaded, and its curve
                const auto type = which == 1 ? ac->getFadeInType() : ac->getFadeOutType();
                const float x0 = which == 1 ? r.getX() : r.getRight() - w;
                juce::Path curve, shade;
                const int steps = juce::jlimit (2, 64, (int) w / 3);
                for (int k = 0; k <= steps; ++k)
                {
                    const float a = (float) k / (float) steps;
                    const float gain = te::AudioFadeCurve::alphaToGainForType (type, which == 1 ? a : 1.0f - a);
                    const juce::Point<float> pt (x0 + a * w, bottom - gain * (bottom - top));
                    if (k == 0) curve.startNewSubPath (pt); else curve.lineTo (pt);
                }
                shade = curve;
                shade.lineTo (x0 + w, top); shade.lineTo (x0, top);   // above the curve: what's turned down
                shade.closeSubPath();
                g.setColour (neo::bg.withAlpha (0.55f)); g.fillPath (shade);
                g.setColour (juce::Colours::white.withAlpha (0.8f)); g.strokePath (curve, juce::PathStrokeType (1.3f));
            }
            const bool on = hoverHandle == which || fadeDrag == which;
            if (on || view.selected == clip.get() || w >= 1.0f || hoverClip)
            {
                auto h = handleRect (which);
                g.setColour (on ? neo::cyan : col.brighter (0.6f).withAlpha (0.9f)); g.fillRect (h);
                g.setColour (neo::bg.withAlpha (0.8f)); g.drawRect (h, 1.0f);
            }
        }
    }
    void mouseEnter (const juce::MouseEvent&) override { hoverClip = true; repaint(); }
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
        m.addItem (4, "Highlight part of it... (drag across it)");
        m.addItem (5, "Highlight the whole clip (for effects, a section, a note)");
        m.addSeparator();
        m.addItem (1, "Start at 0:00");
        m.addItem (2, "Start at the playhead");
        if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip.get()))
        {
            m.addSeparator();
            juce::PopupMenu fi, fo;
            const char* names[] { "Linear", "Fast (sine)", "Slow", "S-curve" };
            for (int k = 0; k < 4; ++k)
            {
                fi.addItem (20 + k, names[k], true, (int) ac->getFadeInType() == k + 1);
                fo.addItem (30 + k, names[k], true, (int) ac->getFadeOutType() == k + 1);
            }
            m.addSubMenu ("Fade in shape", fi);
            m.addSubMenu ("Fade out shape", fo);
            m.addItem (40, "Remove fades", ac->getFadeIn() > te::TimeDuration() || ac->getFadeOut() > te::TimeDuration());
        }
        m.addSeparator();
        m.addItem (3, "Delete clip");
        juce::Component::SafePointer<ClipView> safe (this);
        m.showMenuAsync ({}, [safe] (int r)
        {
            if (safe == nullptr) return;
            if (r == 1) safe->nudge (0.0);
            if (r == 2) safe->nudge (safe->session.transport().getPosition().inSeconds());
            if (r == 3) safe->deleteClip();
            if (auto* ac = dynamic_cast<te::AudioClipBase*> (safe->clip.get()); ac != nullptr && r >= 20 && r <= 40)
            {
                ac->edit.getUndoManager().beginNewTransaction ("Fade");
                if (r >= 20 && r < 24) ac->setFadeInType ((te::AudioFadeCurve::Type) (r - 19));
                if (r >= 30 && r < 34) ac->setFadeOutType ((te::AudioFadeCurve::Type) (r - 29));
                if (r == 40) Session::setFades (*ac, 0.0, 0.0);
                safe->repaint();
            }
            if (r == 5)
            {   // the clip's span on its track, and the menu for it at once
                auto* at = dynamic_cast<te::AudioTrack*> (safe->clip->getClipTrack());
                const auto pos = safe->clip->getPosition();
                safe->view.hlTrack = at;
                safe->view.hlStart = pos.getStart().inSeconds();
                safe->view.hlEnd = pos.getEnd().inSeconds();
                if (auto* p = safe->getParentComponent()) p->repaint();
                if (safe->view.onHighlightMenu) safe->view.onHighlightMenu (at, safe->view.hlStart, safe->view.hlEnd);
            }
            if (r == 4)
            {
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Highlight part of a track",
                        "Drag across the track over the part you want: a white box marks it. Then right-click inside the box for an "
                        "effect on just that part, a song section, a note for Claude, or a loop. To move a clip, hold Cmd (Ctrl on Windows) and drag it.");
            }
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
    bool dragging = false, snappedNow = false, forwarding = false, labelClicked = false, hoverClip = false;
    int fadeDrag = 0, hoverHandle = 0;   // 1 the fade in, 2 the fade out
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
        group ("Drums", { "Kick", "Snare", "Toms", "Hi-Hat", "Cymbals", "Overheads", "Room", "Drums", "Percussion" });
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
        mute.onClick = [this]
        {
            track->edit.getUndoManager().beginNewTransaction ("Mute");
            Session::setMute (*track, mute.getToggleState());
            for (auto* p : others()) Session::setMute (*p, mute.getToggleState());   // the picked tracks together
            if (onMuteSolo) onMuteSolo();
        };
        solo.onClick = [this]
        {
            track->edit.getUndoManager().beginNewTransaction ("Solo");
            Session::setSolo (*track, solo.getToggleState());
            for (auto* p : others()) Session::setSolo (*p, solo.getToggleState());
            if (onMuteSolo) onMuteSolo();
        };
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
        volume.onValueChange = [this]
        {   // the picked tracks move by as much, each from where it is
            const double d = volume.getValue() - lastVol;
            Session::setVolumeDb (*track, volume.getValue());
            for (auto* p : others()) Session::setVolumeDb (*p, juce::jlimit (-60.0, 6.0, Session::volumeDb (*p) + d));
            lastVol = volume.getValue();
            if (! others().isEmpty() && onGroupMoved) onGroupMoved();
        };
        pan.onValueChange = [this]
        {
            const double d = pan.getValue() - lastPan;
            Session::setPan (*track, pan.getValue());
            for (auto* p : others()) Session::setPan (*p, juce::jlimit (-1.0, 1.0, Session::pan (*p) + d));
            lastPan = pan.getValue();
            if (! others().isEmpty() && onGroupMoved) onGroupMoved();
        };
        lastVol = volume.getValue(); lastPan = pan.getValue();
        addAndMakeVisible (volume);
        addAndMakeVisible (pan);
    }

    te::AudioTrack& getTrack() { return *track; }
    juce::Slider& getVolume() { return volume; }
    /** Shows what the session says now (after Claude or an undo changed it). */
    void refresh()
    {
        if (! name.isBeingEdited()) name.setText (track->getName(), juce::dontSendNotification);
        mute.setToggleState (track->isMuted (false), juce::dontSendNotification);
        solo.setToggleState (track->isSolo (false), juce::dontSendNotification);
        if (! volume.isMouseButtonDown()) { volume.setValue (Session::volumeDb (*track), juce::dontSendNotification); lastVol = volume.getValue(); }
        if (! pan.isMouseButtonDown()) { pan.setValue (Session::pan (*track), juce::dontSendNotification); lastPan = pan.getValue(); }
        volume.getProperties().set ("accent0", (juce::int64) track->getColour().getARGB());
        roleTag.setBounds (roleTag.getBounds().withWidth (juce::jmin (getWidth() - 130, roleTag.idealWidth())));
        volume.repaint(); roleTag.repaint();
    }
    std::function<void(te::AudioTrack&)> onDelete;
    std::function<void()> onMuteSolo;
    std::function<void(te::AudioTrack&)> onSelect;
    std::function<void(te::AudioTrack&)> onRoleChanged;
    std::function<void(te::AudioTrack&, juce::ModifierKeys)> onPick;   // a click: select it, Shift a range, Option/Alt add or drop
    std::function<juce::Array<te::AudioTrack*>()> selectionNow;       // the tracks picked together
    std::function<void()> onGroupMoved;
    bool selected = false, picked = false;
    /** The other picked tracks, when this one is among them. */
    juce::Array<te::AudioTrack*> others() const
    {
        juce::Array<te::AudioTrack*> out;
        if (! selectionNow) return out;
        auto sel = selectionNow();
        if (sel.size() < 2 || ! sel.contains (track.get())) return out;
        for (auto* t : sel) if (t != track.get()) out.add (t);
        return out;
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (4.0f, 2.0f);
        const auto col = track->getColour();
        g.setGradientFill (juce::ColourGradient (juce::Colour (selected ? 0xff1f1f23 : 0xff19191c), r.getX(), r.getY(),
                                                 juce::Colour (0xff111113), r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle (r, 7.0f);
        if (picked) { g.setColour (juce::Colours::white.withAlpha (0.05f)); g.fillRoundedRectangle (r, 7.0f); }
        g.setColour (selected ? col.withAlpha (0.85f) : picked ? juce::Colours::white.withAlpha (0.55f) : neo::edge);
        g.drawRoundedRectangle (r.reduced (0.5f), 7.0f, selected || picked ? 1.5f : 1.0f);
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
        if (! e.mods.isPopupMenu() || ! picked)
        {
            if (onPick) onPick (*track, e.mods);
            else if (onSelect) onSelect (*track);
        }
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
    double lastVol = 0, lastPan = 0;
    juce::Label name;
    RoleTag roleTag { *track };
    juce::TextButton mute { "M" }, solo { "S" };
    juce::Slider volume, pan;
};

//==============================================================================
/** The lanes: one row per track (and a slim one per folder), holding the clips. Lives inside a vertical Viewport
    with the headers. Dragging highlights part of a track (Cmd/Ctrl-drag moves a clip); right-click the highlight for what to do with it. */
class Lanes : public juce::Component
{
public:
    Lanes (Session& s, View& v) : session (s), view (v)
    {
        view.effectLabelClick = [this] (juce::Point<int> p) { return clickEffectLabel (p); };
    }
    ~Lanes() override { view.effectLabelClick = nullptr; }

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
            cv->forward = [this] (const juce::MouseEvent& e, int phase) { return highlightMouse (e, phase); };
            addAndMakeVisible (cv);
        }
        resized();
    }

    void clear() { clips.clear(); }
    void repaintClips() { for (auto* c : clips) c->repaint(); }

    te::AudioTrack* trackAtScreenY (int screenY)
    {
        const int y = getLocalPoint (nullptr, juce::Point<int> (0, screenY)).y;
        if (auto* r = view.rowAt (y)) return dynamic_cast<te::AudioTrack*> (r->track);
        return nullptr;
    }

    void paint (juce::Graphics& g) override
    {
        int i = 0;
        for (auto& r : view.rows)
        {
            auto row = juce::Rectangle<int> (0, r.y, getWidth(), r.h);
            if (r.folder)
            {   // a folder: a band in its colour, with its tracks' clips as thin bars
                auto* f = dynamic_cast<te::FolderTrack*> (r.track);
                const auto col = f->getColour();
                g.setColour (col.withAlpha (0.07f)); g.fillRect (row.reduced (0, 1));
                g.setColour (col.withAlpha (0.35f)); g.drawHorizontalLine (r.y + r.h - 1, 0, (float) getWidth());
                auto subs = f->getAllSubTracks (false);
                const int bars = juce::jmax (1, subs.size());
                const float bh = juce::jlimit (2.0f, 5.0f, (float) (r.h - 12) / (float) bars);
                for (int k = 0; k < subs.size(); ++k)
                    if (auto* at = dynamic_cast<te::AudioTrack*> (subs[k]))
                        for (auto* c : at->getClips())
                        {
                            const auto pos = c->getPosition();
                            const int x1 = view.x (pos.getStart().inSeconds()), x2 = view.x (pos.getEnd().inSeconds());
                            g.setColour (at->getColour().withAlpha (0.6f));
                            g.fillRect ((float) x1, (float) r.y + 6.0f + k * bh, (float) juce::jmax (2, x2 - x1), juce::jmax (1.0f, bh - 1.0f));
                        }
                continue;
            }
            g.setColour (i++ % 2 ? neo::panel.withAlpha (0.55f) : neo::panel.withAlpha (0.35f));
            g.fillRect (row.reduced (0, 1));
        }
        // seconds grid
        const double step = view.pps >= 60 ? 1.0 : view.pps >= 15 ? 5.0 : view.pps >= 4 ? 15.0 : 60.0;
        g.setColour (neo::edge.withAlpha (0.5f));
        for (double t = std::floor (view.start / step) * step; view.x (t) < getWidth(); t += step)
            if (t >= 0) g.drawVerticalLine (view.x (t), 0.0f, (float) getHeight());
        g.setColour (neo::textFaint.withAlpha (0.6f));
        g.drawVerticalLine (view.x (0.0), 0.0f, (float) getHeight());
        // where the song's sections change
        for (auto sec : session.sections())
            for (double t : { (double) sec["start"], (double) sec["end"] })
            {
                g.setColour (Session::sectionColour (sec["name"].toString()).withAlpha (0.45f));
                g.drawVerticalLine (view.x (t), 0.0f, (float) getHeight());
            }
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
        // the highlight: bright on its track, faint across the rest
        if (view.hasHighlight())
            if (auto* r = view.rowOf (view.hlTrack))
            {
                const int x1 = view.x (view.hlStart), x2 = view.x (view.hlEnd);
                g.setColour (juce::Colours::white.withAlpha (0.04f)); g.fillRect (x1, 0, x2 - x1, getHeight());
                auto band = juce::Rectangle<int> (x1, r->y + 2, x2 - x1, r->h - 4).toFloat();
                g.setColour (juce::Colours::white.withAlpha (0.16f)); g.fillRoundedRectangle (band, 3.0f);
                g.setColour (juce::Colours::white.withAlpha (0.8f)); g.drawRoundedRectangle (band, 3.0f, 1.2f);
                g.setFont (neo::caps (8.5f));
                g.drawText (timeString (view.hlStart, false) + " - " + timeString (view.hlEnd, false) + "   RIGHT-CLICK FOR EFFECTS, SECTION, NOTE",
                            band.reduced (6, 4).toNearestInt(), juce::Justification::topLeft, true);
            }
        // effects on part of a track: where each one works, marked along the bottom of its track (a click opens it)
        labelHits.clear();
        for (auto* t : session.tracks())
            if (auto* r = view.rowOf (t))
            {
                if (r->h < 24) continue;
                int row = 0;   // more than one on a track: stacked upward
                for (auto* fx : Session::chain (*t))
                {
                    if (! fx->isSectionEffect()) continue;
                    const int lift = 15 * row++;
                    if (16 + lift > r->h - 4) break;
                    const bool on = fx->isEnabled();
                    juce::String label (fx->getName().upToFirstOccurrenceOf ("(", false, false).trim().toUpperCase());
                    if (juce::String (fx->kind()) == "trim") label = "LEVEL " + juce::String (fx->stored (fx->indexOf ("gain_db")) >= 0 ? "+" : "") + juce::String (fx->stored (fx->indexOf ("gain_db")), 1) + " DB";
                    for (auto& part : fx->sections())
                    {
                        const int x1 = view.x (part.getStart()), x2 = view.x (part.getEnd());
                        if (x2 < 0 || x1 > getWidth()) continue;
                        auto band = juce::Rectangle<int> (x1, r->y + r->h - 16 - lift, juce::jmax (4, x2 - x1), 13).toFloat();
                        g.setColour (neo::amber.withAlpha (on ? 0.22f : 0.08f)); g.fillRoundedRectangle (band, 3.0f);
                        g.setColour (neo::amber.withAlpha (on ? 0.9f : 0.35f)); g.drawRoundedRectangle (band, 3.0f, 1.0f);
                        g.setFont (neo::caps (8.0f));
                        g.drawText (label, band.reduced (5, 0).toNearestInt(), juce::Justification::centredLeft, true);
                        labelHits.push_back ({ band.toNearestInt(), t, fx });
                    }
                }
            }
        // notes for Claude: a yellow line where each starts (on its track, or across all of them)
        for (auto n : session.notes())
        {
            const int x = view.x ((double) n["start"]);
            const bool done = (bool) n["done"];
            int y0 = 0, y1 = getHeight();
            for (auto* t : session.tracks())
                if (t->itemID.toString() == n["track"].toString())
                    if (auto* r = view.rowOf (t)) { y0 = r->y; y1 = r->y + r->h; }
            g.setColour (neo::amber.withAlpha (done ? 0.25f : 0.8f));
            const float dash[] { 4.0f, 3.0f };
            g.drawDashedLine (juce::Line<float> ((float) x, (float) y0, (float) x, (float) y1), dash, 2, 1.2f);
            if ((double) n["end"] > (double) n["start"] + 0.01)
            {
                g.setColour (neo::amber.withAlpha (done ? 0.03f : 0.07f));
                g.fillRect (x, y0, view.x ((double) n["end"]) - x, y1 - y0);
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
            const auto* r = view.rowOf (c.getClipTrack() != nullptr ? dynamic_cast<te::Track*> (c.getClipTrack()) : nullptr);
            const auto pos = c.getPosition();
            const int x1 = view.x (pos.getStart().inSeconds()), x2 = view.x (pos.getEnd().inSeconds());
            if (r != nullptr) cv->setBounds (x1, r->y + 2, juce::jmax (4, x2 - x1), r->h - 4);
            cv->setVisible (r != nullptr && x2 > 0 && x1 < getWidth());
        }
    }

    // A plain drag highlights part of a track (from the lane or over its clips); Cmd/Ctrl-drag moves a clip instead.
    // A click without a drag highlights nothing.
    bool highlightMouse (const juce::MouseEvent& e, int phase)   // 0 down, 1 drag, 2 up
    {
        if (phase == 0)
        {
            if (e.mods.isPopupMenu() && view.hasHighlight())
            {
                const auto* r = view.rowOf (view.hlTrack);
                const double t = view.t (e.x);
                if (r != nullptr && e.y >= r->y && e.y < r->y + r->h && t >= view.hlStart && t <= view.hlEnd)
                {
                    if (view.onHighlightMenu) view.onHighlightMenu (view.hlTrack, view.hlStart, view.hlEnd);
                    return true;
                }
                return false;
            }
            highlighting = ! e.mods.isCommandDown() && ! e.mods.isPopupMenu();
            if (! highlighting) return false;
            view.hlTrack = nullptr;   // set once it's really a drag
            view.hlStart = view.hlEnd = snapBeat (view.t (e.x));
            repaint();
            return true;
        }
        if (! highlighting) return false;
        if (e.getDistanceFromDragStart() < 4)
        {   // only a click so far: no highlight
            view.hlTrack = phase == 2 ? nullptr : view.hlTrack;
            if (phase == 2) { highlighting = false; repaint(); }
            return true;
        }
        if (view.hlTrack == nullptr)
            if (const auto* r = view.rowAt (e.getMouseDownY())) view.hlTrack = dynamic_cast<te::AudioTrack*> (r->track);
        const double a = snapBeat (view.t (e.getMouseDownX())), b = snapBeat (view.t (e.x));
        view.hlStart = juce::jmax (0.0, juce::jmin (a, b));
        view.hlEnd = juce::jmax (0.0, juce::jmax (a, b));
        if (phase == 2) highlighting = false;
        repaint();
        return true;
    }
    /** A click on the label of an effect on part of a track: that effect opens in the chain. */
    bool clickEffectLabel (juce::Point<int> p)
    {
        for (auto it = labelHits.rbegin(); it != labelHits.rend(); ++it)
            if (it->area.expanded (0, 1).contains (p))
            {
                auto* t = it->track; auto* fx = it->fx;
                bool stillThere = false;   // (the chain may have changed since the paint)
                for (auto* f : Session::chain (*t)) stillThere = stillThere || f == fx;
                if (stillThere && view.showEffect) view.showEffect (t, fx);
                return stillThere;
            }
        return false;
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        bool over = false;
        for (auto& h : labelHits) over = over || h.area.contains (e.getPosition());
        setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() && clickEffectLabel (e.getPosition())) return;
        if (! e.mods.isPopupMenu() && ! e.mods.isCommandDown())
        {   // a click puts the playhead there (and the old highlight away); a drag from here highlights
            view.select (nullptr);
            session.transport().setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, view.t (e.x))));
        }
        if (highlightMouse (e, 0)) return;
        if (view.hasHighlight()) { view.hlTrack = nullptr; }
        view.select (nullptr);
        session.transport().setPosition (te::TimePosition::fromSeconds (juce::jmax (0.0, view.t (e.x))));
        repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override { highlightMouse (e, 1); }
    void mouseUp (const juce::MouseEvent& e) override { highlightMouse (e, 2); }

private:
    Session& session;
    View& view;
    juce::OwnedArray<ClipView> clips;
    bool highlighting = false;
    struct LabelHit { juce::Rectangle<int> area; te::AudioTrack* track; CDEffect* fx; };
    std::vector<LabelHit> labelHits;
    double snapBeat (double t) const
    {
        t = juce::jmax (0.0, t);
        if (! view.snap) return t;
        auto& ts = session.edit().tempoSequence;   // to the nearest 16th note
        const auto b = ts.toBeats (te::TimePosition::fromSeconds (t)).inBeats();
        return ts.toTime (te::BeatPosition::fromBeats (std::round (b * 4.0) / 4.0)).inSeconds();
    }
};

//==============================================================================
class Ruler : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr int loopH = 11;   // the loop strip along the top
    static constexpr int secH = 17;    // the song's sections and the notes, along the bottom
    int timeBottom() const { return getHeight() - secH; }
    std::function<void (double, double)> onRangeMenu;          // a span between markers clicked in the sections strip
    std::function<void (juce::ValueTree)> onSectionMenu, onNoteMenu;
    Ruler (Session& s, View& v) : session (s), view (v)
    {
        setTooltip ("Click or drag to move the playhead. Drag along the top strip to set the loop (it snaps to beats); "
                    "click the loop to turn it on or off (L). Song sections, along the bottom strip: press M while it plays to drop a marker; "
                    "click between two markers to name the section; click a marker to pick it, then Left/Right nudge it (10 ms, Shift 1 ms), "
                    "drag it, or Delete removes it.");
    }
    void paint (juce::Graphics& g) override
    {
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff151517), 0, 0, juce::Colour (0xff0d0d0f), 0, (float) getHeight(), false));
        g.fillRect (getLocalBounds());
        g.setColour (juce::Colour (0xff0a0a0b)); g.fillRect (0, 0, getWidth(), loopH);
        g.setColour (neo::edge); g.drawHorizontalLine (loopH, 0, (float) getWidth()); g.drawHorizontalLine (getHeight() - 1, 0, (float) getWidth());
        g.drawHorizontalLine (timeBottom(), 0, (float) getWidth());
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
            g.setColour (neo::edgeHi); g.drawVerticalLine (x, (float) timeBottom() - 7, (float) timeBottom());
            g.setColour (neo::textDim); g.drawText (timeString (t, false), x + 3, loopH + 1, 60, timeBottom() - loopH - 3, juce::Justification::centredLeft);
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
        // the song's sections, and the notes for Claude
        {
            auto strip = juce::Rectangle<int> (0, timeBottom() + 1, getWidth(), secH - 2);
            g.setColour (juce::Colour (0xff0b0b0c)); g.fillRect (strip);
            const auto marks = session.markers();
            if (session.sections().isEmpty() && marks.isEmpty())
            {   // empty: say what it's for
                g.setFont (neo::caps (8.0f)); g.setColour (neo::textFaint);
                g.drawText ("SONG SECTIONS: PRESS M WHILE IT PLAYS TO DROP A MARKER, THEN CLICK BETWEEN TWO MARKERS TO NAME THE SECTION",
                            strip.reduced (8, 0), juce::Justification::centredLeft, true);
            }
            for (auto sec : session.sections())
            {
                const int x1 = view.x ((double) sec["start"]), x2 = view.x ((double) sec["end"]);
                auto block = juce::Rectangle<int> (x1, strip.getY() + 1, juce::jmax (2, x2 - x1 - 1), strip.getHeight() - 2).toFloat();
                const auto col = Session::sectionColour (sec["name"].toString());
                g.setColour (col.withAlpha (0.85f)); g.fillRoundedRectangle (block, 2.5f);
                g.setColour (juce::Colours::white); g.setFont (neo::caps (8.5f));
                const bool hasDir = sec["directions"].toString().isNotEmpty();
                const double gl = Session::sectionGainDb (sec);
                g.drawText (sec["name"].toString().toUpperCase() + (std::abs (gl) > 0.01 ? "  " + juce::String (gl > 0 ? "+" : "") + juce::String (gl, 0) + " DB" : juce::String())
                            + (hasDir ? "  *" : ""), block.reduced (5, 0).toNearestInt(), juce::Justification::centredLeft, true);
            }
            if (hoverSpan.getLength() > 0)
            {   // the span the mouse is over: click to name it
                const int x1 = view.x (hoverSpan.getStart()), x2 = view.x (hoverSpan.getEnd());
                g.setColour (juce::Colours::white.withAlpha (0.08f)); g.fillRect (x1, strip.getY(), x2 - x1, strip.getHeight());
            }
            for (auto m : marks)
            {   // the markers: a red line and a small flag; the picked one bright, with its time
                const float x = (float) view.x ((double) m["time"]);
                const bool sel = m["id"].toString() == view.selectedMarker;
                const auto col = sel ? juce::Colour (0xffff6a6e) : neo::red.withAlpha (0.9f);
                g.setColour (col);
                g.fillRect (x - (sel ? 1.0f : 0.5f), (float) loopH + 1, sel ? 2.0f : 1.2f, (float) getHeight() - loopH - 1);
                juce::Path flag;
                flag.addTriangle (x - 5.0f, (float) strip.getY(), x + 5.0f, (float) strip.getY(), x, (float) strip.getY() + 7.0f);
                g.fillPath (flag);
                if (sel)
                {
                    g.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 10.0f, juce::Font::plain)));
                    auto lbl = juce::Rectangle<float> (x + 4, (float) loopH + 1, 64, (float) (timeBottom() - loopH - 2));
                    g.setColour (juce::Colour (0xff0d0d0f)); g.fillRect (lbl.withWidth (62));
                    g.setColour (juce::Colour (0xffff9a9d));
                    g.drawText (timeString ((double) m["time"], true), lbl.toNearestInt(), juce::Justification::centredLeft);
                }
            }
            for (auto n : session.notes())
            {
                const float x = (float) view.x ((double) n["start"]);
                juce::Path flag;
                flag.addTriangle (x, (float) strip.getY(), x + 8.0f, (float) strip.getY() + 4.0f, x, (float) strip.getY() + 8.0f);
                g.setColour (neo::amber.withAlpha ((bool) n["done"] ? 0.35f : 1.0f));
                g.fillPath (flag);
                g.fillRect (x - 0.5f, (float) strip.getY(), 1.2f, (float) strip.getHeight());
            }
        }
        const int px = view.x (session.transport().getPosition().inSeconds());
        juce::Path tri; tri.addTriangle ((float) px - 6, (float) loopH + 1, (float) px + 7, (float) loopH + 1, (float) px + 0.5f, (float) loopH + 10);
        g.setColour (neo::teal); g.fillPath (tri);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        inStrip = e.y > timeBottom();
        if (inStrip)
        {   // a marker: pick it (and drag it); a note's flag: its menu; a span: named on the click
            const double t = view.t (e.x);
            grabbed = {};
            for (auto m : session.markers())
                if (std::abs (view.x ((double) m["time"]) - e.x) <= 5)
                {
                    grabbed = m;
                    view.selectedMarker = m["id"].toString();
                    session.edit().getUndoManager().beginNewTransaction ("Move marker");
                    if (auto* p = getParentComponent()) p->repaint();
                    repaint();
                    return;
                }
            for (auto n : session.notes())
                if (std::abs (view.x ((double) n["start"]) - e.x) <= 5) { inStrip = false; if (onNoteMenu) onNoteMenu (n); return; }
            view.selectedMarker = {};
            juce::ignoreUnused (t);
            return;
        }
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
        if (inStrip)
        {
            if (grabbed.isValid() && e.getDistanceFromDragStart() >= 2)
            {
                session.moveMarker (grabbed, snapBeat (view.t (e.x)));
                if (auto* p = getParentComponent()) p->repaint();
                repaint();
            }
            return;
        }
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
        if (inStrip)
        {
            inStrip = false;
            const bool wasMarker = grabbed.isValid();
            grabbed = {};
            repaint();
            if (wasMarker || e.getDistanceFromDragStart() >= 3) return;
            const double t = view.t (e.x);
            for (auto sec : session.sections())   // a named span: its menu (name, level, directions...)
                if (t >= (double) sec["start"] && t < (double) sec["end"]) { if (onSectionMenu) onSectionMenu (sec); return; }
            const auto span = session.spanAround (t);   // between two markers: name it
            if (onRangeMenu) onRangeMenu (span.first, span.second);
            return;
        }
        if (inLoop && e.getDistanceFromDragStart() < 3 && grab == whole) session.setLooping (! session.looping());   // click the loop: on or off
        if (auto* p = getParentComponent()) p->repaint();
        repaint();
    }
    std::function<void()> onLoopChanged;
private:
    Session& session;
    View& view;
    enum Grab { newRange, startEdge, endEdge, whole } grab = newRange;
    bool inLoop = false, inStrip = false;
    juce::ValueTree grabbed;               // the marker being dragged
    juce::Range<double> hoverSpan;         // the span under the mouse in the sections strip
    void mouseMove (const juce::MouseEvent& e) override
    {
        juce::Range<double> h;
        if (e.y > timeBottom())
        {
            bool onMarker = false;
            for (auto m : session.markers()) onMarker = onMarker || std::abs (view.x ((double) m["time"]) - e.x) <= 5;
            setMouseCursor (onMarker ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
            if (! onMarker) { const auto sp = session.spanAround (view.t (e.x)); h = { sp.first, sp.second }; }
        }
        else setMouseCursor (juce::MouseCursor::NormalCursor);
        if (h != hoverSpan) { hoverSpan = h; repaint(); }
    }
    void mouseExit (const juce::MouseEvent&) override { if (! hoverSpan.isEmpty()) { hoverSpan = {}; repaint(); } }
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
/** A folder's header: open or close it, its name and colour, how many tracks, mute, solo and its level. */
class FolderHeader : public juce::Component
{
public:
    explicit FolderHeader (te::FolderTrack& f) : folder (&f)
    {
        for (auto* b : { &mute, &solo }) { b->setClickingTogglesState (true); addAndMakeVisible (*b); }
        mute.setColour (juce::TextButton::textColourOnId, neo::amber);
        solo.setColour (juce::TextButton::textColourOnId, neo::cyan);
        mute.setTooltip ("Mute the folder"); solo.setTooltip ("Solo the folder");
        mute.onClick = [this] { folder->edit.getUndoManager().beginNewTransaction ("Mute folder"); Session::setFolderMute (*folder, mute.getToggleState()); if (onChanged) onChanged(); };
        solo.onClick = [this] { folder->edit.getUndoManager().beginNewTransaction ("Solo folder"); Session::setFolderSolo (*folder, solo.getToggleState()); if (onChanged) onChanged(); };
        volume.setSliderStyle (juce::Slider::LinearHorizontal);
        volume.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 18);
        volume.setRange (-60.0, 12.0, 0.1);
        volume.setSkewFactorFromMidPoint (-12.0);
        volume.setDoubleClickReturnValue (true, 0.0);
        volume.setTextValueSuffix (" dB");
        volume.setScrollWheelEnabled (false);
        volume.setTooltip ("The whole folder's level: every track in it moves together (double-click: 0 dB)");
        volume.onDragStart = [this] { folder->edit.getUndoManager().beginNewTransaction ("Folder level"); };
        volume.onValueChange = [this] { Session::setFolderVolumeDb (*folder, volume.getValue()); };
        addAndMakeVisible (volume);
        refresh();
    }
    te::FolderTrack& getFolder() { return *folder; }
    std::function<void()> onChanged, onToggle, onUngroup, onSelect;
    bool picked = false;   // its chain (the bus) is showing
    void refresh()
    {
        mute.setToggleState (folder->isMuted (false), juce::dontSendNotification);
        solo.setToggleState (folder->isSolo (false), juce::dontSendNotification);
        if (! volume.isMouseButtonDown()) volume.setValue (Session::folderVolumeDb (*folder), juce::dontSendNotification);
        volume.getProperties().set ("accent0", (juce::int64) folder->getColour().getARGB());
        repaint();
    }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (4.0f, 2.0f);
        const auto col = folder->getColour();
        g.setGradientFill (juce::ColourGradient (col.withAlpha (0.20f).overlaidWith (juce::Colour (0xff1c1c20)), r.getX(), r.getY(),
                                                 juce::Colour (0xff121214), r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (col.withAlpha (picked ? 1.0f : 0.6f)); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, picked ? 2.0f : 1.0f);
        // open / closed
        juce::Path tri;
        const auto c = arrowArea.toFloat().getCentre();
        if (Session::folderCollapsed (*folder)) tri.addTriangle (c.x - 3.0f, c.y - 5.0f, c.x - 3.0f, c.y + 5.0f, c.x + 4.0f, c.y);
        else tri.addTriangle (c.x - 5.0f, c.y - 3.0f, c.x + 5.0f, c.y - 3.0f, c.x, c.y + 4.0f);
        g.setColour (neo::text); g.fillPath (tri);
        g.setColour (col); g.setFont (neo::caps (12.0f));
        g.drawText (folder->getName().toUpperCase(), nameArea, juce::Justification::centredLeft, true);
        g.setColour (neo::textFaint); g.setFont (neo::caps (8.5f));
        const int n = folder->getAllSubTracks (false).size(), fx = Session::busChain (*folder).size();
        g.drawText (juce::String (n) + (n == 1 ? " TRACK" : " TRACKS") + (fx > 0 ? juce::String (" + BUS") : juce::String()),
                    nameArea.translated (0, 13), juce::Justification::centredLeft, true);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 6);
        arrowArea = r.removeFromLeft (16);
        r.removeFromLeft (4);
        auto right = r.removeFromRight (150);
        nameArea = r.withTrimmedBottom (r.getHeight() / 2 - 2).withY (r.getY() + 2);
        auto top = right.removeFromTop (16);
        solo.setBounds (top.removeFromRight (22).reduced (1, 0)); top.removeFromRight (3);
        mute.setBounds (top.removeFromRight (22).reduced (1, 0));
        right.removeFromTop (2);
        volume.setBounds (right.removeFromTop (16));
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu m;
            m.addItem (1, Session::folderCollapsed (*folder) ? "Open the bus" : "Close the bus");
            m.addItem (3, "Show the bus's chain");
            m.addItem (2, "Take the tracks out of their buses (their bus effects and levels stop)");
            juce::Component::SafePointer<FolderHeader> safe (this);
            m.showMenuAsync ({}, [safe] (int r)
            {
                if (safe == nullptr) return;
                if (r == 1 && safe->onToggle) safe->onToggle();
                if (r == 2 && safe->onUngroup) safe->onUngroup();
                if (r == 3 && safe->onSelect) safe->onSelect();
            });
            return;
        }
        // the arrow opens and closes it; anywhere else shows its chain (double-click opens and closes it too)
        if (arrowArea.expanded (6).contains (e.getPosition())) { if (onToggle) onToggle(); return; }
        if (onSelect) onSelect();
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! arrowArea.expanded (6).contains (e.getPosition()) && onToggle) onToggle();
    }
private:
    te::FolderTrack::Ptr folder;
    juce::TextButton mute { "M" }, solo { "S" };
    juce::Slider volume;
    juce::Rectangle<int> arrowArea, nameArea;
};

/** Headers on the left and lanes on the right, scrolling up and down together. */
class TracksArea : public juce::Component
{
public:
    static constexpr int headerW = 280;
    TracksArea (Session& s, View& v) : session (s), view (v), lanes (s, v) { addAndMakeVisible (lanes); }

    void rebuild()
    {
        headers.clear();
        folderHeaders.clear();
        view.layout (session);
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
            h->onMuteSolo = [this] { refresh(); };
            h->onSelect = [this] (te::AudioTrack& tr) { if (onSelectTrack) onSelectTrack (tr); };
            h->onPick = [this] (te::AudioTrack& tr, juce::ModifierKeys m) { pick (tr, m); };
            h->selectionNow = [this] { return view.selection; };
            h->onGroupMoved = [this] { for (auto* x : headers) if (x->picked) x->refresh(); };
            h->onRoleChanged = [this, h] (te::AudioTrack& tr)
            {
                const auto r = Session::role (tr);
                for (auto* p : h->others()) Session::setRole (*p, r);   // the picked tracks become the same type
                lanes.repaintClips();
                if (onSelectTrack) onSelectTrack (tr);
                if (! session.folders().isEmpty() && onTracksChanged) onTracksChanged();
            };
            addChildComponent (h);
        }
        for (auto* f : session.folders())
        {
            auto* fh = folderHeaders.add (new FolderHeader (*f));
            fh->onChanged = [this] { refresh(); };
            fh->onToggle = [this, fh]
            {
                Session::setFolderCollapsed (fh->getFolder(), ! Session::folderCollapsed (fh->getFolder()));
                relayout();
            };
            fh->onUngroup = [this] { if (onUngroup) onUngroup(); };
            fh->onSelect = [this, fh] { if (onSelectFolder) onSelectFolder (fh->getFolder()); };
            addChildComponent (fh);
        }
        markSelected (view.selectedTrack);
        lanes.rebuild();
        relayout();
    }
    /** Folders opened or closed: rows move, nothing is rebuilt. */
    void relayout()
    {
        view.layout (session);
        resized();
        lanes.resized();
        lanes.repaint();
        if (onLayoutChanged) onLayoutChanged();
    }
    void clear() { headers.clear(); folderHeaders.clear(); lanes.clear(); }
    void refresh()
    {
        for (auto* h : headers) { h->refresh(); h->repaint(); }
        for (auto* f : folderHeaders) f->refresh();
        lanes.resized(); lanes.repaintClips(); lanes.repaint();
    }
    int contentHeight() const { return view.totalH; }
    TrackHeader* headerFor (te::AudioTrack& t) { for (auto* h : headers) if (&h->getTrack() == &t) return h; return nullptr; }
    Lanes& getLanes() { return lanes; }
    std::function<void()> onTracksChanged, onLayoutChanged, onUngroup;
    std::function<void(te::AudioTrack&)> onSelectTrack;
    std::function<void(te::FolderTrack&)> onSelectFolder;
    void markFolder (te::FolderTrack* f) { for (auto* fh : folderHeaders) { fh->picked = &fh->getFolder() == f; fh->repaint(); } }
    void markSelected (te::AudioTrack* t)
    {
        for (auto* h : headers)
        {
            const bool s = &h->getTrack() == t, p = view.selection.size() > 1 && view.selection.contains (&h->getTrack());
            if (s != h->selected || p != h->picked) { h->selected = s; h->picked = p; h->repaint(); }
        }
    }
    /** A click on a track's header: just it; Shift: from the last one clicked to it; Option/Alt: add it or drop it. */
    void pick (te::AudioTrack& t, juce::ModifierKeys m)
    {
        auto order = session.tracks();
        if (m.isShiftDown() && view.anchor != nullptr && order.contains (view.anchor))
        {
            const int a = order.indexOf (view.anchor), b = order.indexOf (&t);
            view.selection.clear();
            for (int i = juce::jmin (a, b); i <= juce::jmax (a, b); ++i) view.selection.add (order[i]);
        }
        else if (m.isAltDown())
        {
            if (view.selection.isEmpty() && view.selectedTrack != nullptr) view.selection.add (view.selectedTrack);
            if (view.selection.contains (&t) && view.selection.size() > 1) view.selection.removeFirstMatchingValue (&t);
            else view.selection.addIfNotAlreadyThere (&t);
            view.anchor = &t;
        }
        else
        {
            view.selection.clearQuick();
            view.selection.add (&t);
            view.anchor = &t;
        }
        if (onSelectTrack) onSelectTrack (view.selection.contains (&t) ? t : *view.selection.getFirst());
    }

    void resized() override
    {
        for (auto* h : headers)
        {
            const auto* r = view.rowOf (&h->getTrack());
            h->setVisible (r != nullptr);
            if (r != nullptr) h->setBounds (0, r->y, headerW, r->h);
        }
        for (auto* f : folderHeaders)
        {
            const auto* r = view.rowOf (&f->getFolder());
            f->setVisible (r != nullptr);
            if (r != nullptr) f->setBounds (0, r->y, headerW, r->h);
        }
        lanes.setBounds (headerW, 0, juce::jmax (0, getWidth() - headerW), juce::jmax (getHeight(), contentHeight()));
    }

private:
    Session& session;
    View& view;
    Lanes lanes;
    juce::OwnedArray<TrackHeader> headers;
    juce::OwnedArray<FolderHeader> folderHeaders;
};

//==============================================================================
/** The SOUND lane, under the tracks: what the mix aims at. Three built-in sounds, or a reference song of the user's own
    (never part of the mix). All of it shows from the start: a song is a choice, not something that's missing. */
class ReferenceLane : public juce::Component, private juce::Timer
{
public:
    static constexpr int height = 92;
    ReferenceLane (Session& s, View& v, ReferencePlayer& p) : session (s), view (v), player (p)
    {
        addAndMakeVisible (choose); addAndMakeVisible (add); addAndMakeVisible (remove); addAndMakeVisible (suggest);
        for (int i = 0; i < 4; ++i)
        {
            auto& b = sounds[(size_t) i];
            b.getProperties().set ("redOn", true);
            b.getProperties().set ("ring", true);
            b.setTooltip (i < 3 ? juce::String (soundProfiles()[(size_t) i].words) + ". Built in: no reference song needed"
                                : juce::String ("Mix toward a song of your own: add it with + ADD SONG, or drop it on this lane"));
            b.onClick = [this, i]
            {
                if (i < 3) { if (onSound) onSound (i + 1); }
                else if (session.references().isEmpty()) { if (onAdd) onAdd(); }
                else if (onSound) onSound (0);
                refresh();
            };
            addAndMakeVisible (b);
        }
        suggest.setTooltip ("Not sure? See which built-in sound suits these stems, and ask Claude for reference songs like yours");
        suggest.onClick = [this] { if (onSuggest) onSuggest(); };
        choose.setTextWhenNothingSelected ("No reference song (optional)");
        choose.onChange = [this]
        {
            auto refs = session.references();
            const int i = choose.getSelectedItemIndex();
            const auto was = session.activeReference();
            if (juce::isPositiveAndBelow (i, refs.size())) { session.setActiveReference (refs[i]); refresh(); if (onChanged) onChanged (was); }
        };
        add.setTooltip ("Add a reference song (it's never part of the mix)");
        remove.setTooltip ("Remove this reference from the session");
        add.onClick = [this] { if (onAdd) onAdd(); };
        remove.onClick = [this]
        {
            auto f = session.activeReference();
            if (f == juce::File()) return;
            session.removeReference (f);
            refresh();
            if (onChanged) onChanged (f);
        };
        startTimerHz (4);
    }
    std::function<void()> onAdd, onSuggest;
    std::function<void (int)> onSound;            // 0 the reference song, 1 to 3 a sound
    std::function<void (juce::File)> onChanged;   // with the reference it was before
    bool listening = false;
    /** For the tests: which choice is lit (0 to 3: the last is MY REFERENCE; -1 none), and the lane's words. */
    int lit() const { for (int i = 0; i < 4; ++i) if (sounds[(size_t) i].getToggleState()) return i; return -1; }
    bool everythingShows() const { return add.isVisible() && suggest.isVisible() && sounds[0].isVisible() && sounds[3].isVisible(); }
    juce::String words() const
    {
        const int s = session.sound();
        if (s == 0) return "Add a song you'd like your mix to sound like (drop it here), or pick a built-in sound above: then no song is needed.";
        return juce::String (soundProfiles()[(size_t) (s - 1)].words) + ". Built in: no reference song needed."
               + (session.bestFit() == s && session.bestFitWhy().isNotEmpty() ? " Best fit: " + session.bestFitWhy() + "." : juce::String());
    }

    void refresh()
    {
        const int s = session.sound(), best = session.bestFit();
        const bool hasRef = ! session.references().isEmpty();
        for (int i = 0; i < 4; ++i)
        {
            auto& b = sounds[(size_t) i];
            b.setToggleState (i == 3 ? s == 0 && hasRef : s == i + 1, juce::dontSendNotification);
        }
        if (best != shownBest) { shownBest = best; resized(); }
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
        g.setFont (neo::caps (9.5f)); g.setColour (listening ? neo::magenta : neo::amber);
        g.drawText (listening ? "HEARING THE REFERENCE" : "SOUND TO MIX TOWARD", left.reduced (16, 4).removeFromTop (14), juce::Justification::centredLeft);
        if (listening && std::abs (player.getMatchDb (ReferencePlayer::reference)) > 0.05)
            g.drawText ("MATCHED " + juce::String (player.getMatchDb (ReferencePlayer::reference), 1) + " DB", left.reduced (16, 4).removeFromTop (14), juce::Justification::centredRight);
        if (! bestTag.isEmpty())
        {
            g.setColour (neo::amber.withAlpha (0.16f)); g.fillRoundedRectangle (bestTag.toFloat(), 3.0f);
            g.setFont (neo::caps (8.5f)); g.setColour (neo::amber);
            g.drawText ("BEST FIT", bestTag, juce::Justification::centred);
        }
        // the reference's waveform along the timeline, from 0:00 like the stems; or a line about the sound picked
        auto lane = r.withTrimmedTop (buttonsBottom).reduced (0, 4);
        g.saveState();
        g.reduceClipRegion (lane);
        if ((session.sound() == 0 || listening) && thumb != nullptr && thumb->getTotalLength() > 0)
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
            g.setColour (neo::textDim); g.setFont (neo::font (12.5f));
            g.drawFittedText (words(), lane.reduced (12, 0), juce::Justification::centredLeft, 2);
        }
        g.restoreState();
    }
    void resized() override
    {
        auto all = getLocalBounds();
        auto left = all.removeFromLeft (TracksArea::headerW).reduced (12, 6);
        left.removeFromTop (16);
        auto row = left.removeFromTop (26);
        suggest.setBounds (row.removeFromLeft ((row.getWidth() - 4) / 2)); row.removeFromLeft (4);
        add.setBounds (row);
        left.removeFromTop (4);
        row = left.removeFromTop (26);
        remove.setBounds (row.removeFromRight (26)); row.removeFromRight (4);
        choose.setBounds (row);
        // the four choices, always in view (they don't scroll with the timeline)
        auto top = all.removeFromTop (buttonsBottom).reduced (10, 0).withTrimmedTop (8);
        const bool small = top.getWidth() < 620;   // a small window: one-word names, and the best fit is said in the line below
        const int tagW = session.bestFit() > 0 && ! small ? 62 : 0;
        const int w = juce::jlimit (40, 170, (top.getWidth() - tagW - 3 * 6) / 4);
        for (int i = 0; i < 4; ++i) sounds[(size_t) i].setButtonText (nameOf (i, small));
        bestTag = {};
        for (int i = 0; i < 4; ++i)
        {
            sounds[(size_t) i].setBounds (top.removeFromLeft (w));
            if (tagW > 0 && i == session.bestFit() - 1) bestTag = top.removeFromLeft (tagW).reduced (4, 5);
            top.removeFromLeft (6);
        }
    }

private:
    void updateThumb()
    {
        auto f = session.activeReference();
        if (f == thumbFile) return;
        thumbFile = f;
        thumb.reset();
        if (f.existsAsFile())
            thumb = std::make_unique<te::SmartThumbnail> (session.edit().engine, te::AudioFile (session.edit().engine, f), *this, nullptr);   // no Edit: a session swap (open, version, recovery) mustn't leave it pointing at a closed one
    }
    void timerCallback() override { if (thumb != nullptr && ! thumb->isFullyLoaded()) repaint(); }

    Session& session;
    View& view;
    ReferencePlayer& player;
    juce::ComboBox choose;
    static constexpr int buttonsBottom = 36;
    static juce::String nameOf (int i, bool small)
    {
        if (i == 3) return small ? "REFERENCE" : "MY REFERENCE";
        const auto n = juce::String (soundProfiles()[(size_t) i].name).toUpperCase();
        return small ? n.fromLastOccurrenceOf (" ", false, false) : n;
    }
    juce::TextButton add { "+ ADD SONG" }, remove { "X" }, suggest { "SUGGEST" };
    std::array<juce::TextButton, 4> sounds;
    juce::Rectangle<int> bestTag;
    int shownBest = 0;
    std::unique_ptr<te::SmartThumbnail> thumb;
    juce::File thumbFile, shownActive;
    juce::Array<juce::File> shownRefs;
};

//==============================================================================
/** While MIX, REFINE or MASTER works: a see-through window over everything, with what it's doing, a moving
    picture and STOP. Stopping leaves what's done so far, so the user can change something before going on. */
class WorkingOverlay : public juce::Component, private juce::Timer
{
public:
    explicit WorkingOverlay (AutoMix& a) : autoMix (a)
    {
        addAndMakeVisible (stopBtn);
        stopBtn.getProperties().set ("primary", true);
        stopBtn.setTooltip ("Stop here: nothing more is done (what's done stays, and undo takes it back). "
                            "Make your changes, then REFINE (or MASTER) to carry on.");
        stopBtn.onClick = [this] { autoMix.stop(); if (onStopped) onStopped(); };
        setInterceptsMouseClicks (true, true);
        setWantsKeyboardFocus (true);
    }
    std::function<void()> onStopped;
    void showNow (bool on)
    {
        if (on == isVisible()) return;
        setVisible (on);
        if (on) { toFront (true); startTimerHz (30); } else stopTimer();
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.58f));
        auto card = cardArea().toFloat();
        juce::Path p; p.addRoundedRectangle (card, 14.0f);
        juce::DropShadow (juce::Colours::black.withAlpha (0.8f), 30, {}).drawForPath (g, p);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xf01c1c20), card.getX(), card.getY(), juce::Colour (0xf00e0e10), card.getX(), card.getBottom(), false));
        g.fillPath (p);
        g.setColour (neo::red.withAlpha (0.6f)); g.strokePath (p, juce::PathStrokeType (1.2f));

        // the moving picture: a turning red ring round a living waveform
        auto ring = card.withHeight (150.0f).withSizeKeepingCentre (120.0f, 120.0f).translated (0, 18.0f);
        const auto c = ring.getCentre();
        const float rad = ring.getWidth() * 0.5f;
        g.setColour (juce::Colour (0xff26262b)); g.drawEllipse (ring.reduced (4.0f), 5.0f);
        juce::Path arc;
        const float a0 = phase * 2.4f;
        arc.addCentredArc (c.x, c.y, rad - 4.0f, rad - 4.0f, 0.0f, a0, a0 + juce::MathConstants<float>::pi * 1.2f, true);
        juce::DropShadow (neo::red.withAlpha (0.8f), 10, {}).drawForPath (g, arc);
        g.setColour (neo::teal); g.strokePath (arc, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        for (int i = 0; i < 9; ++i)
        {
            const float x = c.x - 40.0f + i * 10.0f;
            const float h = 8.0f + 26.0f * std::abs (std::sin (phase * 3.0f + i * 0.7f)) * (1.0f - std::abs (i - 4) / 6.0f);
            g.setColour (neo::red.withAlpha (0.55f + 0.45f * (h / 34.0f)));
            g.fillRoundedRectangle (x - 3.0f, c.y - h * 0.5f, 6.0f, h, 3.0f);
        }

        auto text = card.withTrimmedTop (170.0f).reduced (28.0f, 0).toNearestInt();
        const auto kind = autoMix.kind();
        g.setFont (neo::caps (20.0f)); g.setColour (neo::text);
        g.drawText (kind == "refine" ? "REFINING" : kind == "master" ? "MASTERING" : "MIXING", text.removeFromTop (30), juce::Justification::centred);
        g.setFont (neo::caps (9.5f)); g.setColour (neo::textFaint);
        const int pass = autoMix.passNow();
        g.drawText (kind == "master" ? juce::String ("LOUDNESS, TONE, PEAKS") : pass > 0 ? "PASS " + juce::String (pass) + " OF UP TO 6" : juce::String ("GETTING READY"),
                    text.removeFromTop (18), juce::Justification::centred);
        text.removeFromTop (8);
        g.setFont (neo::font (13.0f)); g.setColour (neo::textDim);
        g.drawFittedText (autoMix.doing(), text.removeFromTop (36), juce::Justification::centred, 2);
        text.removeFromTop (8);
        auto bar = text.removeFromTop (8).toFloat();
        g.setColour (juce::Colour (0xff26262b)); g.fillRoundedRectangle (bar, 4.0f);
        g.setColour (neo::red); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * (float) juce::jlimit (0.0, 1.0, autoMix.progress())), 4.0f);
        text.removeFromTop (6);
        g.setFont (neo::font (11.0f)); g.setColour (neo::textFaint);
        g.drawFittedText ("STOP halts it after the step it's on. What's done stays (undo takes it back); change anything, then "
                          + juce::String (kind == "master" ? "MASTER again." : "REFINE to carry on: it keeps your changes."),
                          text.removeFromTop (32), juce::Justification::centred, 2);
    }
    void resized() override
    {
        auto card = cardArea();
        stopBtn.setBounds (card.removeFromBottom (64).withSizeKeepingCentre (150, 36));
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::escapeKey) { stopBtn.triggerClick(); return true; }
        return true;   // nothing else while it works
    }
private:
    AutoMix& autoMix;
    juce::TextButton stopBtn { "STOP" };
    float phase = 0;
    juce::Rectangle<int> cardArea() const { return getLocalBounds().withSizeKeepingCentre (440, 440); }
    void timerCallback() override { phase += 0.06f; repaint (cardArea()); }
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
                public juce::MenuBarModel,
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
        session.onEditAboutToChange = [this] { ++songSeq; autoMix.cancel(); detach(); };
        autoMix.holdForReview = [] { return ClaudeApi::on(); };
        addAndMakeVisible (stageBar);
        control.onStage = [this] (const juce::String& c, const juce::var& a) { return autoMix.command (c, a); };
        autoMix.onProgress = [this]
        {
            needsRefresh = true; stageBar.refresh(); if (working.isVisible()) working.repaint();
            const bool running = autoMix.isRunning();
            if (wasRunning && ! running) revealWhatWasMade();
            wasRunning = running;
        };

        for (auto* b : std::initializer_list<juce::Button*> { &audioBtn, &toStartBtn, &stopBtn, &playBtn, &loopBtn, &snapBtn, &addBtn, &undoBtn, &redoBtn })
            addAndMakeVisible (*b);
        logo = juce::ImageCache::getFromMemory (CrucibleAssets::cruciblelogo_png, CrucibleAssets::cruciblelogo_pngSize);
        logoC = juce::ImageCache::getFromMemory (CrucibleAssets::cruciblec_png, CrucibleAssets::cruciblec_pngSize);
        logoWord = juce::ImageCache::getFromMemory (CrucibleAssets::crucibleword_png, CrucibleAssets::crucibleword_pngSize);
        stopBtn.onClick = [this] { startedByHold = false; session.transport().stop (false, false); repaintAll(); };
        undoBtn.onClick = [this] { session.undo(); needsRefresh = true; updateUndo(); };
        redoBtn.onClick = [this] { session.redo(); needsRefresh = true; updateUndo(); };
        loopBtn.onClick = [this] { toggleLoop(); };
        stopBtn.setTooltip ("Stop");
        loopBtn.setTooltip ("Loop (L). Drag along the top of the ruler to set where.");
        addChildComponent (updateLamp);
        updateLamp.onShown = [this] { resized(); repaint(); };
        stageBar.onVersions = [this] { showVersions(); };
        stageBar.onExport = [this] { stageBar.setPage ("master"); };
        stageBar.onPage = [this] (const juce::String& p) { showMasterPage (p == "master"); };
        addChildComponent (masterPage);
        masterPage.onBack = [this] { stageBar.setPage ("turn"); };
        masterPage.onMaster = [this] { startMaster(); };
        masterPage.onExportStarted = [this] { working.showNow (true); stageBar.refresh(); };
        stageBar.onReview = [this] { askForReview(); };
        stageBar.onSave = [this] { saveSession (false); };
        stageBar.onStarted = [this] (const juce::String&) { working.showNow (true); };
        addChildComponent (working);
        working.onStopped = [this] { working.showNow (false); needsRefresh = true; stageBar.refresh(); repaintAll(); };
        meters.statusText = [this] { return footerStatus(); };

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
        area.onSelectFolder = [this] (te::FolderTrack& f) { selectFolder (&f); };
        addAndMakeVisible (side);
        addAndMakeVisible (refLane);
        chainPanel.setFooter (&spectrum, SpectrumView::height);   // the spectrum stays put under the chain
        for (auto* p : { &side.getChanges(), &masterPage.getChanges() })   // the CHANGES tab, and the same on the mastering page
        {
            p->previewPlayer = &previewPlayer;
            p->onPlayPreview = [this] (const juce::File& f)
            {   // the song stops while a preview plays
                if (session.transport().isPlaying()) session.transport().stop (false, false);
                if (! previewPlayer.play (f)) showActivity ("That preview couldn't be played on this computer", false);
                repaintAll();
            };
            p->currentVocals = [this] { return juce::String (AutoMix::vocalPlacements()[(size_t) autoMix.vocalPlacement()].name); };
            p->onSendReview = [this] { askToSendReview(); };
            p->onUseVocals = [this] (const juce::String& v)
            {
                const int i = AutoMix::vocalPlacementByName (v);
                if (i < 0 || autoMix.isRunning()) return;
                menuItemSelected (420 + i, 0);
                for (auto* q : { &side.getChanges(), &masterPage.getChanges() }) q->previewChanged();
            };
            p->onUseSound = [this] (int i) { pickSound (i); };
            p->onDecide = [this] (const juce::String& cmd, const juce::String& id)
            {
                try { control.run (cmd, obj ({ { "change", id } })); } catch (const std::exception&) {}
                needsRefresh = true;
                side.refreshChanges();
            };
        }
        previewPlayer.onChange = [this] { side.getChanges().previewChanged(); masterPage.getChanges().previewChanged(); };
        side.onRefreshed = [this] (int n) { masterPage.refreshChanges (n); };
        session.onChangesChanged = [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<DawView> (this)] { if (safe) safe->side.refreshChanges(); }); };
        refLane.onAdd = [this] { browseReferences(); };
        refLane.onSuggest = [this] { askForSuggestions(); };
        refLane.onChanged = [this] (juce::File was) { referenceChanged (was); };
        refLane.onSound = [this] (int i) { pickSound (i); };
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
        addAndMakeVisible (foldersBtn);
        foldersBtn.setTooltip ("Group the tracks into buses by instrument (drums, bass, guitars, keys and synths, vocals, FX): each sums its "
                               "tracks through its own chain, with its own level, mute and solo. Click a bus to see its chain. Click BUS again to list the tracks on their own: only the view changes, the buses still work, so the mix sounds the same.");
        foldersBtn.onClick = [this] { toggleBuses(); };
        area.onLayoutChanged = [this] { layoutArea(); };
        area.onUngroup = [this] { if (! session.folders().isEmpty()) toggleFolders(); };
        view.onHighlightMenu = [this] (te::AudioTrack* t, double a, double b) { highlightMenu (t, a, b); };
        view.showEffect = [this] (te::AudioTrack* t, CDEffect* fx) { side.show (false); selectTrack (t); chainPanel.reveal (fx); };   // the CHAIN tab, that track, that card
        ruler.onRangeMenu = [this] (double a, double b) { spanMenu (a, b); };
        ruler.onSectionMenu = [this] (juce::ValueTree v) { sectionMenu (v); };
        ruler.onNoteMenu = [this] (juce::ValueTree v) { noteMenu (v); };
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
    static constexpr int headerH = 74, stemsBarH = 46;

    void paint (juce::Graphics& g) override
    {
        neo::fillBackground (g, getLocalBounds().toFloat());
        auto top = getLocalBounds().removeFromTop (headerH).withTrimmedLeft (logoColW).toFloat();
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c1c1f), 0, 0, juce::Colour (0xff0e0e10), 0, top.getBottom(), false));
        g.fillRect (top);
        g.setColour (juce::Colours::black); g.drawHorizontalLine (headerH - 1, (float) logoColW, (float) getWidth());
        g.setColour (juce::Colours::white.withAlpha (0.04f)); g.drawHorizontalLine (0, 0, (float) getWidth());

        // the logo, across both rows of the header, and who made it (click: the Projects screen). The C swells
        // and glows with the low end of what you hear.
        {
            auto col = juce::Rectangle<float> (0, 0, (float) logoColW, (float) (headerH + StageBar::height));
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c1c1f), 0, 0, juce::Colour (0xff0e0e10), 0, col.getBottom(), false));
            g.fillRect (col);
            g.setColour (juce::Colours::black); g.drawVerticalLine (logoColW - 1, 0, col.getBottom());
            g.drawHorizontalLine (headerH + StageBar::height - 1, 0, col.getRight());
        }
        if (logoC.isValid() && logoWord.isValid())
        {
            auto lr = logoArea.toFloat();
            const float ch = juce::jmin (70.0f, lr.getHeight() - 20.0f), cw = ch * (float) logoC.getWidth() / (float) logoC.getHeight();
            auto cBox = juce::Rectangle<float> (lr.getX(), lr.getCentreY() - ch / 2, cw, ch);
            const float swell = 1.0f + 0.08f * bassPump;
            if (bassPump > 0.02f)
            {   // the glow behind it
                juce::ColourGradient glow (neo::red.withAlpha (0.45f * bassPump), cBox.getCentreX(), cBox.getCentreY(),
                                           neo::red.withAlpha (0.0f), cBox.getCentreX() + ch * 0.75f, cBox.getCentreY(), true);
                g.setGradientFill (glow);
                g.fillEllipse (cBox.withSizeKeepingCentre (ch * 1.5f, ch * 1.5f));
            }
            g.setOpacity (1.0f);
            g.drawImage (logoC, cBox.withSizeKeepingCentre (cw * swell, ch * swell), juce::RectanglePlacement::centred);
            const float aspect = (float) logoWord.getWidth() / (float) logoWord.getHeight();
            const float wh = juce::jmin (ch * 0.32f, (lr.getRight() - cBox.getRight() - 14.0f) / aspect), ww = wh * aspect;
            auto words = juce::Rectangle<float> (cBox.getRight() + 14.0f, cBox.getCentreY() - wh * 0.85f, juce::jmin (ww, lr.getRight() - cBox.getRight() - 14.0f), wh);
            g.drawImage (logoWord, words, juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yMid);
            g.setFont (neo::caps (juce::jmin (9.5f, ww / 21.0f))); g.setColour (neo::textFaint);
            g.drawText ("BY CASTLE DANGER MUSIC COMPANY", juce::Rectangle<float> (words.getX() + 1, words.getBottom() + 9, lr.getRight() - words.getX(), 14).toNearestInt(),
                        juce::Justification::topLeft, true);
            byline = juce::Rectangle<float> (words.getX() + 1, words.getBottom() + 7, juce::jmin (170.0f, lr.getRight() - words.getX()), 18).toNearestInt();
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
            const bool asked = session.edit().state.getProperty ("cdReviewRequest").toString().isNotEmpty();
            const bool askedSongs = (bool) session.edit().state.getProperty ("cdSuggestRequest", false);
            g.drawText (busy ? activity.toUpperCase() : apiBusy ? juce::String ("CLAUDE IS WORKING") : asked ? "REVIEW ASKED FOR" : askedSongs ? "SONGS ASKED FOR" : (aiShown ? "CONNECTED" : "NOT CONNECTED"), in.withTrimmedTop (2), juce::Justification::topLeft, true);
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
            g.drawText ("STEMS" + (n > 0 ? "  " + juce::String (n) : juce::String()), bar.reduced (12, 0).removeFromTop (17), juce::Justification::bottomLeft);
            if (view.selection.size() > 1)
            {
                g.setColour (neo::text);
                g.drawText (juce::String (view.selection.size()) + " PICKED (ESC TO CLEAR)", bar.reduced (12, 0).removeFromTop (17), juce::Justification::bottomRight);
            }
        }

        if (session.tracks().isEmpty()) drawDropHint (g);
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        if (! dropping) return;
        auto r = dropOnRef ? refLane.getBounds().toFloat().reduced (4)
                           : getLocalBounds().withTrimmedTop (headerH + StageBar::height).toFloat().reduced (10);
        g.setColour (neo::teal.withAlpha (0.08f)); g.fillRoundedRectangle (r, 12.0f);
        juce::Path p; p.addRoundedRectangle (r, 12.0f);
        juce::Path d; const float dash[] { 10.0f, 7.0f };
        juce::PathStrokeType (2.0f).createDashedStroke (d, p, dash, 2);
        g.setColour (neo::teal); g.fillPath (d);
        g.setFont (neo::caps (16.0f));
        g.drawText (dropOnRef ? juce::String ("DROP TO ADD AS A REFERENCE") : dropLane != nullptr ? "DROP ON " + dropLane->getName().toUpperCase() : "DROP TO ADD AS NEW TRACKS",
                    dropOnRef ? r.toNearestInt() : r.toNearestInt().removeFromBottom (60), juce::Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        // the logo's column runs down both rows of the header; the transport row and the steps sit beside it
        logoColW = getWidth() >= 1500 ? 340 : 300;
        logoArea = juce::Rectangle<int> (0, 0, logoColW, headerH + StageBar::height).reduced (20, 8);
        auto head = r.removeFromTop (headerH + StageBar::height);
        head.removeFromLeft (logoColW);
        auto top = head.removeFromTop (headerH).reduced (14, 9);
        stageBar.setBounds (head);
        working.setBounds (getLocalBounds());
        const int cy = top.getCentreY();
        auto centred = [cy] (juce::Rectangle<int> a, int h) { return a.withHeight (h).withY (cy - h / 2); };

        undoBtn.setBounds (centred (top.removeFromLeft (36), 32)); top.removeFromLeft (4);
        redoBtn.setBounds (centred (top.removeFromLeft (36), 32)); top.removeFromLeft (10);
        top.removeFromLeft (12);
        aiArea = centred (top.removeFromRight (148), 50);
        top.removeFromRight (10);
        const bool roomForMeter = top.getWidth() >= 178 + 14 + 170 + 6 + 62 + 6 + 84 + 6 + 62 + 14 + 156 + 10 + 150;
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

        masterPage.setBounds (r.withTrimmedBottom (MeterBar::height));
        if (masterPage.isVisible())
        {   // the footer runs the whole width under the mastering page
            auto full = r;
            meters.setBounds (full.removeFromBottom (MeterBar::height));
            side.setBounds (r.removeFromRight (SidePanel::width).withTrimmedBottom (MeterBar::height));
            r.removeFromBottom (MeterBar::height);
        }
        else
        {
            side.setBounds (r.removeFromRight (SidePanel::width));
            meters.setBounds (r.removeFromBottom (MeterBar::height));
        }
        {   // the footer's right end: zoom (snap and the audio settings are in the Transport menu)
            auto f = meters.getBounds().reduced (12, 11);
            zoom.setBounds (f.removeFromRight (96));
            snapBtn.setVisible (false); audioBtn.setVisible (false);
            meters.reserveRight = 96 + 24;
            if (updateLamp.isVisible())
            {   // a newer build on the site: "Update available", left of the zoom, a link to the download
                f.removeFromRight (14);
                updateLamp.setBounds (f.removeFromRight (UpdateLamp::width).withSizeKeepingCentre (UpdateLamp::width, 22));
                updateLamp.toFront (false);
                meters.reserveRight += UpdateLamp::width + 14;
            }
        }
        hbar.setBounds (r.removeFromBottom (14).withTrimmedLeft (TracksArea::headerW));
        refLane.setBounds (r.removeFromBottom (ReferenceLane::height));
        auto stems = r.removeFromTop (stemsBarH);
        ruler.setBounds (stems.withTrimmedLeft (TracksArea::headerW));
        {   // the stems bar: the master's chain, and add stems
            auto sb = stems.withWidth (TracksArea::headerW).reduced (8, 0).withTrimmedTop (19).withTrimmedBottom (4);
            const int w = (sb.getWidth() - 10) / 3;
            foldersBtn.setBounds (sb.removeFromLeft (w)); sb.removeFromLeft (5);
            masterBtn.setBounds (sb.removeFromLeft (w)); sb.removeFromLeft (5);
            addBtn.setBounds (sb);
        }
        viewport.setBounds (r);
        layoutArea();
    }

    //==============================================================================
    bool isInterestedInFileDrag (const juce::StringArray& files) override { return ! audioFilesIn (files).isEmpty(); }
    void fileDragEnter (const juce::StringArray&, int x, int y) override { dropping = true; fileDragMove ({}, x, y); }
    void fileDragMove (const juce::StringArray&, int x, int y) override
    {
        const bool onRef = refLane.getBounds().contains (x, y);
        auto* t = onRef ? nullptr : laneTrackAt ({ x, y });
        if (t != dropLane || ! dropping || onRef != dropOnRef) { dropLane = t; dropOnRef = onRef; dropping = true; repaint(); }
    }
    void fileDragExit (const juce::StringArray&) override { dropping = false; dropOnRef = false; dropLane = nullptr; repaint(); }
    void filesDropped (const juce::StringArray& paths, int x, int y) override
    {
        dropping = false;
        auto files = audioFilesIn (paths);
        if (std::exchange (dropOnRef, false) || refLane.getBounds().contains (x, y))
        {   // onto the REFERENCE lane: reference songs (any format, MP3 too); the last one dropped is the one heard
            const auto was = session.activeReference();
            for (auto& f : files) session.addReference (f);
            refLane.refresh();
            referenceChanged (was);
            repaint();
            return;
        }
        juce::StringArray lossy;
        for (int i = files.size(); --i >= 0;) if (! isLosslessFile (files[i])) { lossy.insert (0, files[i].getFileName()); files.remove (i); }
        if (! lossy.isEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Lossless stems only",
                juce::String (losslessNote) + "\n\nLeft out: " + lossy.joinIntoString (", ")
                + "\n\n(A reference song can be an MP3: add it in the SOUND lane.)");
        auto* t = laneTrackAt ({ x, y });
        dropLane = nullptr;
        if (files.isEmpty()) { repaint(); return; }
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
        if (autoMix.isRunning()) return true;   // working: the keys wait (STOP is on the working window)
        if (k == juce::KeyPress::spaceKey) { togglePlay(); return true; }
        if (k == juce::KeyPress::escapeKey && (view.hasHighlight() || view.selection.size() > 1))
        {
            view.hlTrack = nullptr;
            if (view.selectedTrack != nullptr) { view.selection.clearQuick(); view.selection.add (view.selectedTrack); }
            area.markSelected (view.selectedTrack);
            repaintAll();
            return true;
        }
        if (k.getModifiers().isCommandDown() == false)
        {
            const auto c = juce::CharacterFunctions::toUpperCase (k.getTextCharacter());
            if (c == 'B' || c == 'R')
            {   // held keys repeat: only the first press counts
                if (heldKey == 0) holdStart (c == 'B' ? ReferencePlayer::before : ReferencePlayer::reference, k.getKeyCode());
                return true;
            }
        }
        if (! k.getModifiers().isCommandDown() && markerKey (k)) return true;
        if (k == juce::KeyPress::homeKey || k == juce::KeyPress::returnKey) { session.transport().setPosition (0s); repaintAll(); return true; }
        // fine tuning the picked tracks: Up/Down the level (0.5 dB, Shift 0.1), Option/Alt + Left/Right the pan (5%, Shift 1%)
        if (! k.getModifiers().isCommandDown() && nudgeLevelOrPan (k)) return true;
        if (k == juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 0)) { saveSession (false); return true; }
        if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { session.undo(); needsRefresh = true; return true; }
        if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)
            || k == juce::KeyPress ('y', juce::ModifierKeys::commandModifier, 0)) { session.redo(); needsRefresh = true; return true; }
        if (k == juce::KeyPress ('o', juce::ModifierKeys::commandModifier, 0)) { openSession(); return true; }
        if (k == juce::KeyPress ('n', juce::ModifierKeys::commandModifier, 0)) { newSession(); return true; }
        if (k == juce::KeyPress ('e', juce::ModifierKeys::commandModifier, 0)) { stageBar.setPage ("master"); return true; }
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
    StageBar& getStageBar() { return stageBar; }
    static inline bool revealFiles = true;   // a finished MASTER or export opens its folder (off in the tests)
    juce::Rectangle<int> referenceLaneBounds() const { return refLane.getBounds(); }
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
    /** Up/Down: the picked tracks' level by 0.5 dB (Shift: 0.1). Option/Alt + Left/Right: their pan by 5% (Shift: 1%). */
    bool nudgeLevelOrPan (const juce::KeyPress& k)
    {
        const int code = k.getKeyCode();
        const bool fine = k.getModifiers().isShiftDown(), alt = k.getModifiers().isAltDown();
        const bool level = ! alt && (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey);
        const bool panKey = alt && (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey);
        if (! level && ! panKey) return false;
        juce::Array<te::AudioTrack*> tracks;
        for (auto* t : view.selection) tracks.addIfNotAlreadyThere (t);
        if (tracks.isEmpty() && view.selectedTrack != nullptr) tracks.add (view.selectedTrack);
        if (tracks.isEmpty()) { showActivity ("Pick a track first: Up/Down nudges its level, Option/Alt + Left/Right its pan", false); return true; }
        session.edit().getUndoManager().beginNewTransaction (level ? "Level" : "Pan");
        juce::String said;
        for (auto* t : tracks)
        {
            if (level)
            {
                const double v = juce::jlimit (-60.0, 6.0, Session::volumeDb (*t) + (code == juce::KeyPress::upKey ? 1.0 : -1.0) * (fine ? 0.1 : 0.5));
                Session::setVolumeDb (*t, v);
                said = t->getName() + "  " + juce::String (v, 1) + " dB";
            }
            else
            {
                const double p = juce::jlimit (-1.0, 1.0, Session::pan (*t) + (code == juce::KeyPress::rightKey ? 1.0 : -1.0) * (fine ? 0.01 : 0.05));
                Session::setPan (*t, p);
                const int pc = juce::roundToInt (p * 100.0);
                said = t->getName() + "  pan " + (pc == 0 ? juce::String ("centre") : juce::String (std::abs (pc)) + (pc < 0 ? "% left" : "% right"));
            }
        }
        if (tracks.size() > 1) said = juce::String (tracks.size()) + " tracks: " + (level ? "level " : "pan ") + "moved together (" + said + ")";
        showActivity (said, true);
        needsRefresh = true;
        repaintAll();
        return true;
    }
    void showActivity (const juce::String& what, bool ok)
    {
        activity = what; activityOk = ok;
        activityUntil = juce::Time::getMillisecondCounter() + 4000;
        needsRefresh = true;
        repaint();
    }

    // for the tests and the snapshot
    SidePanel& getSide() { return side; }
    CompareOutput& getOutput() { return refPlayer.output(); }
    UpdateLamp& getUpdateLamp() { return updateLamp; }
    DawControl& getControl() { return control; }
    juce::String roundGapsText() const { juce::StringArray t; for (auto g : roundGaps) t.add (juce::String (g, 2)); return t.joinIntoString (", "); }
    void reviewTheMaster() { apiReview ("after_master"); }
    bool inReviewRounds() const { return apiLoop || apiRound > 0; }
    bool claudeIsAnswering() const { return apiBusy || mixReview; }
    TracksArea& getArea() { return area; }
    void testToggleFolders() { toggleFolders(); }
    void testToggleBuses() { toggleBuses(); }
    bool testBusesShown() { return busesShown(); }
    Session& getSession() { return session; }
    View& getView() { return view; }
    juce::Viewport& tracksViewport() { return viewport; }
    void selectTrack (te::AudioTrack* t)
    {
        if (t != nullptr && ! view.selection.contains (t)) { view.selection.clearQuick(); view.selection.add (t); view.anchor = t; }
        view.selectedTrack = t;
        repaint (0, headerH + StageBar::height, TracksArea::headerW, stemsBarH);
        area.markSelected (t);
        area.markFolder (nullptr);
        chainPanel.showTrack (t);
        masterBtn.setToggleState (false, juce::dontSendNotification);
    }
    /** A folder's own chain (its bus) in the side panel. */
    void selectFolder (te::FolderTrack* f)
    {
        view.selectedTrack = nullptr;
        area.markSelected (nullptr);
        area.markFolder (f);
        side.show (false);
        chainPanel.showFolder (f);
        masterBtn.setToggleState (false, juce::dontSendNotification);
    }
    void selectMaster()
    {
        view.selectedTrack = nullptr;
        area.markSelected (nullptr);
        area.markFolder (nullptr);
        side.show (false);
        chainPanel.showMaster (session);
        masterBtn.setToggleState (true, juce::dontSendNotification);
    }
    void rebuild()
    {
        // the list stays where it was scrolled (adding an effect rebuilds everything, and that used to jump to the top)
        const auto keepScroll = viewport.getViewPosition();
        auto all = session.tracks();
        for (int i = view.selection.size(); --i >= 0;) if (! all.contains (view.selection[i])) view.selection.remove (i);
        if (! all.contains (view.anchor)) view.anchor = nullptr;
        if (! all.contains (view.hlTrack)) view.hlTrack = nullptr;
        foldersBtn.setToggleState (busesShown(), juce::dontSendNotification);
        area.rebuild();
        if (chainPanel.showingMaster()) chainPanel.showMaster (session);
        else if (chainPanel.getFolder() != nullptr && session.folders().contains (chainPanel.getFolder())) selectFolder (chainPanel.getFolder());
        else
        {
            if (! all.contains (view.selectedTrack)) view.selectedTrack = all.isEmpty() ? nullptr : all[0];
            selectTrack (view.selectedTrack);
        }
        side.setVisible (! all.isEmpty());
        refLane.refresh();
        findBestSound();
        side.refreshChanges();
        viewport.setVisible (! session.tracks().isEmpty());   // empty: the drop hint shows instead
        layoutArea();
        viewport.setViewPosition (keepScroll);   // (clamped to what's there now)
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
        view.selection.clear(); view.anchor = nullptr; view.hlTrack = nullptr;
        holdEnd (-1);
        chainPanel.release();
        masterPage.release();   // its cards held the old Edit's master effects (the build 84 crash)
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
        stageBar.pageForStage();   // a session opens on MIX, or YOUR TURN once it's mixed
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
        working.showNow (autoMix.isRunning());   // also when Claude started it
        if (++undoTick % 10 == 0) updateUndo();
        autosaveTick();
        refPlayer.follow (session.transport().isPlaying(), session.transport().getPosition().inSeconds());
        if (heldWhich == ReferencePlayer::before && refPlayer.hearing() == ReferencePlayer::live && refPlayer.beforeReady())
            refPlayer.hold (ReferencePlayer::before);   // it was still being made when you pressed
        const bool playing = session.transport().isPlaying();
        if (playBtn.lit != playing) { playBtn.lit = playing; playBtn.repaint(); }
        if (loopBtn.lit != session.looping()) { loopBtn.lit = session.looping(); loopBtn.repaint(); area.getLanes().repaint(); ruler.repaint(); }
        if (! meterArea.isEmpty()) repaint (meterArea);
        pumpTick (playing);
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
    /** The C follows the low end (under about 150 Hz) of what you hear: up at once on a hit, back over about 0.2 s.
        Still when stopped. */
    void pumpTick (bool playing)
    {
        float target = 0.0f;
        if (playing)
        {
            auto& out = refPlayer.output();
            const int pos = out.scopePos.load(), n = 1024;
            const double sr = out.getRate() > 0 ? out.getRate() : 44100.0, k = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * 150.0 / sr);
            double lp = 0, sum = 0;
            for (int i = 0; i < n; ++i)
            {
                lp += k * ((double) out.scope[(size_t) ((pos - n + i + CompareOutput::scopeSize) % CompareOutput::scopeSize)] - lp);
                if (i >= n / 2) sum += lp * lp;
            }
            const double db = 10.0 * std::log10 (sum / (n / 2) + 1e-12);
            target = (float) juce::jlimit (0.0, 1.0, (db + 30.0) / 22.0);   // -30 dBFS of low end: still; -8: full swell
        }
        const float was = bassPump;
        bassPump = target > bassPump ? target : bassPump + (target - bassPump) * 0.18f;
        if (std::abs (bassPump - was) > 0.003f) repaint (0, 0, logoColW, headerH + StageBar::height);
    }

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
        // its size only, never its place: putting it at (0, 0) scrolled the list to the top each time the window was laid
        // out again (adding an effect did, on Windows and the Mac)
        const auto keep = viewport.getViewPosition();
        area.setSize (viewport.getMaximumVisibleWidth(), juce::jmax (viewport.getMaximumVisibleHeight(), area.contentHeight()));
        viewport.setViewPosition (keep);   // (clamped to what's there now)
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
        auto c = r.withSizeKeepingCentre (juce::jmin (640.0f, r.getWidth() - 20.0f), 142);
        g.setColour (neo::text); g.setFont (neo::caps (20.0f));
        g.drawText ("DROP YOUR STEMS HERE", c.removeFromTop (40).toNearestInt(), juce::Justification::centred);
        g.setColour (neo::textDim); g.setFont (neo::font (13.5f));
        for (auto* line : { "Lossless stems (WAV, AIFF, FLAC or CAF), or a whole folder. Each stem gets its own track at 0:00.",
                            "To line a stem up, hold Cmd (Ctrl on Windows) and drag its clip.",
                            "Below, pick a built-in sound to mix toward, or add a reference song of your own." })
            g.drawFittedText (line, c.removeFromTop (24).toNearestInt(), juce::Justification::centred, 1);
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
    /** Silence before the song (every stem, section and marker moves together) and after it (the last chord and
        echoes fade away). Exports include both. */
    void songSettings()
    {
        auto* w = new juce::AlertWindow ("Song settings",
                                         "Lead-in: silence before the song starts. Every stem moves together, and the sections, markers and notes move with them.\n"
                                         "Tail: silence after the song, so the last chord, reverb and echoes fade away. The mix, masters and stems all include both.",
                                         juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("lead", juce::String (session.leadIn(), 2), "Lead-in (seconds)");
        w->addTextEditor ("tail", juce::String (session.songTail(), 2), "Tail (seconds)");
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<DawView> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int r)
        {
            if (safe == nullptr || r != 1) return;
            const double lead = juce::jlimit (0.0, 30.0, w->getTextEditorContents ("lead").getDoubleValue());
            const double tail = juce::jlimit (0.0, 30.0, w->getTextEditorContents ("tail").getDoubleValue());
            try { safe->control.run ("song", obj ({ { "lead_in", lead }, { "tail", tail }, { "reason", "Set in Song Settings" } })); }
            catch (const std::exception&) {}
            safe->rebuild();
        }), true);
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
        fmt << "  /  v" << CD_DAW_VERSION;
        if (juce::String (CD_DAW_BUILD) != "dev") fmt << " build " << CD_DAW_BUILD;
        return fmt + "\n" + sessionName() + (session.currentVersion().isNotEmpty() ? "  /  " + session.currentVersion().toUpperCase() : juce::String())
             + (saved ? "  -  all changes saved" : "  -  unsaved changes");
    }

    //==============================================================================
    // Folders, the highlight's menu, song sections and notes
    /** REVIEW: leaves a request in the session for Claude, and puts what to say to Claude on the clipboard. */
    void askForReview()
    {
        auto r = control.run ("review", obj ({ { "action", "request" } }));
        const auto stage = r["requested"].toString();
        if (ClaudeApi::on()) { apiReview (stage); return; }   // API Mode: Crucible asks Claude itself
        const juce::String what = stage == "before_mix" ? "check the setup before MIX (track types, the reference, my directions and notes)"
                                : stage == "after_master" ? "review the master against the reference"
                                                          : "review the mix against the reference and tell me what stands out";
        const juce::String prompt = "In Crucible, " + what + ".";
        juce::SystemClipboard::copyTextToClipboard (prompt);
        side.show (true);
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Ask Claude for a review",
            "Copied for you: \u201c" + prompt + "\u201d\n\nPaste it to Claude (the desktop app, with Crucible's Overlord connected: the CLAUDE light). "
            "Claude listens through Crucible, posts what it finds in CHANGES and suggests changes; it makes only the ones you agree to, "
            "and REFINE keeps them."
            + juce::String (aiShown ? "" : "\n\nThe CLAUDE light is off: Claude isn't connected to Crucible right now."));
        repaint();
    }
    //==============================================================================
    // API Mode: Crucible asks Claude itself, with the user's own API key, and shows the answer in CHANGES.
    bool apiBusy = false;
    void apiRun (const juce::String& what, juce::var context, const juce::String& system, bool web, std::function<void (juce::var)> post,
                 int maxTokens = 4000)
    {
        if (apiBusy) return;
        apiBusy = true;
        showActivity ("Claude is " + what + "...", true);
        repaint();
        juce::Component::SafePointer<DawView> safe (this);
        const auto user = juce::JSON::toString (context, true);
        const int song = songSeq;
        juce::Thread::launch ([safe, user, system, web, post, what, maxTokens, song]
        {
            juce::var answer; juce::String err;
            try { answer = ClaudeApi::jsonIn (ClaudeApi::ask (system, user, web, maxTokens)); if (! answer.isObject()) err = "Claude's answer couldn't be read"; }
            catch (const std::exception& e) { err = e.what(); }
            juce::MessageManager::callAsync ([safe, answer, err, post, what, song]
            {
                if (safe == nullptr) return;
                safe->apiBusy = false;
                if (song != safe->songSeq)
                {   // another project was opened meanwhile: the answer was about the last one
                    safe->apiLoop = safe->mixReview = false; safe->apiRound = 0;
                    safe->repaint();
                    return;
                }
                if (err.isNotEmpty() && safe->mixReview)
                {   // the review after MIX is Crucible's own idea: without it the work just goes on
                    safe->apiRound = 0;
                    safe->showActivity ("Claude couldn't review the mix (" + err + ")", false);
                }
                else if (err.isNotEmpty())
                {
                    safe->apiLoop = false; safe->apiRound = 0;   // a review round that failed ends the rounds
                    safe->showActivity ("Claude couldn't finish " + what, false);
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Claude (API Mode)", err, "OK", safe.getComponent());
                }
                else
                {
                    // post says what happened next (changes made, REFINE started), so its line is the one left showing
                    try { safe->showActivity ("Claude finished " + what, true); post (answer); }
                    catch (const std::exception& e) { safe->apiLoop = false; safe->apiRound = 0; safe->showActivity ("Claude's answer couldn't be used", false); juce::ignoreUnused (e); }
                    safe->side.show (true);
                    safe->side.refreshChanges();
                }
                safe->mixReviewDone();
                safe->repaint();
            });
        });
    }
    int songSeq = 0;         // counts the projects and versions opened
    /** API Mode: when MIX finishes, Claude reviews the mix and makes its fixes before the user's turn. In Lazy Mode REFINE
        (which keeps the fixes; skipped when there were none) and MASTER follow, with or without the review. */
    bool mixReview = false;
    void reviewTheMix()
    {
        mixReview = true;
        if (apiBusy) { mixReviewDone(); return; }   // still answering something else
        apiReview ("after_mix");
    }
    void mixReviewDone()
    {
        if (! mixReview) return;
        mixReview = false;
        if (! autoMix.lazyMode() || autoMix.isRunning()) return;   // Lazy Mode turned off meanwhile: the user's turn
        try { control.run ("refine", {}); stageBar.refresh(); }
        catch (const std::exception& e) { showActivity (juce::String ("MASTER couldn't start: ") + e.what(), false); }
    }
    /** API Mode's review rounds: after MASTER, Claude reviews and makes its changes; Crucible runs REFINE and MASTER and
        Claude reviews again, until a review finds nothing worth changing or after apiMaxRounds reviews (the last only reports). */
    static constexpr int apiMaxRounds = 3;
    int apiRound = 0;        // the review round in progress (0: none)
    juce::Array<double> roundGaps;   // each master's distance from the reference, newest last (for the tests)
    double bestGap = -1; juce::File bestMaster; juce::String bestVersion;   // the closest master of these rounds
    /** A round has to bring the master closer to be worth another. One that came out clearly further away isn't kept: the
        session goes back to the best one (each is a version). From "Im Alright": three masters, none closer than the first. */
    bool keepGoing (const juce::var& ctx, bool lastRound)
    {
        const double gap = AutoMix::masterGap (ctx["against_reference"]);
        roundGaps.add (gap);
        const auto file = autoMix.masterFileNow();
        if (gap < 0) return true;   // no reference to go by
        const auto name = file.getFileNameWithoutExtension();
        if (apiRound <= 1 || gap <= bestGap - 0.1)
        {
            bestGap = gap; bestMaster = file; bestVersion = name;
            if (! lastRound) session.saveVersion (bestVersion, false);
            return true;
        }
        const bool goBack = gap > bestGap + 0.15 && session.versions().contains (bestVersion);
        const auto words = goBack ? name + " came out further from the reference, so Crucible went back to " + bestVersion + " (" + name + " is kept as a version)."
                                  : name + " came no closer to the reference than " + bestVersion + ", so the rounds stop here. Both are in Bounces: pick by ear.";
        auto review = session.edit().state.getChildWithName ("CDREVIEW").createCopy();
        if (goBack)
        {
            session.saveVersion (name, false);
            if (session.loadVersion (bestVersion)) autoMix.setMasterFile (bestMaster);
        }
        auto& state = session.edit().state;
        if (! review.isValid()) { review = juce::ValueTree ("CDREVIEW"); review.setProperty ("stage", "after_master", nullptr); }
        const auto said = review["summary"].toString();
        review.setProperty ("summary", said + (said.isEmpty() ? "" : " ") + words, nullptr);
        state.removeChild (state.getChildWithName ("CDREVIEW"), nullptr);
        state.appendChild (review, nullptr);
        state.removeProperty ("cdReviewRequest", nullptr);
        apiLoop = false; apiRound = 0;
        if (session.onChangesChanged) session.onChangesChanged();
        side.refreshChanges(); stageBar.refresh();
        if (auto mf = autoMix.masterFileNow(); mf.existsAsFile() && revealFiles) mf.revealToUser();
        showActivity (words, true);
        return false;
    }
    bool apiLoop = false;    // REFINE then MASTER were started by a review round
    void apiReview (const juce::String& stage, bool continuing = false)
    {
        apiRound = continuing ? apiRound + 1 : 1;
        const bool afterMaster = stage == "after_master";
        const bool lastRound = afterMaster && apiRound >= apiMaxRounds;
        juce::var ctx;
        try { ctx = control.run ("review", obj ({ { "action", "context" }, { "stage", stage }, { "with_edit_guide", ! lastRound } })); }
        catch (const std::exception& e) { apiLoop = false; apiRound = 0; showActivity (e.what(), false); mixReviewDone(); return; }
        if (auto* o = ctx.getDynamicObject())
        {
            if (afterMaster) o->setProperty ("round", juce::String (apiRound) + " of " + juce::String (apiMaxRounds));
            o->setProperty ("what_happens_next", lastRound
                ? juce::String ("This is the last review round: report only, make no changes (changes: []).")
                : afterMaster ? juce::String ("Crucible makes your changes exactly as you give them (nothing is refitted around them), then runs "
                                              "MASTER, and asks you to review the new master. Return changes: [] when the master is as close to "
                                              "the reference as this song allows, or the remaining differences come from the reference itself. "
                                              "Another round takes the user several minutes: only ask for one that will be heard, not for tenths of a dB. "
                                              "Crucible measures the next master and stops when it came no closer.")
                : stage == "after_mix" ? juce::String (autoMix.lazyMode() ? "Crucible makes your changes now, exactly as you give them (nothing is refitted around them), then runs MASTER."
                                                                               : "Crucible makes your changes now, before the user's turn, exactly as you give them; if the user then changes something, REFINE keeps that and fits the rest again, your fixes too.")
                                       : juce::String ("Crucible makes your changes now (the setup: track types, mutes, levels); then the user presses MIX."));
        }
        if (afterMaster && ! keepGoing (ctx, lastRound)) return;
        const juce::String system =
            "You are Claude, reviewing a song inside CDMC Crucible, Castle Danger Music Company's stem mixing and mastering app, "
            "and making the changes yourself. You get the session and measurements as JSON: the tracks with their chains and levels, "
            "the mix or master measured against the user's reference song, a checklist for this stage, what happens next, how to "
            "write a change (how_to_change) and every effect's settings (effect_types). Follow the checklist. Be specific and practical: "
            "name tracks, dB, frequency bands and sections. Plain words a musician uses. "
            "Changes: only what the review found, each one small and safe (levels by 3 dB or less, an EQ band by 4 dB or less, "
            "an existing effect adjusted before a new one is added; undoing harm listed in what_was_done may take more), the most important first, at most 12. Never undo the user's own "
            "choices: section directions, notes and the levels and effects they set by hand stay as they are. If nothing is worth "
            "changing, changes is []. "
            "Reply with only a JSON object, nothing else: {\"summary\": \"two or three sentences\", \"findings\": "
            "[{\"kind\": \"issue\" or \"good\" or \"suggestion\", \"text\": \"one or two sentences\", \"track\": \"track name or empty\"}], "
            "\"changes\": [{\"command\": \"set-track\", \"track\": \"Bass\", \"change_db\": -1.5, \"reason\": \"one short line\"}]} "
            "with 3 to 8 findings.";
        const juce::String what = "reviewing the " + juce::String (afterMaster ? "master" : "mix")
                                + (afterMaster && apiRound > 1 ? " (round " + juce::String (apiRound) + ")" : juce::String());
        apiRun (what, ctx, system, false, [this, stage, afterMaster, lastRound] (juce::var a)
        {
            if (mixReview && autoMix.isRunning()) { apiRound = 0; showActivity ("The mix moved on before Claude's review: set aside", false); return; }
            auto changes = lastRound ? juce::var (juce::Array<juce::var>()) : a["changes"];
            if (! changes.isArray()) changes = juce::Array<juce::var>();
            auto r = control.run ("review", obj ({ { "action", "post" }, { "stage", stage }, { "summary", a["summary"] },
                                                   { "findings", a["findings"] }, { "changes", changes } }));
            const int made = (int) r["made"];
            const int skipped = r["skipped"].getArray() != nullptr ? r["skipped"].getArray()->size() : 0;
            const juce::String madeWords = juce::String (made) + (made == 1 ? " change" : " changes")
                                         + (skipped > 0 ? " (" + juce::String (skipped) + " couldn't be made)" : juce::String());
            if (afterMaster && made > 0 && ! lastRound)
            {   // the next round: REFINE keeps Claude's changes and fits the rest; MASTER follows (revealWhatWasMade)
                try
                {
                    control.run ("refine", {});
                    apiLoop = true;
                    showActivity ("Claude made " + madeWords + ": mastering again with them", true);
                    stageBar.refresh();
                    return;
                }
                catch (const std::exception& e) { showActivity (juce::String ("REFINE couldn't start: ") + e.what(), false); }
            }
            const bool wasLooping = apiLoop || apiRound > 1;
            apiLoop = false;
            if (afterMaster && wasLooping)
            {   // the rounds are over: the last master is the one to hear
                if (auto mf = autoMix.masterFileNow(); mf.existsAsFile() && revealFiles) mf.revealToUser();
                showActivity (made == 0 && ! lastRound ? "Claude's review: nothing more to change after " + juce::String (apiRound) + " rounds"
                                                       : "Claude's review rounds done (" + juce::String (apiRound) + ")", true);
            }
            else if (made > 0)
                showActivity ("Claude made " + madeWords + juce::String (stage == "after_mix" ? ": they stay exactly as made" : stage == "before_mix" ? ": ready for MIX" : ""), true);
            apiRound = 0;
        }, 8000);
    }
    /** SEND TO CASTLE DANGER: shows everything that goes, with room for a comment; nothing leaves before SEND. */
    void askToSendReview()
    {
        const auto data = SendReview::dataFor (session, control, AutoMix::vocalPlacements()[(size_t) autoMix.vocalPlacement()].name);
        if (data.isVoid()) return;
        auto* w = new juce::AlertWindow ("Send Claude's review to Castle Danger?", "It goes privately to Castle Danger Music Company, to help make Crucible better.",
                                         juce::MessageBoxIconType::NoIcon, this);
        auto panel = std::make_shared<SendReview::Panel> (data);
        w->addCustomComponent (panel.get());
        w->addButton ("SEND", 1);
        w->addButton ("CANCEL", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<DawView> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, panel, data] (int r)
        {
            if (safe != nullptr && r == 1) safe->sendReview (data, panel->comment.getText());
        }), true);
    }
    bool sendingReview = false;
    void sendReview (const juce::var& data, const juce::String& comment)
    {
        if (sendingReview) return;
        sendingReview = true;
        showActivity ("Sending Claude's review to Castle Danger...", true);
        juce::Component::SafePointer<DawView> safe (this);
        const auto json = SendReview::message (data, comment);
        const auto when = session.edit().state.getChildWithName ("CDREVIEW")["when"].toString();
        juce::Thread::launch ([safe, json, when]
        {
            juce::String err;
            try { err = SendReview::send (json); } catch (const std::exception& e) { err = e.what(); }
            juce::MessageManager::callAsync ([safe, err, when]
            {
                if (safe == nullptr) return;
                safe->sendingReview = false;
                if (err.isNotEmpty())
                {
                    safe->showActivity ("Claude's review wasn't sent", false);
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "It wasn't sent", err, "OK", safe.getComponent());
                    return;
                }
                auto rv = safe->session.edit().state.getChildWithName ("CDREVIEW");
                if (rv.isValid() && rv["when"].toString() == when) rv.setProperty ("sent", juce::Time::getCurrentTime().toISO8601 (true), nullptr);
                safe->side.refreshChanges();
                safe->showActivity ("Sent. Thank you!", true);
            });
        });
    }
    /** Another reference was picked, added or taken away. On a song that's mixed, that means the next MIX starts over:
        say so, and on CANCEL put the old one back. */
    void referenceChanged (const juce::File& was)
    {
        refPlayer.setReference (session.activeReference());
        if (session.activeReference() == juce::File() && session.sound() == 0 && autoMix.stage() == "stems")
        {   // the only song was taken away: back to the sound that suits the stems
            session.setSound (juce::jmax (1, session.bestFit()), true);
            refLane.refresh();
        }
        if (session.activeReference() == was || ! autoMix.startsOver()) { checkReferenceFit(); return; }
        juce::Component::SafePointer<DawView> safe (this);
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Change the reference?", StageBar::startOverWords(),
            "START OVER", "CANCEL", nullptr, juce::ModalCallbackFunction::create ([safe, was] (int r)
            {
                if (safe != nullptr) safe->answerReferenceChange (r == 1, was);
            }));
    }
    /** CANCEL after a new song or sound: the mix's own sound again, when it was made toward one. */
    void soundOfTheMix()
    {
        const auto toward = session.edit().state[Session::mixedTowardId].toString();
        if (toward.startsWith ("Sound/")) session.setSound (juce::jmax (0, AutoMix::soundByName (toward.fromFirstOccurrenceOf ("/", false, false))));
    }
    /** Which built-in sound suits the stems, worked out off the message thread whenever the stems change (before a mix).
        It's what the mix aims at until the user picks something. */
    void findBestSound()
    {
        if (autoMix.stage() != "stems" || session.tracks().isEmpty()) return;
        juce::var ses;
        try { ses = control.run ("session", {}); } catch (...) { return; }
        juce::String sig;
        if (auto* ts = ses["tracks"].getArray())
            for (auto& t : *ts)
            {
                sig << t["name"].toString() << "|" << t["role"].toString() << "|" << (int) (bool) t["mute"];
                if (auto* cs = t["clips"].getArray()) for (auto& c : *cs) sig << c["file"].toString() << c["start"].toString();
            }
        if (sig == bestFor) return;
        bestFor = sig;
        const double bpm = session.tempo();
        juce::Component::SafePointer<DawView> safe (this);
        juce::Thread::launch ([safe, ses, sig, bpm]
        {
            const auto r = RefFit::bestSound (ses, bpm);
            juce::MessageManager::callAsync ([safe, r, sig]
            {
                if (safe == nullptr || safe->bestFor != sig || safe->autoMix.stage() != "stems") return;
                safe->session.setBestFit ((int) r["sound"], r["why"].toString());
                safe->refLane.refresh();
                safe->side.refreshChanges();
                safe->stageBar.repaint();
            });
        });
    }
    juce::String bestFor;
public:
    const ReferenceLane& soundLane() const { return refLane; }
    /** A sound picked on the lane or in SUGGEST's list (0: the reference song). On a mixed song it means the next MIX
        starts over: said first, and CANCEL goes back. */
    void pickSound (int i)
    {
        if (autoMix.isRunning() || i == session.sound()) { if (! autoMix.isRunning()) session.setSound (i); return; }
        session.setSound (i);
        soundShown();
        if (! autoMix.startsOver()) return;
        juce::Component::SafePointer<DawView> safe (this);
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Change the sound?", StageBar::startOverWords (true),
            "START OVER", "CANCEL", nullptr, juce::ModalCallbackFunction::create ([safe] (int r) { if (safe != nullptr) safe->answerSoundChange (r == 1); }));
    }
    void answerSoundChange (bool yes)
    {
        if (yes) { stageBar.toldFor = session.referenceKey(); stageBar.setPage ("mix"); }
        else
        {
            const auto toward = session.edit().state[Session::mixedTowardId].toString();
            if (toward.startsWith ("Sound/")) soundOfTheMix(); else session.setSound (0);
        }
        soundShown();
    }
    void soundShown() { refLane.refresh(); side.refreshChanges(); stageBar.repaint(); repaint(); }
    juce::String pageShown() const { return stageBar.getPage(); }
    void answerReferenceChange (bool yes, const juce::File& was)
    {
        if (yes)
        {
            stageBar.toldFor = session.referenceKey();
            stageBar.setPage ("mix");
        }
        else
        {
            if (was == juce::File()) session.removeReference (session.activeReference());   // there wasn't one: none again
            else if (session.references().contains (was)) session.setActiveReference (was);
            else session.addReference (was);   // it was taken off the list: back on
            soundOfTheMix();
            refLane.refresh();
            refPlayer.setReference (session.activeReference());
        }
        checkReferenceFit();
    }
private:
    /** A reference that's added or picked: how well it fits the song (the stems as they come against it), measured off
        the message thread; a poor fit shows in CHANGES before MIX works toward it. */
    void checkReferenceFit()
    {
        const auto ref = session.activeReference();
        if (! ref.existsAsFile() || session.tracks().isEmpty()) return;
        juce::var ses;
        try { ses = control.run ("session", {}); } catch (...) { return; }
        juce::Component::SafePointer<DawView> safe (this);
        juce::Thread::launch ([safe, ses, ref]
        {
            auto fit = RefFit::check (ses, ref);
            juce::MessageManager::callAsync ([safe, fit, ref]
            {
                if (safe == nullptr || safe->session.activeReference() != ref) return;   // another one was picked meanwhile
                RefFit::store (safe->session.edit().state, fit);
                if (safe->session.onChangesChanged) safe->session.onChangesChanged();
                if (! (bool) fit.getProperty ("ok", true))
                    safe->showActivity ("This reference may not fit the song: see CHANGES", false);
            });
        });
    }

    void apiSuggest (juce::var tried = {})
    {
        juce::var ctx;
        try { ctx = control.run ("suggest", obj ({ { "action", "context" } })); }
        catch (const std::exception& e) { showActivity (e.what(), false); return; }
        const bool again = tried.isObject();
        if (again)
            if (auto* o = ctx.getDynamicObject())
            {   // the second try: what passed stays, what didn't fit on its preview isn't suggested again
                o->setProperty ("kept_from_before", tried["kept"]);
                o->setProperty ("left_out_before", tried["left_out"]);
            }
        const juce::String system =
            "You are Claude, suggesting reference songs inside CDMC Crucible, Castle Danger Music Company's stem mixing app. "
            "You get the song's profile as JSON with 'how' (the rules to follow). Use web search to check that each song exists "
            "and its album and year. Reply with only a JSON object, nothing else: {\"genre\": \"the genre and style\", "
            "\"vocals\": \"Buried | In the band | Balanced | Forward | Up front\", \"vocals_why\": \"one line\", "
            "\"suggestions\": [{\"artist\": \"\", \"title\": \"\", \"album\": \"\", \"year\": \"\", \"why\": \"one line\"}]} with 3 to 5 songs."
            + juce::String (again ? " Some of your earlier picks didn't fit when measured on their previews (left_out_before): don't suggest those "
                                    "again. Include every song in kept_from_before, plus new ones, so there are 3 to 5 in all." : "");
        apiRun (again ? "finding more reference songs" : "suggesting reference songs", ctx, system, true, [this, again] (juce::var a)
        {
            juce::var r;
            try { r = control.run ("suggest", obj ({ { "action", "post" }, { "genre", a["genre"] }, { "vocals", a["vocals"] },
                                                     { "vocals_why", a["vocals_why"] }, { "suggestions", a["suggestions"] } })); }
            catch (const std::exception& e)
            {   // none fit: one more try with what was left out, then say so
                if (! again) { apiSuggest (obj ({ { "kept", juce::Array<juce::var>() }, { "left_out", a["suggestions"] } })); return; }
                showActivity ("None of Claude's suggestions fit this song on their previews", false);
                juce::ignoreUnused (e);
                return;
            }
            const int posted = (int) r["posted"];
            auto* out = r["left_out"].getArray();
            if (! again && posted < 3 && out != nullptr && ! out->isEmpty())
            {
                juce::Array<juce::var> kept;
                for (auto sgv : session.edit().state.getChildWithName ("CDSUGGEST"))
                    kept.add (obj ({ { "artist", sgv["artist"].toString() }, { "title", sgv["title"].toString() }, { "album", sgv["album"].toString() },
                                     { "year", sgv["year"].toString() }, { "why", sgv["why"].toString() } }));
                apiSuggest (obj ({ { "kept", kept }, { "left_out", r["left_out"] } }));
                return;
            }
            showActivity ("Claude suggested " + juce::String (posted) + " reference song" + (posted == 1 ? "" : "s")
                          + (out != nullptr && ! out->isEmpty() ? " (" + juce::String (out->size()) + " left out: they didn't fit on their previews)" : juce::String()), true);
        });
    }
    void apiSettings()
    {
        auto* w = new juce::AlertWindow ("API Mode",
            "With your own Anthropic API key, Crucible asks Claude directly: the review after MASTER, REVIEW and SUGGEST answer "
            "right here, no pasting, and reviews make their own changes (after MASTER: REFINE, MASTER and review again, up to 3 rounds). Use is billed to your API account by Anthropic. The key is kept in Crucible's settings on this "
            "computer. File > Claude switches between API Mode and Desktop Mode (requests copied to paste into the Claude app) "
            "without clearing the key.",
            juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("key", ClaudeApi::key(), "API key", true);
        juce::StringArray names; for (auto* n : ClaudeApi::modelNames) names.add (n);
        w->addComboBox ("model", names, "Model");
        int sel = 0; for (int i = 0; i < 3; ++i) if (ClaudeApi::model() == ClaudeApi::models[i]) sel = i;
        if (auto* cb = w->getComboBoxComponent ("model")) cb->setSelectedItemIndex (sel, juce::dontSendNotification);
        w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<DawView> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int r)
        {
            if (safe == nullptr || r != 1) return;
            const bool hadKey = ClaudeApi::hasKey();
            ClaudeApi::setKey (w->getTextEditorContents ("key"));
            if (! hadKey && ClaudeApi::hasKey()) ClaudeApi::setMode (true);   // a key just added: API Mode
            if (auto* cb = w->getComboBoxComponent ("model")) ClaudeApi::setModel (ClaudeApi::models[juce::jlimit (0, 2, cb->getSelectedItemIndex())]);
            safe->showActivity (ClaudeApi::on() ? "API Mode on" : "API Mode off", true);
            safe->repaint();
        }), true);
    }

    //==============================================================================
    // The menu bar: Crucible's actions in one place (the Mac's menu bar, or the top of the window on Windows).
    juce::StringArray getMenuBarNames() override { return { "File", "Edit", "Transport", "Mix", "View", "Help" }; }
    juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
    {
        auto item = [] (int id, const juce::String& text, const juce::String& keys = {}, bool enabled = true, bool ticked = false)
        {
            juce::PopupMenu::Item it (text);
            it.setID (id).setEnabled (enabled).setTicked (ticked);
            it.shortcutKeyDescription = keys;
            return it;
        };
        const bool any = ! session.tracks().isEmpty(), running = autoMix.isRunning();
        const juce::String cmd = juce::SystemStats::getOperatingSystemType() & juce::SystemStats::MacOSX ? juce::String::fromUTF8 ("\xe2\x8c\x98") : juce::String ("Ctrl+");
        juce::PopupMenu m;
        switch (index)
        {
            case 0:
                m.addItem (item (101, "New Project...", cmd + "N"));
                m.addItem (item (102, "Open...", cmd + "O"));
                m.addItem (item (103, "Projects"));
                m.addSeparator();
                m.addItem (item (104, "Save", cmd + "S"));
                m.addItem (item (105, "Save As..."));
                m.addSeparator();
                m.addItem (item (106, "Add Stems..."));
                m.addItem (item (107, "Add a Reference Song..."));
                m.addItem (item (110, "Song Settings (Lead-in and Tail)...", {}, any));
                m.addSeparator();
                m.addItem (item (108, "Export...", cmd + "E", any));
                m.addItem (item (109, "Show the Exports Folder"));
                m.addSeparator();
                {   // which way Claude is asked: the Claude app (Desktop Mode) or your own API key (API Mode); the key stays either way
                    juce::PopupMenu mode;
                    mode.addItem (item (411, "Desktop Mode (the Claude App)", {}, true, ! ClaudeApi::on()));
                    mode.addItem (item (412, ClaudeApi::hasKey() ? juce::String ("API Mode (Your API Key)") : juce::String ("API Mode (Add a Key First)"), {}, ClaudeApi::hasKey(), ClaudeApi::on()));
                    mode.addSeparator();
                    mode.addItem (item (410, "API Key and Model..."));
                    m.addSubMenu (ClaudeApi::on() ? "Claude: API Mode" : "Claude: Desktop Mode", mode);
                }
                m.addItem (item (305, "Audio Settings..."));
                break;
            case 1:
                m.addItem (item (201, "Undo", cmd + "Z", session.edit().getUndoManager().canUndo()));
                m.addItem (item (202, "Redo", juce::String::fromUTF8 ("\xe2\x87\xa7") + cmd + "Z", session.edit().getUndoManager().canRedo()));
                m.addSeparator();
                m.addItem (item (203, "Drop a Section Marker", "M", any));
                m.addItem (item (204, "Remove the Picked Marker", "Delete", view.selectedMarker.isNotEmpty()));
                break;
            case 2:
                m.addItem (item (301, session.transport().isPlaying() ? "Stop" : "Play", "Space", any));
                m.addItem (item (302, "Back to the Start", "Home"));
                m.addItem (item (303, "Loop", "L", true, session.looping()));
                m.addItem (item (304, "Snap to Beats", {}, true, view.snap));
                break;
            case 3:
                m.addItem (item (401, autoMix.lazyMode() ? "Start Mix + Master" : "Start Mix", {}, any && ! running));
                m.addItem (item (402, "Start Refine", {}, any && ! running && autoMix.stage() != "stems"));
                m.addItem (item (403, "Start Master", {}, any && ! running && autoMix.stage() != "stems"));
                m.addItem (item (404, "Stop", {}, running));
                m.addSeparator();
                m.addItem (item (405, "Lazy Mode (Mix Straight Through Master)", {}, ! running, autoMix.lazyMode()));
                {   // where the vocals sit against the band (MIX and REFINE use it)
                    juce::PopupMenu vp;
                    int i = 0;
                    for (auto& v : AutoMix::vocalPlacements())
                    {
                        vp.addItem (item (420 + i, juce::String (v.name) + " (" + (v.db > 0 ? "+" : "") + juce::String (v.db, 1) + " dB): " + v.sound,
                                          {}, ! running, autoMix.vocalPlacement() == i));
                        ++i;
                    }
                    m.addSubMenu ("Vocal Placement: " + juce::String (AutoMix::vocalPlacements()[(size_t) autoMix.vocalPlacement()].name), vp, ! running);
                }
                {   // the drums left to right (the next MIX lays them out this way)
                    juce::PopupMenu dp;
                    dp.addItem (item (430, "Audience View (Hi-Hat on the Right)", {}, ! running, autoMix.drumsAudienceView()));
                    dp.addItem (item (431, "Drummer's View (Hi-Hat on the Left)", {}, ! running, ! autoMix.drumsAudienceView()));
                    m.addSubMenu (juce::String ("Drum Perspective: ") + (autoMix.drumsAudienceView() ? "Audience" : "Drummer's"), dp, ! running);
                }
                m.addSeparator();
                m.addItem (item (406, "Ask Claude for a Review", {}, any));
                m.addItem (item (407, "Suggest Reference Songs", {}, any));
                m.addItem (item (408, "What Crucible Did (Report)"));
                m.addItem (item (409, "Mix Versions..."));
                break;
            case 4:
                m.addItem (item (501, "Show Buses", {}, true, busesShown()));
                m.addItem (item (502, "Chain"));
                m.addItem (item (503, "Changes"));
                m.addItem (item (504, "Mastering Page", cmd + "E", any));
                m.addSeparator();
                m.addItem (item (505, "Zoom In", cmd + "Scroll"));
                m.addItem (item (506, "Zoom Out", cmd + "Scroll"));
                break;
            case 5:
                m.addItem (item (601, "Keyboard Shortcuts"));
                m.addItem (item (602, "Report a Bug..."));
                m.addItem (item (603, "Crucible on castledangermusic.com"));
                m.addSeparator();
                m.addItem (item (604, "About Crucible"));
                break;
            default: break;
        }
        if (running)
            for (juce::PopupMenu::MenuItemIterator it (m); it.next();)
                if (! menuAllowedWhileWorking (it.getItem().itemID)) it.getItem().isEnabled = false;
        return m;
    }
    /** While MIX, REFINE, MASTER or an export works, the session is its own: only looking, and STOP. */
    static bool menuAllowedWhileWorking (int id)
    {
        static const std::set<int> ok { 108, 109, 304, 404, 406, 407, 408, 410, 411, 412, 502, 503, 504, 505, 506, 601, 602, 603, 604 };
        return ok.count (id) > 0;
    }
    bool workingNote()
    {
        if (! autoMix.isRunning()) return false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Crucible is working",
                                                "That has to wait until it's done. Press STOP to end it now.", "OK", this);
        return true;
    }
    void menuItemSelected (int id, int) override
    {
        if (autoMix.isRunning() && ! menuAllowedWhileWorking (id)) return;
        switch (id)
        {
            case 101: newSession(); break;
            case 102: openSession(); break;
            case 103: if (onShowProjects) onShowProjects(); break;
            case 104: saveSession (false); break;
            case 105: saveSession (true); break;
            case 106: browseStems(); break;
            case 107: browseReferences(); break;
            case 108: case 504: stageBar.setPage ("master"); break;
            case 109: { auto d = autoMix.exportFolder(); d.createDirectory(); d.revealToUser(); break; }
            case 110: songSettings(); break;
            case 201: session.undo(); needsRefresh = true; break;
            case 202: session.redo(); needsRefresh = true; break;
            case 203: markerKey (juce::KeyPress ('m', {}, 'm')); break;
            case 204: markerKey (juce::KeyPress (juce::KeyPress::deleteKey)); break;
            case 301: togglePlay(); break;
            case 302: session.transport().setPosition (0s); repaintAll(); break;
            case 303: toggleLoop(); break;
            case 304: view.snap = ! view.snap; snapBtn.setToggleState (view.snap, juce::dontSendNotification); break;
            case 305: showAudioSettings(); break;
            case 401: stageBar.setPage ("mix"); stageBar.startPage(); break;
            case 402: stageBar.setPage ("turn"); stageBar.startPage(); break;
            case 403: stageBar.setPage ("master"); stageBar.startPage(); break;
            case 404: autoMix.stop(); working.showNow (false); needsRefresh = true; stageBar.refresh(); repaintAll(); break;
            case 405: autoMix.setLazyMode (! autoMix.lazyMode()); stageBar.refresh(); break;
            case 406: askForReview(); break;
            case 407: askForSuggestions(); break;
            case 408:
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "What Crucible did", autoMix.report().joinIntoString ("\n\n"), "OK", this);
                break;
            case 409: showVersions(); break;
            case 430: case 431:
                autoMix.setDrumsAudienceView (id == 430);
                showActivity (juce::String ("Drums: ") + (id == 430 ? "as the audience sees the kit" : "as the drummer sits") + ". The next MIX lays them out this way.", false);
                break;
            case 420: case 421: case 422: case 423: case 424:
            {
                const int i = id - 420;
                if (i == autoMix.vocalPlacement()) break;
                try
                {
                    const double moved = autoMix.changeVocalPlacement (i);
                    showActivity (juce::String ("Vocals: ") + AutoMix::vocalPlacements()[(size_t) i].name
                                  + (moved != 0.0 ? ". Every vocal " + juce::String (moved > 0 ? "up " : "down ") + juce::String (std::abs (moved), 1)
                                                    + " dB now: have a listen (Undo takes it back)."
                                                  : juce::String (". MIX uses it.")), false);
                }
                catch (const std::exception& e) { showActivity (e.what(), false); }
                needsRefresh = true;
                stageBar.refresh();
                break;
            }
            case 410: apiSettings(); break;
            case 411: ClaudeApi::setMode (false); showActivity ("Desktop Mode: requests go to the Claude app", true); break;
            case 412: ClaudeApi::setMode (true); showActivity ("API Mode: Crucible asks Claude itself", true); break;
            case 501: toggleBuses(); break;
            case 502: side.show (false); break;
            case 503: side.show (true); break;
            case 505: setZoom (view.pps * 1.5, area.getLanes().getWidth() / 2); break;
            case 506: setZoom (view.pps / 1.5, area.getLanes().getWidth() / 2); break;
            case 601:
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Keyboard shortcuts",
                    "Space: play / stop\nHome or Return: back to the start\nL: loop on / off\n"
                    "M: drop a section marker at the playhead\nWith a marker picked: Left / Right nudge it 10 ms (Shift 1 ms, Option/Alt a beat), Delete removes it\n"
                    "B (hold): hear BEFORE   R (hold): hear the reference\n"
                    "Up / Down: the picked tracks' level 0.5 dB (Shift 0.1)\nOption/Alt + Left / Right: their pan 5% (Shift 1%)\n"
                    "Drag across a track: highlight a part   Cmd/Ctrl + drag: move a clip\n"
                    "Cmd/Ctrl + S save, Z undo, Shift+Z redo, O open, N new project, E mastering page\nCmd/Ctrl + scroll: zoom", "OK", this);
                break;
            case 602: juce::URL ("https://castledangermusic.com/feedback/").launchInDefaultBrowser(); break;
            case 603: juce::URL ("https://castledangermusic.com/project/crucible/").launchInDefaultBrowser(); break;
            case 604:
            {   // About: version, credits, and the third-party notices that ship with the app
                const auto opts = juce::MessageBoxOptions()
                    .withIconType (juce::MessageBoxIconType::NoIcon)
                    .withTitle ("CDMC Crucible")
                    .withMessage (juce::String ("Version ") + CD_DAW_VERSION + " (build " + CD_DAW_BUILD + ")\nBy Castle Danger Music Company\ncastledangermusic.com\n\n"
                                  "Built with Tracktion Engine (GPLv3) and JUCE (AGPLv3), with code from SoundTouch, libsamplerate, "
                                  "Airwindows and other open-source projects. Crucible is free software under the GPLv3.")
                    .withButton ("Third-party notices", 1)
                    .withButton ("OK", 0)
                    .withAssociatedComponent (this);
                juce::AlertWindow::showAsync (opts, [] (int result)
                {
                    if (result != 1) return;   // 1: the first button
                   #if JUCE_MAC
                    auto f = juce::File::getSpecialLocation (juce::File::currentApplicationFile).getChildFile ("Contents/Resources/THIRD-PARTY-NOTICES.txt");
                   #else
                    auto f = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("THIRD-PARTY-NOTICES.txt");
                   #endif
                    if (f.existsAsFile()) f.startAsProcess();
                    else juce::URL ("https://github.com/etoney/cd_daw").launchInDefaultBrowser();
                });
                break;
            }
            default: break;
        }
        menuItemsChanged();
    }

    /** Section markers from the keyboard: M drops one at the playhead (while it plays, too). With one picked:
        Left/Right nudge it 10 ms (Shift: 1 ms, Option/Alt: a beat), Delete/Backspace removes it, Escape lets it go. */
    bool markerKey (const juce::KeyPress& k)
    {
        const auto c = juce::CharacterFunctions::toUpperCase (k.getTextCharacter());
        if (c == 'M' && ! k.getModifiers().isAnyModifierKeyDown())
        {
            session.edit().getUndoManager().beginNewTransaction ("Marker");
            auto m = session.addMarker (session.transport().getPosition().inSeconds());
            if (m.isValid()) view.selectedMarker = m["id"].toString();
            repaintAll();
            return true;
        }
        if (view.selectedMarker.isEmpty()) return false;
        juce::ValueTree m;
        for (auto x : session.markers()) if (x["id"].toString() == view.selectedMarker) m = x;
        if (! m.isValid()) { view.selectedMarker = {}; return false; }
        const int code = k.getKeyCode();
        if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey)
        {
            const double dir = code == juce::KeyPress::leftKey ? -1.0 : 1.0;
            double step = k.getModifiers().isShiftDown() ? 0.001 : 0.010;
            if (k.getModifiers().isAltDown()) step = 60.0 / juce::jmax (20.0, session.tempo());
            session.edit().getUndoManager().beginNewTransaction ("Nudge marker");
            session.moveMarker (m, (double) m["time"] + dir * step);
            repaintAll();
            return true;
        }
        if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)
        {
            session.edit().getUndoManager().beginNewTransaction ("Remove marker");
            session.removeMarker (m);
            view.selectedMarker = {};
            repaintAll();
            return true;
        }
        if (k == juce::KeyPress::escapeKey) { view.selectedMarker = {}; repaintAll(); return true; }
        return false;
    }
    /** Shows the files a finished REFINE, MASTER or export wrote: the folder opens with the file picked (Finder or Explorer),
        so you see where it went. Not after STOP or an error, and not in the tests. */
    void revealWhatWasMade()
    {
        const auto kind = autoMix.kind();
        const bool failed = autoMix.lastError().isNotEmpty() || autoMix.status()["doing"].toString() == "Stopped";
        if (apiLoop)
        {   // a review round (API Mode): REFINE goes on to MASTER, MASTER to the next review; STOP or an error ends the rounds
            if (failed || ! ClaudeApi::on()) { apiLoop = false; apiRound = 0; }
            else if (kind == "refine")
            {
                try { control.run ("master", {}); stageBar.refresh(); }
                catch (const std::exception& e) { apiLoop = false; apiRound = 0; showActivity (juce::String ("MASTER couldn't start: ") + e.what(), false); }
                return;
            }
            else if (kind == "master" && autoMix.masterFileNow().existsAsFile()) { apiReview ("after_master", true); return; }
        }
        if (kind == "mix" && ! failed)
        {   // before the user's turn: Claude's review
            if (ClaudeApi::on()) { reviewTheMix(); return; }
            if (revealFiles && aiShown)
            {
                juce::SystemClipboard::copyTextToClipboard ("In Crucible, review the mix and fix what needs it.");
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Mixed",
                    "Before your turn, Claude can check the mix and what was done to each track. Paste into Claude (copied for you): "
                    "\u201cIn Crucible, review the mix and fix what needs it.\u201d\n\nOr carry on: it's your turn.", "OK", this);
            }
            return;
        }
        if (! revealFiles || (kind != "master" && kind != "export" && kind != "refine") || failed) return;
        juce::File made = autoMix.exportedFiles().isEmpty() ? autoMix.masterFileNow() : juce::File (autoMix.exportedFiles()[0]);
        if (made.existsAsFile()) made.revealToUser();
        if (kind == "master" && made.existsAsFile() && ClaudeApi::on()) { apiReview ("after_master"); return; }   // API Mode: Claude reviews it now
        if (kind == "master" && made.existsAsFile())
        {   // Claude can't be woken from here: the request to paste into Claude is ready on the clipboard
            juce::SystemClipboard::copyTextToClipboard ("In Crucible, review the master.");
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Mastered",
                "The master is in the folder that just opened: " + made.getFileName() + "\n\nFor Claude's review against your reference, paste "
                "into Claude (copied for you): \u201cIn Crucible, review the master.\u201d", "OK", this);
        }
    }
    /** SUGGEST: asks Claude for reference songs in the stems' own genre; they show in CHANGES. */
    void askForSuggestions()
    {
        session.edit().state.setProperty ("cdSoundsShown", true, nullptr);   // the built-in sounds, first in the list
        side.show (true);
        side.refreshChanges();
        control.run ("suggest", obj ({ { "action", "request" } }));
        if (ClaudeApi::on()) { apiSuggest(); return; }
        const juce::String prompt = "In Crucible, suggest reference songs for this song.";
        juce::SystemClipboard::copyTextToClipboard (prompt);
        side.show (true);
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Suggestions",
            "You don't need a reference song: CHANGES now lists Crucible's built-in sounds, with the one that suits your stems first.\n\n"
            "If you'd rather aim at a song, Claude will suggest 3 to 5 released songs in the same genre as your stems, with a similar tempo, line-up and sound, "
            "each with the reason. They show in CHANGES; add the one you like by dropping your own copy on the SOUND lane. Listen to its preview before you buy one.\n\n"
            "If Claude isn't working in Crucible right now, paste this to Claude (copied for you): \u201c" + prompt + "\u201d"
            + juce::String (aiShown ? "" : "\n\nThe CLAUDE light is off: Claude isn't connected to Crucible right now."));
        repaint();
    }
    void toggleFolders()
    {
        session.edit().getUndoManager().beginNewTransaction (session.folders().isEmpty() ? "Folders" : "No folders");
        if (session.folders().isEmpty()) session.placeInFolders();
        else session.removeFolders();
        foldersBtn.setToggleState (busesShown(), juce::dontSendNotification);
        rebuild();
    }
    bool busesShown() { return ! session.folders().isEmpty() && View::busView (session); }
    /** The BUS button: groups the tracks into buses the first time; after that it only shows or hides the bus rows.
        The buses keep summing their tracks through their chains either way, so the mix sounds exactly the same.
        (Taking the tracks out of the buses for good is the bus row's own menu.) */
    void toggleBuses()
    {
        if (session.folders().isEmpty())
        {
            session.edit().getUndoManager().beginNewTransaction ("Folders");
            session.placeInFolders();
            View::setBusView (session, true);
        }
        else View::setBusView (session, ! View::busView (session));
        foldersBtn.setToggleState (busesShown(), juce::dontSendNotification);
        rebuild();
    }
    static juce::StringArray sectionNames() { return { "Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Solo", "Breakdown", "Outro" }; }
    /** "Verse" if it's the first, then "Verse 2", "Verse 3"... */
    juce::String numbered (const juce::String& base)
    {
        int n = 0;
        for (auto sec : session.sections()) if (Session::sectionColourName (sec["name"].toString()) == base.toLowerCase()) ++n;
        return n == 0 ? base : base + " " + juce::String (n + 1);
    }
    void addSectionAt (const juce::String& name, double a, double b)
    {
        session.edit().getUndoManager().beginNewTransaction ("Add section");
        session.addSection (name, a, b);
        session.syncSectionLevels();   // a section it trimmed keeps its level change where it still is
        repaintAll();
    }
    void askText (const juce::String& title, const juce::String& message, const juce::String& initial, std::function<void (juce::String)> done, bool multiLine = false)
    {
        auto* w = new juce::AlertWindow (title, message, juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("text", initial);
        if (multiLine)
            if (auto* ed = w->getTextEditor ("text")) { ed->setMultiLine (true, true); ed->setReturnKeyStartsNewLine (true); ed->setSize (420, 110); }
        w->addButton ("OK", 1, multiLine ? juce::KeyPress() : juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<DawView> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, done] (int r)
        {
            if (safe == nullptr || r != 1) return;
            done (w->getTextEditorContents ("text").trim());
        }), true);
    }
    void addNoteAt (double a, double b, te::AudioTrack* t)
    {
        askText ("Note for Claude", "What should change here? Claude reads the notes and works on that part (for example: "
                 "\"too harsh here\", \"vocal gets lost\", \"more delay on the lead\").", {}, [this, a, b, t] (juce::String text)
        {
            if (text.isEmpty()) return;
            session.edit().getUndoManager().beginNewTransaction ("Add note");
            session.addNote (text, a, b, t != nullptr ? t->itemID.toString() : juce::String());
            repaintAll();
        });
    }
    /** The sections menu items (ids 200+), shared by the highlight's menu and the ruler's. */
    juce::PopupMenu sectionsSubMenu()
    {
        juce::PopupMenu m;
        auto names = sectionNames();
        for (int i = 0; i < names.size(); ++i) m.addItem (200 + i, names[i]);
        m.addSeparator();
        m.addItem (299, "Another name...");
        return m;
    }
    bool handleSectionChoice (int r, double a, double b)
    {
        if (r >= 200 && r < 200 + sectionNames().size()) { addSectionAt (numbered (sectionNames()[r - 200]), a, b); return true; }
        if (r == 299)
        {
            askText ("Song section", "Its name:", {}, [this, a, b] (juce::String name) { if (name.isNotEmpty()) addSectionAt (name, a, b); });
            return true;
        }
        return false;
    }
    /** A span between markers in the ruler: name it from the list (or loop it, or leave a note). */
    void spanMenu (double a, double b)
    {
        juce::PopupMenu m;
        m.addSectionHeader ("NAME THIS SECTION:  " + timeString (a, false) + " - " + timeString (b, false));
        auto names = sectionNames();
        for (int i = 0; i < names.size(); ++i) m.addItem (200 + i, names[i]);
        m.addItem (299, "Another name...");
        m.addSeparator();
        m.addItem (2, "Add a note for Claude...");
        m.addItem (3, "Loop it");
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, a, b] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (safe->handleSectionChoice (r, a, b)) return;
            if (r == 2) safe->addNoteAt (a, b, nullptr);
            if (r == 3) { safe->session.setLoop (a, b); safe->session.setLooping (true); safe->repaintAll(); }
        });
    }
    void rangeMenu (double a, double b, te::AudioTrack* t)
    {
        juce::PopupMenu m;
        m.addSectionHeader (timeString (a, false) + " - " + timeString (b, false));
        m.addSubMenu ("Mark as a song section", sectionsSubMenu());
        m.addItem (2, "Add a note for Claude...");
        m.addItem (3, "Loop it");
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, a, b, t] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (safe->handleSectionChoice (r, a, b)) return;
            if (r == 2) safe->addNoteAt (a, b, t);
            if (r == 3) { safe->session.setLoop (a, b); safe->session.setLooping (true); safe->repaintAll(); }
        });
    }
    void highlightMenu (te::AudioTrack* t, double a, double b)
    {
        if (t == nullptr) { rangeMenu (a, b, nullptr); return; }
        juce::PopupMenu m, fx;
        m.addSectionHeader (t->getName() + ":  " + timeString (a, false) + " - " + timeString (b, false));
        const auto& types = effectTypes();
        // the ones that ring on first: reverb and echo on a phrase
        const juce::StringArray first { "reverb", "delay", "chorus", "flanger", "phaser", "saturation", "trim" };
        for (int i = 0; i < (int) types.size(); ++i)
            if (first.contains (types[(size_t) i].kind)) fx.addItem (100 + i, juce::String (types[(size_t) i].kind) == "trim" ? juce::String ("Level (louder or quieter)") : juce::String (types[(size_t) i].display));
        fx.addSeparator();
        for (int i = 0; i < (int) types.size(); ++i)
            if (! first.contains (types[(size_t) i].kind)) fx.addItem (100 + i, types[(size_t) i].display);
        m.addSubMenu ("Effect on just this part", fx);
        m.addSubMenu ("Mark as a song section", sectionsSubMenu());
        m.addItem (2, "Add a note for Claude...");
        m.addItem (3, "Loop it");
        m.addSeparator();
        m.addItem (4, "Clear the highlight");
        juce::Component::SafePointer<DawView> safe (this);
        te::AudioTrack::Ptr track (t);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, track, a, b] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (safe->handleSectionChoice (r, a, b)) return;
            if (r >= 100 && r < 100 + (int) effectTypes().size()) { safe->addSectionEffect (*track, effectTypes()[(size_t) r - 100].kind, a, b); return; }
            if (r == 2) safe->addNoteAt (a, b, track.get());
            if (r == 3) { safe->session.setLoop (a, b); safe->session.setLooping (true); }
            if (r == 4) safe->view.hlTrack = nullptr;
            safe->repaintAll();
        });
    }
public:
    /** An effect on part of a track: only that part feeds it (a reverb's or echo's tail rings on after it). */
    void addSectionEffect (te::AudioTrack& t, const juce::String& kind, double a, double b)
    {
        session.edit().getUndoManager().beginNewTransaction ("Effect on a part");
        auto* fx = Session::addEffect (t, kind);
        if (fx == nullptr) return;
        fx->setSections ({ { a, b } });
        const juce::StringArray wet { "reverb", "delay", "chorus", "flanger", "phaser" };
        if (wet.contains (kind)) fx->set (fx->indexOf ("mix"), 0.35f);   // clearly there: it's what was asked for
        if (kind == "trim") fx->set (fx->indexOf ("gain_db"), 3.0f);
        selectTrack (&t);   // the highlight stays, so you see where it went (a click elsewhere clears it)
        needsRefresh = true;
        repaintAll();
    }
private:
    void sectionMenu (juce::ValueTree sec)
    {
        juce::PopupMenu m;
        const double a = sec["start"], b = sec["end"];
        m.addSectionHeader (sec["name"].toString() + ":  " + timeString (a, false) + " - " + timeString (b, false));
        if (sec["directions"].toString().isNotEmpty()) m.addItem (-1, "\"" + sec["directions"].toString() + "\"", false);
        {   // the whole mix louder or quieter in this section
            juce::PopupMenu lv;
            const double g = Session::sectionGainDb (sec);
            for (int d : { 3, 2, 1, -1, -2, -3 })
                lv.addItem (10 + d, (d > 0 ? "+" : "") + juce::String (d) + " dB", true, std::abs (g - d) < 0.01);
            lv.addSeparator();
            lv.addItem (10, "No change (0 dB)", std::abs (g) > 0.01, std::abs (g) <= 0.01);
            m.addSubMenu ("Level" + (std::abs (g) > 0.01 ? juce::String ("  (") + (g > 0 ? "+" : "") + juce::String (g, 0) + " dB)" : juce::String()), lv);
        }
        m.addItem (1, "Special instructions for Claude...");
        m.addItem (2, "Rename...");
        m.addItem (3, "Loop it");
        m.addItem (4, "Add a note for Claude here...");
        m.addSeparator();
        m.addItem (5, "Remove the section");
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, sec, a, b] (int r) mutable
        {
            if (safe == nullptr || r <= 0) return;
            auto& um = safe->session.edit().getUndoManager();
            if (r == 1)
                safe->askText ("Directions: " + sec["name"].toString(), "What should happen in this section? Claude follows them (for example: "
                               "\"chorus +2 dB\", \"vocal up 1 dB\", \"more delay on the lead\", \"drums hit harder\").",
                               sec["directions"].toString(), [safe, sec] (juce::String d) mutable
                               {
                                   if (safe == nullptr) return;
                                   safe->session.edit().getUndoManager().beginNewTransaction ("Directions");
                                   sec.setProperty ("directions", d, &safe->session.edit().getUndoManager());
                                   safe->repaintAll();
                               }, true);
            if (r == 2)
                safe->askText ("Rename section", "Its name:", sec["name"].toString(), [safe, sec] (juce::String n) mutable
                {
                    if (safe == nullptr || n.isEmpty()) return;
                    safe->session.edit().getUndoManager().beginNewTransaction ("Rename section");
                    sec.setProperty ("name", n, &safe->session.edit().getUndoManager());
                    safe->repaintAll();
                });
            if (r == 3) { safe->session.setLoop (a, b); safe->session.setLooping (true); }
            if (r == 4) safe->addNoteAt (a, b, nullptr);
            if (r == 5) { um.beginNewTransaction ("Remove section"); safe->session.sectionsTree().removeChild (sec, &um); safe->session.syncSectionLevels(); }
            if (r >= 7 && r <= 13)
            {
                um.beginNewTransaction ("Section level");
                safe->session.setSectionGainDb (sec, (double) (r - 10));
            }
            safe->repaintAll();
        });
    }
    void noteMenu (juce::ValueTree note)
    {
        juce::PopupMenu m;
        m.addSectionHeader (timeString ((double) note["start"], false) + ((bool) note["done"] ? "  (done)" : ""));
        m.addItem (-1, "\"" + note["text"].toString() + "\"", false);
        m.addItem (1, (bool) note["done"] ? "Not done yet" : "Mark done");
        m.addItem (2, "Edit...");
        m.addItem (3, "Delete the note");
        juce::Component::SafePointer<DawView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, note] (int r) mutable
        {
            if (safe == nullptr || r <= 0) return;
            auto& um = safe->session.edit().getUndoManager();
            if (r == 1) { um.beginNewTransaction ("Note"); note.setProperty ("done", ! (bool) note["done"], &um); }
            if (r == 2)
                safe->askText ("Note for Claude", "What should change here?", note["text"].toString(), [safe, note] (juce::String tx) mutable
                {
                    if (safe == nullptr || tx.isEmpty()) return;
                    safe->session.edit().getUndoManager().beginNewTransaction ("Note");
                    note.setProperty ("text", tx, &safe->session.edit().getUndoManager());
                    safe->repaintAll();
                });
            if (r == 3) { um.beginNewTransaction ("Delete note"); safe->session.notesTree().removeChild (note, &um); }
            safe->repaintAll();
        });
    }

    juce::String sessionName() const
    {
        return session.file() == juce::File() ? juce::String ("UNTITLED") : session.file().getFileNameWithoutExtension().toUpperCase();
    }

    /** Every minute while there are unsaved changes (and nothing is working): a copy, in case Crucible stops. */
    juce::uint32 lastAutosaveMs = juce::Time::getMillisecondCounter();
    void autosaveTick()
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (now - lastAutosaveMs < 60000) return;
        lastAutosaveMs = now;
        if (autoMix.isRunning() || session.tracks().isEmpty()) return;
        if (! session.edit().hasChangedSinceSaved() && session.file() != juce::File()) return;
        session.autosave();
    }
    void togglePlay()
    {
        startedByHold = false;   // play/stop now belongs to you
        auto& tr = session.transport();
        if (tr.isPlaying()) tr.stop (false, false);
        else { previewPlayer.stop(); tr.play (false); }   // a suggestion's preview stops when the song plays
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
            const auto was = session.activeReference();
            for (auto& f : fc.getResults()) session.addReference (f);
            refLane.refresh();
            if (! fc.getResults().isEmpty()) referenceChanged (was);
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
        if (workingNote()) return;
        session.transport().stop (false, false);
        NewProjectFlow::run (this, session, false, chooser, [this] (bool) { repaint(); });
    }
    void openSession()
    {
        if (workingNote()) return;
        chooser = std::make_unique<juce::FileChooser> ("Open a project", lastFolder(), "*.crucible;*.cdsession");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File() && ! session.open (fc.getResult()))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Open", "That session couldn't be opened.");
            repaint();
        });
    }
public:
    /** Quitting an untitled session with "Save As...": it becomes a project, then Crucible quits. */
    void saveFromQuit()
    {
        NewProjectFlow::run (this, session, true, chooser, [] (bool ok) { if (ok) juce::JUCEApplication::getInstance()->quit(); });
    }
private:
    void saveSession (bool forceChoose)
    {
        if (workingNote()) return;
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
        chooser = std::make_unique<juce::FileChooser> ("Add stems (lossless: WAV, AIFF, FLAC, CAF)", lastFolder(), "*.wav;*.aif;*.aiff;*.flac;*.caf");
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
        auto* sel = new juce::AudioDeviceSelectorComponent (engine.getDeviceManager().deviceManager, 0, 0, 0, 2, false, false, true, false);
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
    MasteringPage masterPage { session, autoMix, control };
public:
    /** The mastering page in place of the tracks (or back to them). */
    void showMasterPage (bool show)
    {
        if (show) { masterPage.setVisible (true); masterPage.toFront (false); masterPage.opened(); working.toFront (false); }
        else masterPage.setVisible (false);
        resized();
    }
    bool masterPageShown() const { return masterPage.isVisible(); }
    MasteringPage& getMasterPage() { return masterPage; }
private:
    void startMaster()
    {
        try { autoMix.start ("master"); working.showNow (true); }
        catch (const std::exception& e) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "CDMC Crucible", e.what()); }
        stageBar.refresh();
    }
    ReferencePlayer refPlayer { engine };
    PreviewPlayer previewPlayer { engine };   // the reference suggestions' PLAY
    SidePanel side { session };
    ChainPanel& chainPanel = side.getChain();
    ReferenceLane refLane { session, view, refPlayer };
    MeterBar meters { refPlayer.output() };
    SpectrumView spectrum { refPlayer.output() };
    WorkingOverlay working { autoMix };
    juce::Viewport viewport;
    juce::ScrollBar hbar { false };
    juce::Slider zoom;
    HoldButton beforeBtn { "BEFORE" }, refBtn { "REF" };
    juce::TextButton masterBtn { "MASTER BUS" }, foldersBtn { "BUS" };
    ReferencePlayer::Which heldWhich = ReferencePlayer::live;
    int heldKey = 0;
    bool startedByHold = false, beforeDirty = true;
    juce::TextButton audioBtn { "AUDIO" }, snapBtn { "SNAP" }, addBtn { "ADD STEMS" };
    IconButton undoBtn { "Undo", IconButton::undo }, redoBtn { "Redo", IconButton::redo };
    int undoTick = 0;
    void updateUndo()
    {
        auto& um = session.edit().getUndoManager();
        const bool u = um.canUndo(), r = um.canRedo();
        if (u != undoBtn.isEnabled()) undoBtn.setEnabled (u);
        if (r != redoBtn.isEnabled()) redoBtn.setEnabled (r);
        const auto ut = "Undo" + (u && um.getUndoDescription().isNotEmpty() ? ": " + um.getUndoDescription() : juce::String()) + " (Cmd/Ctrl+Z)";
        const auto rt = "Redo" + (r && um.getRedoDescription().isNotEmpty() ? ": " + um.getRedoDescription() : juce::String()) + " (Cmd/Ctrl+Shift+Z)";
        if (undoBtn.getTooltip() != ut) undoBtn.setTooltip (ut);
        if (redoBtn.getTooltip() != rt) redoBtn.setTooltip (rt);
    }
    IconButton toStartBtn { "Back to the start", IconButton::toStart }, stopBtn { "Stop", IconButton::stop },
               playBtn { "Play", IconButton::play }, loopBtn { "Loop", IconButton::loop };
    juce::Image logo, logoC, logoWord;
    float bassPump = 0.0f;   // the C's swell with the low end of what you hear (0..1)
    UpdateLamp updateLamp;
    juce::Rectangle<int> clockArea, aiArea, logoArea, sigArea, tempoArea, keyArea, meterArea, hoverArea, byline;
    int logoColW = 300;
    std::unique_ptr<TempoKeyJob> tkJob;
    juce::String tkSignature;
    int tkTick = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ValueTree watched;
    bool needsRebuild = false, needsRefresh = false, dropping = false, dropOnRef = false, aiShown = false, wasRunning = false;
    juce::String activity;
    bool activityOk = true;
    juce::uint32 activityUntil = 0;
    te::AudioTrack* dropLane = nullptr;
};
} // namespace cdd
