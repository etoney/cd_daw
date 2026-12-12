#pragma once
// The Castle Danger Mix System look: dark navy glass panels, neon teal > blue > purple > pink accents, glowing ring
// gauges and clean type. Every Mix System plugin draws with this, so they read as one system.
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>

namespace neo
{
// ---- colours
const juce::Colour bg        { 0xff070b16 };   // window
const juce::Colour bgTop     { 0xff0d1426 };
const juce::Colour panel     { 0xff0f1729 };   // panel fill
const juce::Colour panelHi   { 0xff142039 };
const juce::Colour well      { 0xff0a1020 };   // inset (charts, lists)
const juce::Colour edge      { 0xff1e2a47 };   // panel border
const juce::Colour edgeHi    { 0xff2c3d66 };
const juce::Colour text      { 0xffe7ecff };
const juce::Colour textDim   { 0xff8d99bd };
const juce::Colour textFaint { 0xff56638a };
const juce::Colour teal      { 0xff2ee6c5 };
const juce::Colour cyan      { 0xff33b8ff };
const juce::Colour blue      { 0xff4a7dff };
const juce::Colour purple    { 0xff8f5bff };
const juce::Colour magenta   { 0xffe04fd2 };
const juce::Colour amber     { 0xfff6bb45 };
const juce::Colour good      { 0xff38e08c };
const juce::Colour bad       { 0xffff5470 };

// the accent for a value 0..1 along the system gradient (teal > blue > purple > pink)
inline juce::Colour accent (float t)
{
    t = juce::jlimit (0.0f, 1.0f, t);
    const juce::Colour stops[] { teal, cyan, blue, purple, magenta };
    const float x = t * 4.0f;
    const int i = juce::jmin (3, (int) x);
    return stops[i].interpolatedWith (stops[i + 1], x - (float) i);
}

// ---- type
inline juce::Font font (float size, bool bold = false)
{
    return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain)).withExtraKerningFactor (0.01f);
}
inline juce::Font caps (float size, bool bold = true)   // small spaced capitals for labels and panel titles
{
    return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain)).withExtraKerningFactor (0.12f);
}
inline juce::Font light (float size) { return juce::Font (juce::FontOptions (size, juce::Font::plain)).withExtraKerningFactor (0.0f); }

// ---- panels
inline void fillBackground (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setGradientFill (juce::ColourGradient (bgTop, r.getX(), r.getY(), bg, r.getX(), r.getBottom(), false));
    g.fillRect (r);
    // a soft violet and teal haze, like light behind glass
    g.setGradientFill (juce::ColourGradient (purple.withAlpha (0.10f), r.getRight() * 0.85f, r.getY(), purple.withAlpha (0.0f), r.getRight() * 0.5f, r.getHeight() * 0.6f, true));
    g.fillRect (r);
    g.setGradientFill (juce::ColourGradient (teal.withAlpha (0.06f), r.getX() + r.getWidth() * 0.15f, r.getBottom(), teal.withAlpha (0.0f), r.getX() + r.getWidth() * 0.5f, r.getY() + r.getHeight() * 0.4f, true));
    g.fillRect (r);
}

inline void drawPanel (juce::Graphics& g, juce::Rectangle<float> r, float radius = 10.0f, bool raised = true)
{
    if (raised)
    {
        juce::Path p; p.addRoundedRectangle (r, radius);
        juce::DropShadow (juce::Colours::black.withAlpha (0.45f), 14, { 0, 4 }).drawForPath (g, p);
    }
    g.setGradientFill (juce::ColourGradient (panelHi, r.getX(), r.getY(), panel, r.getX(), r.getBottom(), false));
    g.fillRoundedRectangle (r, radius);
    g.setColour (edge);
    g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.035f));   // glass highlight on the top edge
    g.drawLine (r.getX() + radius, r.getY() + 1.0f, r.getRight() - radius, r.getY() + 1.0f, 1.0f);
}

inline void drawWell (juce::Graphics& g, juce::Rectangle<float> r, float radius = 8.0f)
{
    g.setColour (well);
    g.fillRoundedRectangle (r, radius);
    g.setColour (edge.withAlpha (0.8f));
    g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
}

