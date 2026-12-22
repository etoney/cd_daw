#pragma once
// Pieces of Crucible's header and track headers: the transport's icon buttons, the LCD readouts, the L/R meter and
// the little pictures for each kind of track.
#include "NeonTheme.h"
#include "CDUpdate.h"

namespace cdd
{
/** A transport button with a drawn icon: back to the start, stop, play (big, red, lit) or loop. */
class IconButton : public juce::Button
{
public:
    enum Icon { toStart, stop, play, loop, undo, redo };
    IconButton (const juce::String& name, Icon i) : juce::Button (name), icon (i) {}
    bool lit = false;   // play: playing; loop: looping

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (icon == play ? 6.0f : 1.0f);
        if (icon == play)
        {   // a round red button that glows (brighter while playing)
            const float d = juce::jmin (r.getWidth(), r.getHeight());
            auto c = r.withSizeKeepingCentre (d, d);
            juce::Path p; p.addEllipse (c);
            juce::DropShadow (neo::red.withAlpha (lit ? 0.85f : over ? 0.6f : 0.45f), lit ? 18 : 12, {}).drawForPath (g, p);
            g.setGradientFill (juce::ColourGradient (juce::Colour (lit || over ? 0xffff5a5f : 0xfff0393f), c.getCentreX(), c.getY(),
                                                     juce::Colour (down ? 0xff7a0c10 : 0xff9b1217), c.getCentreX(), c.getBottom(), false));
            g.fillEllipse (c);
            g.setColour (juce::Colour (0xffff7a7e)); g.drawEllipse (c.reduced (0.5f), 1.0f);
            g.setColour (juce::Colours::white.withAlpha (0.22f));
            g.fillEllipse (c.reduced (d * 0.18f, 0).withHeight (d * 0.32f).translated (0, d * 0.06f));
            g.setColour (juce::Colours::white);
            if (lit)
            {   // playing: pause bars
                const float w = d * 0.12f, h = d * 0.36f;
                g.fillRoundedRectangle (c.getCentreX() - w * 1.6f, c.getCentreY() - h / 2, w, h, 1.5f);
                g.fillRoundedRectangle (c.getCentreX() + w * 0.6f, c.getCentreY() - h / 2, w, h, 1.5f);
            }
            else
            {
                juce::Path tri;
                const float s = d * 0.2f;
                tri.addTriangle (c.getCentreX() - s * 0.75f, c.getCentreY() - s, c.getCentreX() - s * 0.75f, c.getCentreY() + s, c.getCentreX() + s * 1.1f, c.getCentreY());
                g.fillPath (tri);
            }
            return;
        }
        neo::drawGloss (g, r, 7.0f, over, down);
        if (icon == loop && lit)
        {
            g.setColour (neo::red.withAlpha (0.18f)); g.fillRoundedRectangle (r, 7.0f);
            g.setColour (neo::teal.withAlpha (0.9f)); g.drawRoundedRectangle (r, 7.0f, 1.2f);
        }
        auto ic = r.withSizeKeepingCentre (14.0f, 14.0f);
        g.setColour (icon == loop && lit ? neo::teal : neo::text);
        switch (icon)
        {
            case toStart:
            {
                g.fillRect (ic.getX() + 1.0f, ic.getY() + 1.0f, 2.0f, 12.0f);
                juce::Path p; p.addTriangle (ic.getRight() - 1.0f, ic.getY() + 1.0f, ic.getRight() - 1.0f, ic.getBottom() - 1.0f, ic.getX() + 3.5f, ic.getCentreY());
                g.fillPath (p);
                break;
            }
            case stop: g.fillRoundedRectangle (ic.reduced (2.0f), 1.5f); break;
            case loop:
            {
                juce::Path p;
                auto a = ic.reduced (0.5f, 2.5f);
                p.addRoundedRectangle (a.getX(), a.getY(), a.getWidth(), a.getHeight(), 3.5f);
                g.strokePath (p, juce::PathStrokeType (1.6f));
                juce::Path head; const float hx = a.getCentreX() + 1.0f, hy = a.getY();
                head.addTriangle (hx - 1.0f, hy - 3.2f, hx - 1.0f, hy + 3.2f, hx + 3.5f, hy);
                g.fillPath (head);
                break;
            }
            case undo:
            case redo:
            {   // a curved arrow: back (undo) or forward (redo)
                if (! isEnabled()) g.setColour (neo::textFaint);
                juce::Path p;
                const bool back = icon == undo;
                const float cx = ic.getCentreX(), cy = ic.getCentreY() + 2.0f, rr = 5.0f;
                p.addCentredArc (cx, cy, rr, rr, 0.0f, back ? -juce::MathConstants<float>::halfPi * 1.6f : juce::MathConstants<float>::halfPi * 1.6f,
                                 back ? juce::MathConstants<float>::halfPi * 0.9f : -juce::MathConstants<float>::halfPi * 0.9f, true);
                g.strokePath (p, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                juce::Path head;
                const float hx = back ? cx - rr * 0.95f : cx + rr * 0.95f, hy = cy - rr * 0.35f;
                head.addTriangle (hx - 3.5f, hy - 1.0f, hx + 3.5f, hy - 1.0f, hx, hy + 4.0f);
                if (back) head.applyTransform (juce::AffineTransform::rotation (-0.5f, hx, hy));
                else head.applyTransform (juce::AffineTransform::rotation (0.5f, hx, hy));
                g.fillPath (head);
                break;
            }
            case play: break;
        }
    }
private:
    Icon icon;
};

/** The update lamp, in Crucible's look: hidden until castledangermusic.com lists a newer build; click it for the
    download page. The check itself is the one every Castle Danger plugin shares (CDUpdate.h, once a day). */
class UpdateLamp : public juce::Component, private juce::Timer
{
public:
    static juce::String currentVersion()
    {
        const juce::String build (CD_DAW_BUILD);
        return build.containsOnly ("0123456789") && build.isNotEmpty() ? juce::String (CD_DAW_VERSION) + "." + build : juce::String();
    }
    UpdateLamp()
    {
        setVisible (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        const auto current = currentVersion();
        if (current.isEmpty()) return;   // a build of your own (and the tests): nothing to compare, the site isn't asked
        cdupdate::checkEveryHours() = 0.05;   // every time Crucible starts (3 minutes: not twice for a quick restart)
        checker = cdupdate::Checker::get();
        juce::Component::SafePointer<UpdateLamp> safe (this);
        checker->whenReady ([safe, current] (const juce::var& m)
        {
            if (safe != nullptr) safe->show (cdupdate::evaluate (m, "crucible", current, "https://castledangermusic.com/project/crucible/"));
        });
    }
    static constexpr int width = 168;
    /** The download: the page's download section (the site lists each build's Mac and Windows files there). */
    juce::String downloadUrl() const { return result.url.contains ("#") ? result.url : result.url + "#download"; }
    void showForTesting (const juce::String& v) { show ({ v, "https://castledangermusic.com/project/crucible/" }); }
    const cdupdate::Result& getResult() const { return result; }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float pulse = 0.5f + 0.5f * std::sin (phase), glow = hover ? 1.0f : 0.55f + 0.45f * pulse;
        g.setColour (juce::Colour (0xff1a0c0d)); g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        g.setColour (neo::red.withAlpha (hover ? 0.95f : 0.5f + 0.3f * pulse)); g.drawRoundedRectangle (r, r.getHeight() * 0.5f, 1.0f);
        const float d = r.getHeight() - 6.0f;
        neo::drawLamp (g, { r.getX() + 4.0f + d * 0.5f, r.getCentreY() }, d * 0.5f, neo::teal.withAlpha (0.4f + 0.6f * glow), true);
        g.setFont (neo::caps (9.5f)); g.setColour (neo::text.withAlpha (hover ? 1.0f : 0.9f));
        auto words = r.withTrimmedLeft (d + 10.0f).withTrimmedRight (8.0f).toNearestInt();
        g.drawText ("UPDATE AVAILABLE", words, juce::Justification::centredLeft, true);
        g.setColour ((hover ? neo::cyan : neo::textFaint)); g.setFont (neo::caps (8.0f));
        g.drawText ("B" + result.latest.fromLastOccurrenceOf (".", false, false) + " >", words, juce::Justification::centredRight, true);
    }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = false; repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (result.available() && getLocalBounds().contains (e.getPosition())) juce::URL (downloadUrl()).launchInDefaultBrowser();
    }
    std::function<void()> onShown;
private:
    void show (const cdupdate::Result& r)
    {
        result = r;
        setVisible (r.available());
        setTooltip (r.available() ? "Build " + r.latest.fromLastOccurrenceOf (".", false, false) + " is on castledangermusic.com: click to download it" : juce::String());
        if (r.available()) startTimerHz (20); else stopTimer();
        if (onShown) onShown();
        repaint();
    }
    void setTooltip (const juce::String& t) { setHelpText (t); setTitle (t); }
    void timerCallback() override { phase += 0.16f; repaint(); }
    std::shared_ptr<cdupdate::Checker> checker;
    cdupdate::Result result;
    float phase = 0;
    bool hover = false;
};

