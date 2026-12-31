#pragma once
// The mix flow under the header: MIX -> your turn -> REFINE -> MASTER, with what Crucible is doing now.
#include "AutoMix.h"
#include "NeonTheme.h"

namespace cdd
{
/** One step of the flow: a numbered badge (a tick once done) and its name; the step you're on is lit red. */
class FlowTab : public juce::Button
{
public:
    enum State { upcoming, current, done };
    FlowTab (const juce::String& n, int num) : juce::Button (n), number (num) {}
    State state = upcoming;
    juce::String label;
    bool clickable = true;

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        over = over && clickable && isEnabled();
        if (state == current) neo::drawRedGloss (g, r, 7.0f, true, over);
        else neo::drawGloss (g, r, 7.0f, over, down && clickable);
        auto badge = r.removeFromLeft (r.getHeight()).reduced (6.0f);
        const auto bc = state == current ? juce::Colours::white : state == done ? neo::good : neo::textFaint;
        if (state == done) { g.setColour (neo::good.withAlpha (0.18f)); g.fillEllipse (badge); }
        g.setColour (bc.withAlpha (state == current ? 0.95f : 0.8f)); g.drawEllipse (badge.reduced (0.5f), 1.2f);
        if (state == done)
        {
            juce::Path tick;
            tick.startNewSubPath (badge.getX() + badge.getWidth() * 0.28f, badge.getCentreY());
            tick.lineTo (badge.getX() + badge.getWidth() * 0.45f, badge.getY() + badge.getHeight() * 0.68f);
            tick.lineTo (badge.getX() + badge.getWidth() * 0.74f, badge.getY() + badge.getHeight() * 0.32f);
            g.strokePath (tick, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else
        {
            g.setFont (neo::font (10.5f, true));
            g.drawText (juce::String (number), badge.toNearestInt(), juce::Justification::centred);
        }
        g.setFont (neo::caps (11.0f));
        g.setColour (state == current ? juce::Colours::white : ! isEnabled() && clickable ? neo::textFaint : state == done ? neo::text : neo::textDim);
        g.drawText (label.isNotEmpty() ? label : getName(), r.withTrimmedRight (8).toNearestInt(), juce::Justification::centred);
    }
private:
    int number;
};

class StageBar : public juce::Component, private juce::Timer
{
public:
    static constexpr int height = 48;

    StageBar (Session& s, AutoMix& a) : session (s), autoMix (a)
    {
        for (auto* b : { &mixBtn, &turnTab, &refineBtn, &masterBtn }) addAndMakeVisible (*b);
        addAndMakeVisible (saveBtn);   // review, report, versions and export are in the Mix and File menus
        for (auto* b : { &reviewBtn, &reportBtn, &versionsBtn, &exportBtn }) addChildComponent (*b);
        saveBtn.setTooltip ("Save the session (Cmd/Ctrl+S). A new session asks where.");
        saveBtn.onClick = [this] { if (onSave) onSave(); };
        reviewBtn.setTooltip ("Ask Claude to review the mix (before MIX: the setup; after MIX: what stands out against the reference; "
                              "after MASTER: the master). Claude's findings show in CHANGES.");
        reviewBtn.onClick = [this] { if (onReview) onReview(); };
        turnTab.setTooltip ("Your turn: change anything you like (levels, pans, effects), then START REFINE: it keeps your changes and fits the rest around them.");
        mixBtn.setTooltip ("The mix step. START MIX mixes the stems toward the reference song: DI tracks muted, drums lined up, gain staging, chains, "
                           "balance, tone and dynamics, pass after pass until it stops getting closer. Ends at -6 dBFS (headroom for mastering).");
        refineBtn.setTooltip ("The refine step. START REFINE keeps everything you changed as you left it, and fits the rest of the mix around it.");
        masterBtn.setTooltip ("The mastering page: the meters, the mastering chain, the targets and the exports. START MASTER masters in stages "
                              "(each one gentle, a share of the way) to the main target and puts the master in the Bounces folder.");
        addAndMakeVisible (startBtn);
        startBtn.getProperties().set ("primary", true);
        addAndMakeVisible (lazyBtn);
        lazyBtn.setClickingTogglesState (true);
        lazyBtn.getProperties().set ("redOn", true);
        lazyBtn.setTooltip ("Lazy Mode: START MIX carries straight on through MASTER, with no stop for your changes. After your turn, "
                            "START REFINE carries on through MASTER too, keeping your changes (with no changes it skips REFINE and goes straight to MASTER). "
                            "Claude reviews the master when it's done, and the master's folder opens.");
        lazyBtn.onClick = [this] { autoMix.setLazyMode (lazyBtn.getToggleState()); refresh(); };
        startBtn.onClick = [this] { startPage(); };
        reportBtn.setTooltip ("What Crucible did, and why");
        versionsBtn.setTooltip ("Mix versions: save this mix as a version, or switch to another to compare");
        exportBtn.setTooltip ("Export: mixed stems, the mix and the masters, on the mastering page");
        // the steps are pages: clicking one goes there; nothing starts until START
        mixBtn.onClick = [this] { setPage ("mix"); };
        turnTab.onClick = [this] { setPage ("turn"); };
        refineBtn.onClick = [this] { setPage ("refine"); };
        masterBtn.onClick = [this] { setPage ("master"); };
        reportBtn.onClick = [this] { showReport(); };
        versionsBtn.onClick = [this] { if (onVersions) onVersions(); };
        exportBtn.onClick = [this] { if (onExport) onExport(); };
        startTimerHz (10);
        refresh();
    }