// a panel's title, top left: "MIX ANALYSIS"
inline void drawTitle (juce::Graphics& g, juce::Rectangle<float> panelArea, const juce::String& title, float pad = 16.0f)
{
    g.setColour (text);
    g.setFont (caps (12.5f));
    g.drawText (title, panelArea.reduced (pad, 0).withHeight (38.0f).toNearestInt(), juce::Justification::centredLeft);
}

// a small rounded label: "AUTO", "ACTIVE", "LINKED"
inline void drawPill (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& s, juce::Colour c, bool filled = false)
{
    g.setColour (filled ? c.withAlpha (0.18f) : well);
    g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    g.setColour (c.withAlpha (filled ? 0.9f : 0.5f));
    g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
    g.setColour (filled ? c : textDim);
    g.setFont (caps (juce::jmin (11.0f, r.getHeight() * 0.55f)));
    g.drawText (s, r.toNearestInt(), juce::Justification::centred);
}

inline void drawLamp (juce::Graphics& g, juce::Point<float> c, float r, juce::Colour col, bool on = true)
{
    if (on)
    {
        g.setColour (col.withAlpha (0.25f)); g.fillEllipse (c.x - r * 2.2f, c.y - r * 2.2f, r * 4.4f, r * 4.4f);
        g.setColour (col);
    }
    else g.setColour (textFaint);
    g.fillEllipse (c.x - r, c.y - r, r * 2.0f, r * 2.0f);
}