namespace ui
{
inline juce::Font mono (float size, bool bold = true)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), size, bold ? juce::Font::bold : juce::Font::plain));
}

/** An LCD with a small label over its value. */
inline void drawLcd (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& label, const juce::String& value,
                     juce::Colour valueColour = neo::text, float valueSize = 15.0f, bool hover = false)
{
    neo::drawWell (g, r.toFloat(), 6.0f);
    if (hover) { g.setColour (neo::teal.withAlpha (0.5f)); g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 6.0f, 1.0f); }
    auto in = r.reduced (8, 4);
    g.setFont (neo::caps (7.5f)); g.setColour (neo::textFaint);
    g.drawText (label, in.removeFromTop (11), juce::Justification::centred);
    g.setFont (mono (valueSize)); g.setColour (valueColour);
    g.drawText (value, in, juce::Justification::centred, true);
}

/** Two thin bars, left and right, green to amber to red, with -18/-6/0 marks. */
inline void drawStereoMeter (juce::Graphics& g, juce::Rectangle<int> r, float dbL, float dbR)
{
    neo::drawWell (g, r.toFloat(), 5.0f);
    auto in = r.reduced (8, 6).toFloat();
    g.setFont (neo::caps (7.0f));
    auto pos = [] (float db) { return juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f); };
    for (int c = 0; c < 2; ++c)
    {
        auto row = in.removeFromTop (in.getHeight() / (c == 0 ? 2.0f : 1.0f)).reduced (0, 2.0f);
        g.setColour (neo::textFaint);
        g.drawText (c == 0 ? "L" : "R", row.removeFromLeft (10).toNearestInt(), juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xff1e1e22)); g.fillRoundedRectangle (row, 2.0f);
        const float v = pos (c == 0 ? dbL : dbR);
        if (v > 0)
        {
            juce::ColourGradient grad (neo::good, row.getX(), 0, neo::red, row.getRight(), 0, false);
            grad.addColour (pos (-18.0f), neo::good);
            grad.addColour (pos (-6.0f), neo::amber);
            g.setGradientFill (grad);
            g.fillRoundedRectangle (row.withWidth (row.getWidth() * v), 2.0f);
        }
        g.setColour (neo::bg.withAlpha (0.7f));
        for (float m : { -18.0f, -6.0f }) g.fillRect (row.getX() + row.getWidth() * pos (m), row.getY(), 1.0f, row.getHeight());
    }
}