    std::function<void (const juce::String&)> onStarted;
    std::function<void()> onVersions, onExport, onReview, onSave;
    std::function<void (const juce::String&)> onPage;   // "mix", "turn", "refine" or "master" (the mastering page)

    /** Where you are in the flow (a page): nothing runs by going there. */
    void setPage (const juce::String& p, bool tell = true)
    {
        if (p == page && ! tell) return;
        page = p;
        refresh();
        if (tell && onPage) onPage (page);
    }
    const juce::String& getPage() const { return page; }
    /** The page a session opens on: MIX before it's mixed, YOUR TURN after. */
    void pageForStage() { setPage (autoMix.stage() == "stems" ? "mix" : "turn"); }
    static juce::String startOverWords (bool sound = false)
    {
        return juce::String (sound ? "With a new sound" : "With a new reference") + ", the next MIX starts over from the stems: every effect, level and pan comes off, "
               "your own changes too.\n\nYour current mix is saved first. You can go back to it in Mix > Mix Versions.";
    }
    static juce::String nothingToRefineWords()
    {
        return "You haven't changed anything since the mix. Refining again could change how it sounds.";
    }
    /** 1: the mastering page (START MASTER is there); 2: REFINE runs all the same; 0: nothing. */
    void answerNothingToRefine (int r)
    {
        if (r == 1) setPage ("master");
        else if (r == 2) go ("refine");
    }
    juce::String toldFor;   // the reference the user has already said yes to starting over for
    /** START on the page you're on (MIX, REFINE, or MASTER; YOUR TURN starts REFINE). */
    void startPage()
    {
        const auto what = page == "turn" ? juce::String ("refine") : page;
        if (what == "mix" && autoMix.startsOver())
        {   // another reference: it starts over (said already when it was picked here)
            if (toldFor == session.referenceKey()) { askPitchThenMix(); return; }
            juce::Component::SafePointer<StageBar> safe (this);
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "New reference: start over?", startOverWords(),
                "START OVER", "CANCEL", nullptr,
                juce::ModalCallbackFunction::create ([safe] (int r) { if (safe != nullptr && r == 1) safe->askPitchThenMix(); }));
            return;
        }
        if (what == "mix" && autoMix.stage() != "stems")
        {   // the mix starts over: say so first
            juce::Component::SafePointer<StageBar> safe (this);
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Mix again from the start?",
                "START MIX mixes the stems again from the start: what MIX did before is replaced, and so are your changes since. "
                "To keep your changes and fit the rest around them, use START REFINE instead.", "MIX AGAIN", "CANCEL", nullptr,
                juce::ModalCallbackFunction::create ([safe] (int r) { if (safe != nullptr && r == 1) safe->askPitchThenMix(); }));
            return;
        }
        if (what == "mix") { askPitchThenMix(); return; }
        if (what == "refine" && ! autoMix.lazyMode() && autoMix.stage() != "stems" && ! autoMix.mixTouched())
        {   // nothing for REFINE to fit around (Lazy Mode skips it by itself)
            juce::Component::SafePointer<StageBar> safe (this);
            juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::QuestionIcon, "Nothing to refine", nothingToRefineWords(),
                "GO TO MASTER", "REFINE ANYWAY", "CANCEL", nullptr,
                juce::ModalCallbackFunction::create ([safe] (int r) { if (safe != nullptr) safe->answerNothingToRefine (r); }));
            return;
        }
        go (what);
    }
    /** The Before MIX screen's two choices: pitch correction (off / on) and where the vocals sit. Short on words:
        one line under each choice, the vocal one following the pick. */
    struct BeforeMixPanel : public juce::Component
    {
        /** sound: 0 the reference song, 1 to 3 a sound; the reference's file name, empty when there's none. */
        explicit BeforeMixPanel (int vocals, int sound = 0, const juce::String& reference = {}) : refName (reference)
        {
            for (int i = 0; i < (int) sounds.size(); ++i)
            {
                auto& b = sounds[(size_t) i];
                b.setButtonText (i < (int) soundProfiles().size() ? juce::String (soundProfiles()[(size_t) i].name).toUpperCase() : juce::String ("MY REFERENCE"));
                b.getProperties().set ("redOn", true);
                b.getProperties().set ("ring", true);
                b.onStateChange = [this] { repaint(); };
                b.setClickingTogglesState (true);
                b.setRadioGroupId (7102);
                addAndMakeVisible (b);
            }
            sounds[3].setEnabled (refName.isNotEmpty());
            if (sound == 0 && refName.isEmpty()) sound = 1;
            sounds[(size_t) (sound == 0 ? 3 : sound - 1)].setToggleState (true, juce::dontSendNotification);
            // ON lights up (red, with an orange outline); OFF, when it's the pick, is only outlined in grey
            pitchOn.getProperties().set ("redOn", true);
            pitchOn.getProperties().set ("ring", true);
            pitchOff.getProperties().set ("accent", (juce::int64) neo::text.getARGB());
            for (auto* b : { &pitchOn, &pitchOff })
            {
                b->onStateChange = [this] { repaint(); };
                b->setClickingTogglesState (true);
                b->setRadioGroupId (7101);
                addAndMakeVisible (*b);
            }
            pitchOn.setToggleState (true, juce::dontSendNotification);   // on unless turned off
            int id = 1;
            for (auto& v : AutoMix::vocalPlacements())
                vocalsBox.addItem (juce::String (v.name) + "    " + (v.db > 0 ? "+" : v.db < 0 ? "-" : "") + juce::String (std::abs (v.db), 1) + " dB", id++);
            vocalsBox.setSelectedItemIndex (vocals, juce::dontSendNotification);
            vocalsBox.onChange = [this] { repaint(); };
            addAndMakeVisible (vocalsBox);
            setSize (440, 176 + soundH);
        }
        juce::TextButton pitchOff { "OFF" }, pitchOn { "ON" };
        juce::ComboBox vocalsBox;
        std::array<juce::TextButton, 4> sounds;
        juce::String refName;
        int sound() const { for (int i = 0; i < 3; ++i) if (sounds[(size_t) i].getToggleState()) return i + 1; return 0; }
        bool pitch() const { return pitchOn.getToggleState(); }
        int vocals() const { return juce::jmax (0, vocalsBox.getSelectedItemIndex()); }

        static constexpr int pad = 4, titleH = 18, rowH = 28, hintH = 18, gap = 26, soundH = 18 + 28 * 2 + 6 + 18 + 26;
        void resized() override
        {
            auto r = getLocalBounds().reduced (pad, 0);
            r.removeFromTop (titleH);
            for (int i = 0; i < 4; i += 2)
            {
                auto two = r.removeFromTop (rowH);
                sounds[(size_t) i].setBounds (two.removeFromLeft ((two.getWidth() - 6) / 2)); two.removeFromLeft (6);
                sounds[(size_t) i + 1].setBounds (two);
                if (i == 0) r.removeFromTop (6);
            }
            r.removeFromTop (hintH + gap + titleH);
            auto row = r.removeFromTop (rowH);
            pitchOn.setBounds (row.removeFromLeft (80));
            row.removeFromLeft (6);
            pitchOff.setBounds (row.removeFromLeft (80));
            r.removeFromTop (hintH + gap + titleH);
            vocalsBox.setBounds (r.removeFromTop (rowH).withWidth (220));
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().reduced (pad, 0);
            auto title = [&] (const juce::String& t)
            { g.setFont (neo::caps (10.5f)); g.setColour (neo::amber); g.drawText (t, r.removeFromTop (titleH), juce::Justification::topLeft); };
            auto hint = [&] (const juce::String& t)
            { g.setFont (neo::font (11.5f)); g.setColour (neo::textDim); g.drawText (t, r.removeFromTop (hintH).withTrimmedTop (4), juce::Justification::topLeft, true); };
            title ("THE SOUND TO MIX TOWARD");
            r.removeFromTop (rowH * 2 + 6);
            hint (sound() > 0 ? juce::String (soundProfiles()[(size_t) (sound() - 1)].words) + "." : "Toward " + refName + ".");
            r.removeFromTop (gap);
            g.setColour (neo::edge); g.drawHorizontalLine (r.getY() - gap / 2 + 2, (float) r.getX(), (float) r.getRight());
            title (pitch() ? "PITCH CORRECTION: ON" : "PITCH CORRECTION: OFF");
            r.removeFromTop (rowH);
            hint ("Fixes notes that are clearly off. Listen for a warbly or robotic voice.");
            r.removeFromTop (gap);
            g.setColour (neo::edge); g.drawHorizontalLine (r.getY() - gap / 2 + 2, (float) r.getX(), (float) r.getRight());
            title ("WHERE THE VOCALS SIT");
            r.removeFromTop (rowH);
            const auto& v = AutoMix::vocalPlacements()[(size_t) vocals()];
            hint (juce::String (v.sound).substring (0, 1).toUpperCase() + juce::String (v.sound).substring (1) + ".");
            g.setFont (neo::font (11.0f)); g.setColour (neo::textFaint);
            g.drawText ("Change it any time: Mix > Vocal Placement.", r.removeFromTop (hintH), juce::Justification::topLeft, true);
        }
    };

    /** Before MIX: pitch correction or not, and where the vocals sit. Pitch correction is on unless it's turned off. */
    void askPitchThenMix()
    {
        auto* w = new juce::AlertWindow ("Before MIX", {}, juce::MessageBoxIconType::NoIcon);
        auto panel = std::make_shared<BeforeMixPanel> (autoMix.vocalPlacement(), session.sound(), session.activeReference().getFileNameWithoutExtension());
        w->addCustomComponent (panel.get());
        w->addButton ("START MIX", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("CANCEL", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<StageBar> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, panel] (int r)
        {
            if (safe == nullptr || r == 0) return;   // CANCEL: nothing starts
            safe->autoMix.setVocalPlacement (panel->vocals());
            if (panel->sound() != safe->session.sound()) safe->session.setSound (panel->sound());   // another one than the last mix's: this MIX starts over, the old mix kept as a version
            safe->autoMix.withPitch = panel->pitch();
            safe->go ("mix");
        }), true);
    }

    void paint (juce::Graphics& g) override
    {
        auto all = getLocalBounds();
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff121214), 0, 0, juce::Colour (0xff0b0b0c), 0, (float) getHeight(), false));
        g.fillRect (all);
        g.setColour (neo::edge); g.drawHorizontalLine (getHeight() - 1, 0, (float) getWidth());
        // the chevrons between the steps
        g.setColour (neo::textFaint);
        for (auto& a : { arrow1, arrow2, arrow3 })
        {
            const auto c = a.toFloat().getCentre();
            juce::Path p; p.startNewSubPath (c.x - 2.5f, c.y - 5.0f); p.lineTo (c.x + 2.5f, c.y); p.lineTo (c.x - 2.5f, c.y + 5.0f);
            g.strokePath (p, juce::PathStrokeType (1.5f));
        }
        // what it's doing, in an LCD with its progress
        auto r = statusArea.toFloat();
        neo::drawWell (g, r, 6.0f);
        juce::String s;
        juce::Colour c = neo::textDim;
        const bool running = autoMix.isRunning();
        if (running) { s = autoMix.doing(); c = neo::text; }
        else if (autoMix.lastError().isNotEmpty()) { s = "Stopped: " + autoMix.lastError(); c = neo::bad; }
        else if (! autoMix.report().isEmpty()) s = autoMix.report()[autoMix.report().size() - 1];
        else if (session.tracks().isEmpty()) s = "Add stems, then START MIX.";
        else if (autoMix.stage() == "stems" && session.sound() == 0 && session.activeReference() == juce::File()) s = "Pick a sound in the SOUND lane (or add a reference song), then START MIX.";
        else s = autoMix.stage() == "stems" ? "START MIX: Crucible mixes the stems toward " + (session.sound() > 0 ? session.soundName() : juce::String ("the reference")) + "." : "Your turn: change anything you like, then START REFINE (or go to MASTER).";
        auto text = statusArea.reduced (12, 0);
        if (running)
        {
            auto bar = text.removeFromRight (juce::jmin (180, text.getWidth() / 3)).toFloat().withSizeKeepingCentre ((float) juce::jmin (180, text.getWidth() / 3), 6.0f);
            const float p = (float) juce::jlimit (0.0, 1.0, autoMix.progress());
            g.setColour (juce::Colour (0xff26262b)); g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (neo::red); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * p), 3.0f);
            g.setFont (neo::font (10.5f, true)); g.setColour (neo::textDim);
            g.drawText (juce::String (juce::roundToInt (p * 100.0f)) + "%", text.removeFromRight (44), juce::Justification::centredRight);
            text.removeFromRight (8);
        }
        neo::drawLamp (g, { (float) text.getX() + 4.0f, (float) text.getCentreY() }, 3.5f,
                       running ? neo::red : c == neo::bad ? neo::bad : neo::good, running);
        text.removeFromLeft (16);
        g.setFont (neo::font (11.5f));
        g.setColour (c);
        g.drawText (s, text, juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 7);
        auto take = [&r] (int w) { return r.removeFromLeft (w); };
        mixBtn.setBounds (take (96)); arrow1 = take (20);
        turnTab.setBounds (take (128)); arrow2 = take (20);
        refineBtn.setBounds (take (112)); arrow3 = take (20);
        masterBtn.setBounds (take (112));
        r.removeFromLeft (12);
        startBtn.setBounds (r.removeFromLeft (176));
        r.removeFromLeft (6);
        lazyBtn.setBounds (r.removeFromLeft (60));
        r.removeFromLeft (12);
        saveBtn.setBounds (r.removeFromRight (64)); r.removeFromRight (12);
        statusArea = r;
    }

    void refresh()
    {
        const bool running = autoMix.isRunning(), any = ! session.tracks().isEmpty();
        const auto st = autoMix.stage();
        auto& state = session.edit().state;
        if (running && (doingKind == "mix" || doingKind == "refine")) state.setProperty ("cdRefined", doingKind == "refine", nullptr);
        refined = (bool) state.getProperty ("cdRefined", false);
        mixBtn.setEnabled (! running);
        turnTab.setEnabled (! running && st != "stems");
        refineBtn.setEnabled (! running && st != "stems");
        masterBtn.setEnabled (! running && st != "stems");
        if (page.isEmpty()) page = st == "stems" ? "mix" : "turn";
        {   // START for the page you're on
            const auto what = page == "turn" ? juce::String ("refine") : page;
            const bool again = (what == "mix" && st != "stems") || (what == "master" && st == "mastered");
            const bool lazy = autoMix.lazyMode() && (what == "mix" || what == "refine");
            startBtn.setButtonText (running ? juce::String ("WORKING...") : lazy ? "START " + what.toUpperCase() + " + MASTER"
                                                                                 : "START " + what.toUpperCase() + (again ? " AGAIN" : ""));
            lazyBtn.setToggleState (autoMix.lazyMode(), juce::dontSendNotification);
            lazyBtn.setEnabled (! running);
            startBtn.setEnabled (! running && any && (what == "mix" || st != "stems"));
            startBtn.setTooltip (what == "mix" ? mixBtn.getTooltip() : what == "refine" ? refineBtn.getTooltip() : masterBtn.getTooltip());
        }
        reportBtn.setEnabled (! autoMix.report().isEmpty());
        exportBtn.setEnabled (any);
        const bool unsaved = session.edit().hasChangedSinceSaved() || session.file() == juce::File();
        saveBtn.getProperties().set ("lit", any && unsaved);   // lit while there's something to save
        saveBtn.getProperties().set ("accent", (juce::int64) neo::amber.getARGB());
        reviewBtn.setEnabled (! running && any);
        mixBtn.label = running && doingKind == "mix" ? "MIXING" : "MIX";
        refineBtn.label = running && doingKind == "refine" ? "REFINING" : "REFINE";
        masterBtn.label = running && doingKind == "master" ? "MASTERING" : "MASTER";
        turnTab.label = "YOUR TURN";
        // where you are: the running step, else the next one to do
        using S = FlowTab::State;
        const bool mixed = st != "stems", mastered = st == "mastered";
        if (running)
        {
            mixBtn.state = doingKind == "mix" ? S::current : mixed ? S::done : S::upcoming;
            turnTab.state = doingKind == "mix" ? S::upcoming : S::done;
            refineBtn.state = doingKind == "refine" ? S::current : doingKind == "master" && refined ? S::done : S::upcoming;
            masterBtn.state = doingKind == "master" ? S::current : S::upcoming;
        }
        else
        {   // the page you're on is lit; the steps already done have their tick
            mixBtn.state = page == "mix" ? S::current : mixed ? S::done : S::upcoming;
            turnTab.state = page == "turn" ? S::current : mixed && (mastered || refined) ? S::done : S::upcoming;
            refineBtn.state = page == "refine" ? S::current : refined ? S::done : S::upcoming;
            masterBtn.state = page == "master" ? S::current : mastered ? S::done : S::upcoming;
        }
        repaint();
        for (auto* b : { &mixBtn, &turnTab, &refineBtn, &masterBtn }) b->repaint();
    }