// ---- the ring gauge: a glowing arc from c0 to c1 over a dark track, value in the middle
inline void drawRing (juce::Graphics& g, juce::Rectangle<float> r, float value01, juce::Colour c0, juce::Colour c1,
                      const juce::String& big, const juce::String& small = {}, float thickness = 0.0f)
{
    const float d = juce::jmin (r.getWidth(), r.getHeight());
    const auto c = r.getCentre();
    const float rad = d * 0.5f - 6.0f;
    const float th = thickness > 0 ? thickness : juce::jmax (4.0f, d * 0.075f);
    const float a0 = -juce::MathConstants<float>::pi * 0.78f, a1 = juce::MathConstants<float>::pi * 0.78f;
    juce::Path track; track.addCentredArc (c.x, c.y, rad, rad, 0, a0, a1, true);
    g.setColour (edge.withAlpha (0.9f));
    g.strokePath (track, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    const float v = juce::jlimit (0.0f, 1.0f, value01);
    if (v > 0.002f)
    {
        juce::Path arc; arc.addCentredArc (c.x, c.y, rad, rad, 0, a0, a0 + (a1 - a0) * v, true);
        juce::ColourGradient grad (c0, c.x - rad, c.y + rad, c1, c.x + rad, c.y - rad, false);
        juce::DropShadow (c1.withAlpha (0.55f), (int) (th * 2.2f), {}).drawForPath (g, [&] { juce::Path p; juce::PathStrokeType (th).createStrokedPath (p, arc); return p; }());
        g.setGradientFill (grad);
        g.strokePath (arc, juce::PathStrokeType (th, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        const float ae = a0 + (a1 - a0) * v - juce::MathConstants<float>::halfPi;
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.fillEllipse (c.x + std::cos (ae) * rad - th * 0.28f, c.y + std::sin (ae) * rad - th * 0.28f, th * 0.56f, th * 0.56f);
    }
    if (big.isNotEmpty())
    {
        g.setColour (text);
        g.setFont (light (d * (small.isNotEmpty() ? 0.25f : 0.28f)));
        g.drawText (big, r.withSizeKeepingCentre (d, d * 0.4f).translated (0, small.isNotEmpty() ? -d * 0.05f : 0).toNearestInt(), juce::Justification::centred);
    }
    if (small.isNotEmpty())
    {
        g.setColour (textDim);
        g.setFont (caps (juce::jmax (8.5f, d * 0.065f), false));
        g.drawText (small, r.withSizeKeepingCentre (d, d * 0.14f).translated (0, d * 0.16f).toNearestInt(), juce::Justification::centred);
    }
}

// a bar meter, bottom up, green > amber > red
inline void drawMeter (juce::Graphics& g, juce::Rectangle<float> r, float level01)
{
    g.setColour (well); g.fillRoundedRectangle (r, 2.0f);
    const float h = r.getHeight() * juce::jlimit (0.0f, 1.0f, level01);
    auto fillR = r.withTop (r.getBottom() - h);
    juce::ColourGradient cg (good, 0, r.getBottom(), bad, 0, r.getY(), false);
    cg.addColour (0.7, amber);
    g.setGradientFill (cg);
    g.fillRoundedRectangle (fillR, 2.0f);
}

// ---- the Castle Danger mark, drawn in the system's neon: a castle in a ring
inline void drawMark (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto c = r.getCentre();
    const float R = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
    juce::ColourGradient ring (teal, c.x - R, c.y + R, purple, c.x + R, c.y - R, false);
    g.setGradientFill (ring);
    g.drawEllipse (r.reduced (1.5f), 2.0f);
    const auto in = r.reduced (R * 0.28f);
    const float x0 = in.getX(), y0 = in.getY(), w = in.getWidth(), h = in.getHeight();
    auto X = [&] (float f) { return x0 + f * w; };
    auto Y = [&] (float f) { return y0 + f * h; };
    juce::Path p;
    p.addRectangle (X (0.05f), Y (0.45f), X (0.28f) - X (0.05f), Y (0.98f) - Y (0.45f));
    p.addRectangle (X (0.72f), Y (0.45f), X (0.95f) - X (0.72f), Y (0.98f) - Y (0.45f));
    p.addRectangle (X (0.36f), Y (0.28f), X (0.64f) - X (0.36f), Y (0.98f) - Y (0.28f));
    p.addRectangle (X (0.28f), Y (0.6f), X (0.72f) - X (0.28f), Y (0.98f) - Y (0.6f));
    p.addTriangle (X (0.05f), Y (0.45f), X (0.165f), Y (0.22f), X (0.28f), Y (0.45f));
    p.addTriangle (X (0.72f), Y (0.45f), X (0.835f), Y (0.22f), X (0.95f), Y (0.45f));
    p.addTriangle (X (0.36f), Y (0.28f), X (0.5f), Y (0.04f), X (0.64f), Y (0.28f));
    p.setUsingNonZeroWinding (true);
    g.setGradientFill (ring);
    g.fillPath (p);
    g.setColour (bg);
    g.fillRoundedRectangle (X (0.44f), Y (0.76f), X (0.56f) - X (0.44f), Y (0.98f) - Y (0.76f), w * 0.05f);
}

// ---- the product title: "MIX" in the gradient, then the name: MIX BUS, MIX VOCALS...
inline void drawLogo (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& first, const juce::String& second, const juce::String& sub)
{
    const float h = r.getHeight();
    auto f1 = font (h * 0.62f, true).withExtraKerningFactor (0.02f);
    auto f2 = light (h * 0.62f).withExtraKerningFactor (0.04f);
    juce::GlyphArrangement ga; ga.addLineOfText (f1, first, 0, 0);
    const float w1 = ga.getBoundingBox (0, -1, true).getWidth();
    auto top = r.removeFromTop (h * 0.72f);
    g.setGradientFill (juce::ColourGradient (cyan, top.getX(), top.getY(), purple, top.getX() + w1, top.getBottom(), false));
    g.setFont (f1);
    g.drawText (first, top.withWidth (w1 + 4).toNearestInt(), juce::Justification::centredLeft);
    g.setColour (text);
    g.setFont (f2);
    g.drawText (second, top.withTrimmedLeft (w1 + h * 0.18f).toNearestInt(), juce::Justification::centredLeft);
    g.setColour (textDim);
    g.setFont (caps (h * 0.17f, false).withExtraKerningFactor (0.32f));
    g.drawText (sub, r.toNearestInt(), juce::Justification::topLeft);
}

//==============================================================================
// Controls: ring knobs, rounded buttons, dark combo boxes. A slider's ring colours come from its properties
// "accent0" / "accent1" (ARGB ints); a button glows in "accent" when on.
class LookAndFeel : public juce::LookAndFeel_V4
{
public:
    LookAndFeel()
    {
        setColour (juce::ResizableWindow::backgroundColourId, bg);
        setColour (juce::Label::textColourId, text);
        setColour (juce::Slider::textBoxTextColourId, text);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::TextButton::textColourOffId, text);
        setColour (juce::TextButton::textColourOnId, text);
        setColour (juce::ComboBox::textColourId, text);
        setColour (juce::ComboBox::backgroundColourId, well);
        setColour (juce::ComboBox::outlineColourId, edge);
        setColour (juce::PopupMenu::backgroundColourId, panel);
        setColour (juce::PopupMenu::textColourId, text);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, blue.withAlpha (0.35f));
        setColour (juce::PopupMenu::highlightedTextColourId, text);
        setColour (juce::TooltipWindow::backgroundColourId, panelHi);
        setColour (juce::TooltipWindow::textColourId, text);
        setColour (juce::TooltipWindow::outlineColourId, edgeHi);
        setColour (juce::ScrollBar::thumbColourId, edgeHi);
        setColour (juce::TextEditor::backgroundColourId, well);
        setColour (juce::TextEditor::textColourId, text);
        setColour (juce::TextEditor::outlineColourId, edge);
        setColour (juce::TextEditor::focusedOutlineColourId, cyan);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider& s) override
    {
        auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
        const auto c0 = juce::Colour ((juce::uint32) (juce::int64) s.getProperties().getWithDefault ("accent0", (juce::int64) teal.getARGB()));
        const auto c1 = juce::Colour ((juce::uint32) (juce::int64) s.getProperties().getWithDefault ("accent1", (juce::int64) cyan.getARGB()));
        drawRing (g, r, pos, s.isEnabled() ? c0 : textFaint, s.isEnabled() ? c1 : textFaint, {}, {}, juce::jmax (3.0f, juce::jmin (r.getWidth(), r.getHeight()) * 0.07f));
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider::SliderStyle st, juce::Slider& s) override
    {
        if (st != juce::Slider::LinearVertical) { LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, 0, 0, st, s); return; }
        const float cx = (float) x + (float) w * 0.5f;
        g.setColour (well); g.fillRoundedRectangle (cx - 2.0f, (float) y, 4.0f, (float) h, 2.0f);
        const float mid = (float) y + (float) h * 0.5f;
        g.setGradientFill (juce::ColourGradient (teal, cx, (float) (y + h), purple, cx, (float) y, false));
        g.fillRect (juce::Rectangle<float> (cx - 2.0f, juce::jmin (mid, pos), 4.0f, std::abs (pos - mid)));
        const auto thumb = juce::Rectangle<float> ((float) x + (float) w * 0.2f, pos - 5.0f, (float) w * 0.6f, 10.0f);
        g.setColour (juce::Colour (0xffcfd6ea)); g.fillRoundedRectangle (thumb, 2.5f);
        g.setColour (bg); g.drawLine (thumb.getX() + 3, pos, thumb.getRight() - 3, pos, 1.0f);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const float rad = juce::jmin (8.0f, r.getHeight() * 0.3f);
        const bool primary = (bool) b.getProperties().getWithDefault ("primary", false);
        const bool danger = (bool) b.getProperties().getWithDefault ("danger", false);
        const bool on = b.getToggleState();
        if (primary && b.isEnabled())
        {
            juce::Path p; p.addRoundedRectangle (r, rad);
            juce::DropShadow (purple.withAlpha (over ? 0.6f : 0.4f), 16, {}).drawForPath (g, p);
            g.setGradientFill (juce::ColourGradient (purple.brighter (down ? -0.1f : over ? 0.15f : 0.0f), r.getX(), r.getY(), blue, r.getRight(), r.getBottom(), false));
            g.fillRoundedRectangle (r, rad);
            g.setColour (juce::Colours::white.withAlpha (0.18f)); g.drawRoundedRectangle (r, rad, 1.0f);
            return;
        }
        const auto acc = danger ? bad : juce::Colour ((juce::uint32) (juce::int64) b.getProperties().getWithDefault ("accent", (juce::int64) cyan.getARGB()));
        g.setColour (on ? acc.withAlpha (0.16f) : (over ? panelHi.brighter (0.08f) : well));
        g.fillRoundedRectangle (r, rad);
        g.setColour (on ? acc.withAlpha (0.9f) : (danger ? bad.withAlpha (0.55f) : (over ? edgeHi : edge)));
        g.drawRoundedRectangle (r, rad, on ? 1.4f : 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const bool primary = (bool) b.getProperties().getWithDefault ("primary", false);
        const bool danger = (bool) b.getProperties().getWithDefault ("danger", false);
        g.setColour (! b.isEnabled() ? textFaint : primary ? juce::Colours::white : danger ? bad : (b.getToggleState() ? text : text.withAlpha (0.88f)));
        const float fh = juce::jmin (primary ? 17.0f : 12.5f, (float) b.getHeight() * 0.5f);
        g.setFont (caps (fh, primary));
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (6, 2), juce::Justification::centred, 1, 0.7f);
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const bool on = b.getToggleState();
        const auto acc = juce::Colour ((juce::uint32) (juce::int64) b.getProperties().getWithDefault ("accent", (juce::int64) teal.getARGB()));
        const float rad = juce::jmin (8.0f, r.getHeight() * 0.3f);
        g.setColour (on ? acc.withAlpha (0.14f) : (over ? panelHi : well));
        g.fillRoundedRectangle (r, rad);
        g.setColour (on ? acc.withAlpha (0.85f) : edge);
        g.drawRoundedRectangle (r, rad, 1.0f);
        drawLamp (g, { r.getX() + 13.0f, r.getCentreY() }, 3.5f, acc, on);
        g.setColour (on ? text : textDim);
        g.setFont (caps (juce::jmin (12.5f, r.getHeight() * 0.48f)));
        g.drawFittedText (b.getButtonText(), r.withTrimmedLeft (24.0f).toNearestInt(), juce::Justification::centredLeft, 1, 0.7f);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override
    {
        auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
        g.setColour (well); g.fillRoundedRectangle (r, 6.0f);
        g.setColour (box.isMouseOver (true) ? edgeHi : edge); g.drawRoundedRectangle (r, 6.0f, 1.0f);
        juce::Path arrow; const float ax = (float) w - 15.0f, ay = (float) h * 0.5f;
        arrow.startNewSubPath (ax - 4, ay - 2); arrow.lineTo (ax, ay + 2); arrow.lineTo (ax + 4, ay - 2);
        g.setColour (textDim); g.strokePath (arrow, juce::PathStrokeType (1.5f));
    }
    juce::Font getComboBoxFont (juce::ComboBox&) override { return font (13.5f); }
    juce::Font getPopupMenuFont() override { return font (14.0f); }
    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return caps (juce::jmin (12.5f, (float) h * 0.5f)); }
    juce::Label* createSliderTextBox (juce::Slider& s) override
    {
        auto* l = LookAndFeel_V4::createSliderTextBox (s);
        l->setFont (font (12.5f));
        l->setColour (juce::Label::textColourId, text);
        l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
        return l;
    }
    void drawTooltip (juce::Graphics& g, const juce::String& t, int w, int h) override
    {
        auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h);
        g.setColour (panelHi); g.fillRoundedRectangle (r, 6.0f);
        g.setColour (edgeHi); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
        g.setColour (text); g.setFont (font (13.0f));
        g.drawFittedText (t, juce::Rectangle<int> (w, h).reduced (10, 6), juce::Justification::centredLeft, 20, 1.0f);
    }
    juce::Rectangle<int> getTooltipBounds (const juce::String& t, juce::Point<int> pos, juce::Rectangle<int> parent) override
    {
        juce::AttributedString as; as.append (t, font (13.0f));
        juce::TextLayout tl; tl.createLayout (as, 380.0f);
        const int w = (int) tl.getWidth() + 24, h = (int) tl.getHeight() + 16;
        return juce::Rectangle<int> (pos.x > parent.getCentreX() ? pos.x - w - 8 : pos.x + 12, pos.y + 18, w, h).constrainedWithin (parent);
    }
    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        g.fillAll (panel);
        g.setColour (edgeHi); g.drawRect (0, 0, w, h, 1);
    }
    void drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int thumbStart, int thumbSize, bool over, bool) override
    {
        auto t = vertical ? juce::Rectangle<float> ((float) x + (float) w * 0.3f, (float) thumbStart, (float) w * 0.4f, (float) thumbSize)
                          : juce::Rectangle<float> ((float) thumbStart, (float) y + (float) h * 0.3f, (float) thumbSize, (float) h * 0.4f);
        g.setColour (over ? textFaint : edgeHi); g.fillRoundedRectangle (t, 2.0f);
    }
};
} // namespace neo
