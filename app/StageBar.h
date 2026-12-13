#pragma once
// The mix flow under the header: MIX -> your turn -> REFINE -> MASTER, with what Crucible is doing now.
#include "AutoMix.h"
#include "NeonTheme.h"

namespace cdd
{
class StageBar : public juce::Component, private juce::Timer
{
public:
    static constexpr int height = 38;

    StageBar (Session& s, AutoMix& a) : session (s), autoMix (a)
    {
        for (auto* b : { &mixBtn, &refineBtn, &masterBtn, &reportBtn }) addAndMakeVisible (*b);
        mixBtn.setColour (juce::TextButton::buttonColourId, neo::teal.withAlpha (0.22f));
        refineBtn.setColour (juce::TextButton::buttonColourId, neo::cyan.withAlpha (0.18f));
        masterBtn.setColour (juce::TextButton::buttonColourId, neo::magenta.withAlpha (0.2f));
        mixBtn.setTooltip ("Mixes the stems toward the reference song: DI tracks muted, drums lined up, gain staging, chains, balance, "
                           "tone and dynamics, pass after pass until it stops getting closer. Ends at -6 dBFS (headroom for mastering).");
        refineBtn.setTooltip ("After your changes: everything you changed stays as you left it, and the rest of the mix is fitted around it.");
        masterBtn.setTooltip ("The mastering chain: tone, glue and a limiter to -9 LUFS (loud rock) with the true peak at -1 dBFS, "
                              "then the master is exported to the project's Bounces folder.");
        reportBtn.setTooltip ("What Crucible did, and why");
        mixBtn.onClick = [this] { go ("mix"); };
        refineBtn.onClick = [this] { go ("refine"); };
        masterBtn.onClick = [this] { go ("master"); };
        reportBtn.onClick = [this] { showReport(); };
        startTimerHz (10);
        refresh();
    }

    std::function<void (const juce::String&)> onStarted;

    void paint (juce::Graphics& g) override
    {
        g.setColour (neo::panel); g.fillRect (getLocalBounds());
        g.setColour (neo::edge); g.drawHorizontalLine (getHeight() - 1, 0, (float) getWidth());
        const auto st = autoMix.stage();
        // the arrows and "your turn" between the buttons
        g.setFont (neo::caps (9.0f));
        auto arrow = [&] (juce::Rectangle<int> r) { g.setColour (neo::textFaint); g.drawText (">", r, juce::Justification::centred); };
        arrow (arrow1); arrow (arrow2); arrow (arrow3);
        const bool yourTurn = st != "stems" && ! autoMix.isRunning();
        g.setColour (yourTurn ? neo::amber : neo::textFaint);
        g.drawText (st == "mastered" ? "MASTERED" : "YOUR TURN", turnArea, juce::Justification::centred);
        // what it's doing
        auto r = statusArea.toFloat();
        neo::drawWell (g, r, 6.0f);
        if (autoMix.isRunning())
        {
            auto bar = r.reduced (3).withWidth ((r.getWidth() - 6) * (float) juce::jlimit (0.0, 1.0, autoMix.progress()));
            g.setColour (neo::teal.withAlpha (0.18f)); g.fillRoundedRectangle (bar, 4.0f);
        }
        g.setFont (neo::font (11.5f));
        juce::String s;
        juce::Colour c = neo::textDim;
        if (autoMix.isRunning()) { s = autoMix.doing(); c = neo::text; }
        else if (autoMix.lastError().isNotEmpty()) { s = "Stopped: " + autoMix.lastError(); c = neo::bad; }
        else if (! autoMix.report().isEmpty()) s = autoMix.report()[autoMix.report().size() - 1];
        else if (session.tracks().isEmpty()) s = "Add stems and a reference song, then press MIX.";
        else if (session.activeReference() == juce::File()) s = "Add a reference song (REF lane, +), then press MIX.";
        else s = st == "stems" ? "Press MIX: Crucible mixes the stems toward the reference." : "Change anything you like, then REFINE or MASTER.";
        g.setColour (c);
        g.drawText (s, statusArea.reduced (10, 0), juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 6);
        auto take = [&r] (int w) { auto x = r.removeFromLeft (w); return x; };
        mixBtn.setBounds (take (70)); arrow1 = take (18);
        turnArea = take (82); arrow2 = take (18);
        refineBtn.setBounds (take (80)); arrow3 = take (18);
        masterBtn.setBounds (take (84));
        r.removeFromLeft (12);
        reportBtn.setBounds (r.removeFromRight (70));
        r.removeFromRight (6);
        statusArea = r;
    }

    void refresh()
    {
        const bool running = autoMix.isRunning(), any = ! session.tracks().isEmpty();
        const auto st = autoMix.stage();
        mixBtn.setEnabled (! running && any);
        refineBtn.setEnabled (! running && any && st != "stems");
        masterBtn.setEnabled (! running && any && st != "stems");
        reportBtn.setEnabled (! autoMix.report().isEmpty());
        mixBtn.setButtonText (running && doingKind == "mix" ? "MIXING" : "MIX");
        refineBtn.setButtonText (running && doingKind == "refine" ? "REFINING" : "REFINE");
        masterBtn.setButtonText (running && doingKind == "master" ? "MASTERING" : "MASTER");
        repaint();
    }

private:
    Session& session;
    AutoMix& autoMix;
    juce::TextButton mixBtn { "MIX" }, refineBtn { "REFINE" }, masterBtn { "MASTER" }, reportBtn { "REPORT" };
    juce::Rectangle<int> arrow1, arrow2, arrow3, turnArea, statusArea;
    juce::String doingKind;

    void go (const juce::String& what)
    {
        try { doingKind = what; autoMix.start (what); if (onStarted) onStarted (what); }
        catch (const std::exception& e)
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "CDMC Crucible", e.what());
        }
        refresh();
    }
    void showReport()
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "What Crucible did",
                                                autoMix.report().joinIntoString ("\n\n"));
    }
    void timerCallback() override { refresh(); }
};
} // namespace cdd