private:
    Session& session;
    AutoMix& autoMix;
    FlowTab mixBtn { "MIX", 1 }, turnTab { "YOUR TURN", 2 }, refineBtn { "REFINE", 3 }, masterBtn { "MASTER", 4 };
    juce::TextButton reviewBtn { "REVIEW" }, reportBtn { "REPORT" }, versionsBtn { "VERSIONS" }, saveBtn { "SAVE" }, exportBtn { "EXPORT" };
    juce::TextButton startBtn { "START MIX" }, lazyBtn { "LAZY" };
    juce::String page;   // the page you're on
    bool wasRunning = false;
    juce::Rectangle<int> arrow1, arrow2, arrow3, statusArea;
    juce::String doingKind;
    bool refined = false;   // REFINE has run since the last MIX (kept in the session)

    void go (const juce::String& what)
    {
        try
        {
            doingKind = what;
            autoMix.start (what);
            if (onStarted) onStarted (what);
        }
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
    void timerCallback() override
    {
        const bool running = autoMix.isRunning();
        if (running) doingKind = autoMix.status()["doing"].toString();   // also when Claude started it
        if (wasRunning && ! running && autoMix.lastError().isEmpty() && (doingKind == "mix" || doingKind == "refine") && autoMix.kind() != "master")
            setPage ("turn");   // mixed: your turn
        if (running && autoMix.kind() == "master" && page != "master") setPage ("master");   // Lazy Mode went on to MASTER: its page
        wasRunning = running;
        refresh();
    }
};
} // namespace cdd