/** A small picture of what's on a track, in its colour. */
inline void drawRoleIcon (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& role, juce::Colour c)
{
    g.setColour (c.withAlpha (0.16f)); g.fillRoundedRectangle (r, 5.0f);
    g.setColour (c.withAlpha (0.5f)); g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
    auto a = r.reduced (r.getWidth() * 0.24f);
    g.setColour (c.brighter (0.3f));
    const juce::PathStrokeType st (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    juce::Path p;
    if (role == "Kick" || role == "Snare" || role == "Toms" || role == "Drums" || role == "Percussion")
    {   // a drum: a shell with a head
        const float h = a.getHeight();
        p.addEllipse (a.getX(), a.getY() + h * 0.12f, a.getWidth(), h * 0.34f);
        p.startNewSubPath (a.getX(), a.getY() + h * 0.29f); p.lineTo (a.getX(), a.getY() + h * 0.8f);
        p.quadraticTo (a.getCentreX(), a.getBottom() + h * 0.12f, a.getRight(), a.getY() + h * 0.8f);
        p.lineTo (a.getRight(), a.getY() + h * 0.29f);
        g.strokePath (p, st);
    }
    else if (role == "Overheads" || role == "Room" || role == "Hi-Hat" || role == "Cymbals")
    {   // a cymbal on a stand
        p.addEllipse (a.getX(), a.getY() + a.getHeight() * 0.18f, a.getWidth(), a.getHeight() * 0.2f);
        p.startNewSubPath (a.getCentreX(), a.getY() + a.getHeight() * 0.38f); p.lineTo (a.getCentreX(), a.getBottom());
        g.strokePath (p, st);
    }
    else if (role.contains ("Guitar") || role == "Bass")
    {   // a pick (the bass's is filled)
        p.startNewSubPath (a.getCentreX(), a.getBottom());
        p.cubicTo (a.getX() - a.getWidth() * 0.1f, a.getY() + a.getHeight() * 0.45f, a.getX(), a.getY(), a.getCentreX(), a.getY());
        p.cubicTo (a.getRight(), a.getY(), a.getRight() + a.getWidth() * 0.1f, a.getY() + a.getHeight() * 0.45f, a.getCentreX(), a.getBottom());
        p.closeSubPath();
        if (role == "Bass") g.fillPath (p); else g.strokePath (p, st);
    }
    else if (role.contains ("Vocal"))
    {   // a microphone
        auto head = a.withWidth (a.getWidth() * 0.5f).withHeight (a.getHeight() * 0.6f).withCentre ({ a.getCentreX(), a.getY() + a.getHeight() * 0.3f });
        p.addRoundedRectangle (head, head.getWidth() * 0.5f);
        p.startNewSubPath (a.getX() + a.getWidth() * 0.12f, a.getY() + a.getHeight() * 0.45f);
        p.quadraticTo (a.getCentreX(), a.getY() + a.getHeight() * 1.0f, a.getRight() - a.getWidth() * 0.12f, a.getY() + a.getHeight() * 0.45f);
        p.startNewSubPath (a.getCentreX(), a.getY() + a.getHeight() * 0.75f); p.lineTo (a.getCentreX(), a.getBottom());
        g.strokePath (p, st);
    }
    else if (role == "Keys" || role == "Piano" || role == "Synth" || role == "Strings")
    {   // keys
        p.addRoundedRectangle (a, 1.5f);
        for (int i = 1; i < 4; ++i) { const float x = a.getX() + a.getWidth() * i / 4.0f; p.startNewSubPath (x, a.getY()); p.lineTo (x, a.getBottom()); }
        g.strokePath (p, st);
        for (int i = 1; i < 4; ++i) if (i != 2) g.fillRect (a.getX() + a.getWidth() * i / 4.0f - 1.5f, a.getY(), 3.0f, a.getHeight() * 0.55f);
    }
    else if (role == "FX")
    {   // a spark
        const auto cx = a.getCentreX(), cy = a.getCentreY(), rr = a.getWidth() * 0.5f;
        for (int i = 0; i < 4; ++i)
        {
            const float ang = juce::MathConstants<float>::pi * 0.25f * (float) i;
            p.startNewSubPath (cx - rr * std::cos (ang), cy - rr * std::sin (ang)); p.lineTo (cx + rr * std::cos (ang), cy + rr * std::sin (ang));
        }
        g.strokePath (p, st);
    }
    else
    {   // a wave
        p.startNewSubPath (a.getX(), a.getCentreY());
        for (int i = 1; i <= 16; ++i)
        {
            const float x = a.getX() + a.getWidth() * i / 16.0f;
            p.lineTo (x, a.getCentreY() - std::sin ((float) i / 16.0f * juce::MathConstants<float>::twoPi * 1.5f) * a.getHeight() * 0.4f);
        }
        g.strokePath (p, st);
    }
}
} // namespace ui
} // namespace cdd
