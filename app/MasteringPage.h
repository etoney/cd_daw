#pragma once
// The mastering page: MASTER opens it in place of the timeline. The meters mastering needs (live loudness, true
// peak, gain reduction, stereo; the song's loudness over time and its tone against the reference after MASTER),
// the mastering chain, the targets (presets and your own) and the exports (mixed stems, the mix, the masters).
#include "AutoMix.h"
#include "ChainPanel.h"
#include "HeaderParts.h"
#include "Targets.h"

namespace cdd
{
/** A tick box row for a target: tick it for export, MAIN for the one MASTER aims at. */
class TargetsList : public juce::Component
{
public:
    static constexpr int rowH = 30;
    explicit TargetsList (Session& s) : session (s) {}
    std::function<void()> onChanged, onRemove;

    void refresh()
    {
        all = Targets::all();
        ticked = Targets::ticked (session.edit().state);
        mainId = Targets::main (session.edit().state).id;
        setSize (getWidth(), juce::jmax (rowH, rowH * all.size()));
        repaint();
    }
    void paint (juce::Graphics& g) override
    {
        for (int i = 0; i < all.size(); ++i)
        {
            auto& t = all.getReference (i);
            auto r = juce::Rectangle<int> (0, i * rowH, getWidth(), rowH).reduced (0, 2);
            const bool on = ticked.contains (t.id), isMain = t.id == mainId, over = hover == i;
            g.setColour (over ? neo::panelHi : neo::panel); g.fillRoundedRectangle (r.toFloat(), 5.0f);
            auto box = r.removeFromLeft (28).withSizeKeepingCentre (14, 14).toFloat();
            g.setColour (on ? neo::red : neo::edgeHi); g.drawRoundedRectangle (box, 3.0f, 1.3f);
            if (on) { g.setColour (neo::red); g.fillRoundedRectangle (box.reduced (3.0f), 2.0f); }
            auto mainR = r.removeFromRight (52).reduced (4, 4);
            if (isMain) neo::drawRedGloss (g, mainR.toFloat(), 4.0f, false);
            else { g.setColour (neo::edge); g.drawRoundedRectangle (mainR.toFloat(), 4.0f, 1.0f); }
            g.setFont (neo::caps (8.0f)); g.setColour (isMain ? juce::Colours::white : neo::textFaint);
            g.drawText ("MAIN", mainR, juce::Justification::centred);
            if (! t.preset)
            {
                auto x = r.removeFromRight (20);
                g.setColour (neo::textFaint); g.setFont (neo::font (11.0f, true));
                g.drawText ("x", x, juce::Justification::centred);
            }
            g.setFont (neo::font (12.0f, true)); g.setColour (on ? neo::text : neo::textDim);
            g.drawText (t.name, r.removeFromLeft (juce::jmin (110, r.getWidth() / 2)), juce::Justification::centredLeft, true);
            g.setFont (neo::font (10.5f)); g.setColour (neo::textFaint);
            g.drawText (t.describe(), r, juce::Justification::centredLeft, true);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override { const int h = e.y / rowH; if (h != hover) { hover = h; repaint(); } }
    void mouseExit (const juce::MouseEvent&) override { hover = -1; repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const int i = e.y / rowH;
        if (i < 0 || i >= all.size()) return;
        auto& t = all.getReference (i);
        auto& st = session.edit().state;
        auto* um = &session.edit().getUndoManager();
        um->beginNewTransaction ("Mastering target");
        if (e.x >= getWidth() - 52) Targets::setMain (st, t.id, um);
        else if (! t.preset && e.x >= getWidth() - 72)
        {
            if (t.id == mainId) Targets::setMain (st, "loud-rock", um);
            Targets::removeCustom (t.id);
        }
        else
        {
            auto ids = Targets::ticked (st);
            if (ids.contains (t.id)) { if (t.id != mainId) ids.removeString (t.id); }
            else ids.add (t.id);
            Targets::setTicked (st, ids, um);
        }
        refresh();
        if (onChanged) onChanged();
    }
    juce::String tooltipAt (int y) const
    {
        const int i = y / rowH;
        return i >= 0 && i < all.size() ? all[i].note : juce::String();
    }
private:
    Session& session;
    juce::Array<Target> all;
    juce::StringArray ticked;
    juce::String mainId;
    int hover = -1;
};

//==============================================================================
class MasteringPage : public juce::Component, private juce::Timer
{
public:
    MasteringPage (Session& s, AutoMix& a, DawControl& c) : session (s), autoMix (a), control (c), targets (s), changes (s)
    {
        for (auto* b : { &backBtn, &masterBtn, &resetBtn, &addTargetBtn, &folderBtn, &exportBtn, &revealBtn, &analyzeBtn })
            addAndMakeVisible (*b);
        for (auto* b : { &stemsTgl, &mixTgl, &mastersTgl }) { addAndMakeVisible (*b); b->setClickingTogglesState (true); }
        stemsTgl.setToggleState (true, juce::dontSendNotification);
        mixTgl.setToggleState (true, juce::dontSendNotification);
        mastersTgl.setToggleState (true, juce::dontSendNotification);
        backBtn.setTooltip ("Back to the tracks (the mix)");
        backBtn.onClick = [this] { if (onBack) onBack(); };
        masterBtn.onClick = [this] { if (onMaster) onMaster(); };
        resetBtn.setTooltip ("Start the live meters over (integrated loudness and the highest true peak)");
        resetBtn.onClick = [this] { if (auto* m = session.meterTap()) m->resetMeters(); live.clear(); repaint(); };
        analyzeBtn.setTooltip ("Play the whole master through once, quickly, and draw its loudness over time and its tone against the reference");
        analyzeBtn.onClick = [this] { analyzeNow(); };
        addTargetBtn.setTooltip ("Your own target: a name, its loudness, peak, bit depth and sample rate (kept for every session)");
        addTargetBtn.onClick = [this] { addCustomTarget(); };
        folderBtn.setTooltip ("Where the exports go");
        folderBtn.onClick = [this] { chooseFolder(); };
        stemsTgl.setTooltip ("Each track on its own, with its chain, level and pan, without the master's processing (they add up to the mix)");
        mixTgl.setTooltip ("The whole mix without the mastering chain, true peak -6 dBFS: for mastering elsewhere");
        mastersTgl.setTooltip ("The master for each ticked target, each at its own loudness, peak, bit depth and rate, the target in its file name");
        exportBtn.onClick = [this] { startExport(); };
        revealBtn.setTooltip ("Show the export folder");
        revealBtn.onClick = [this] { folder().revealToUser(); };
        targets.onChanged = [this] { updateLabels(); };
        targetsView.setViewedComponent (&targets, false);
        targetsView.setScrollBarsShown (true, false);
        addAndMakeVisible (targetsView);
        addAndMakeVisible (chain);
        changes.reviewFirst = true;
        addAndMakeVisible (changes);
        for (auto* b : { &chainTab, &changesTab }) { b->setClickingTogglesState (true); b->setRadioGroupId (78); addChildComponent (*b); }
        chainTab.setToggleState (true, juce::dontSendNotification);
        chainTab.onClick = [this] { showChanges (false); };
        changesTab.onClick = [this] { showChanges (true); };
        startTimerHz (25);
    }
    ~MasteringPage() override { stopTimer(); if (job != nullptr) job->stopThread (4000); }

    std::function<void()> onBack, onMaster, onExportStarted;

    /** Before the session's Edit is swapped: its chain lets go of the old Edit's effects. */
    void release() { chain.release(); }
    /** Shown: the chain, the targets, the meters' listening point at the end of the master. */
    void opened()
    {
        chain.showMaster (session);
        changes.refresh();
        reviewSeen = reviewNow();
        targets.setSize (targetsView.getMaximumVisibleWidth(), targets.getHeight());
        targets.refresh();
        session.meterTap();
        updateLabels();
        loadAnalysis();
        resized();
    }
    /** CHANGES here: Claude's review and every change, the same as the mix page's tab. */
    ChangesPanel& getChanges() { return changes; }
    /** Something changed in CHANGES. A new review comes into view (a narrow window shows the chain or the changes). */
    void refreshChanges (int count)
    {
        changesWords = count > 0 ? "CHANGES (" + juce::String (count) + ")" : juce::String ("CHANGES");
        changesTab.setButtonText (changesWords);
        if (! isVisible()) return;   // opened() catches up
        changes.refresh();
        if (const auto r = reviewNow(); r != reviewSeen) { reviewSeen = r; if (r.isNotEmpty()) showChanges (true); }
        repaint (changesTitle);
    }
    void showChanges (bool on)
    {
        changesTab.setToggleState (on, juce::dontSendNotification);
        chainTab.setToggleState (! on, juce::dontSendNotification);
        resized();
    }
    /** For the tests. */
    bool changesOnShow() const { return changes.isVisible(); }
    bool chainOnShow() const { return chain.isVisible(); }

    /** A file just mastered or exported: its loudness over time and its tone, worked out in the background. */
    void analyze (const juce::File& f)
    {
        if (! f.existsAsFile()) return;
        if (job != nullptr) job->stopThread (4000);
        analysedFile = f;
        busy = true;
        job = std::make_unique<Job> (*this, f, session.activeReference(), session.sound());
        job->startThread();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (neo::bg);
        auto r = getLocalBounds();
        neo::drawPanel (g, headArea.toFloat(), 0.0f, false);
        g.setFont (neo::caps (15.0f)); g.setColour (neo::text);
        auto h = headArea.reduced (14, 0);
        g.drawText ("MASTERING", h.withLeft (backBtn.getRight() + 14).withWidth (130), juce::Justification::centredLeft);
        const auto main = Targets::main (session.edit().state);
        g.setFont (neo::font (12.0f)); g.setColour (neo::textDim);
        g.drawText ("MASTER aims at " + main.name + ": " + main.describe(), h.withLeft (backBtn.getRight() + 144).withRight (masterBtn.getX() - 10),
                    juce::Justification::centredLeft, true);

        // readouts
        for (int i = 0; i < (int) lcds.size(); ++i) ui::drawLcd (g, lcds[(size_t) i], lcdLabel (i), lcdValue (i), lcdColour (i), 15.0f);

        drawLoudnessGraph (g, graphArea);
        drawMeters (g, meterArea);
        drawSpectrum (g, spectrumArea);
        drawStereo (g, stereoArea);

        // the right column's titles
        g.setFont (neo::caps (10.0f)); g.setColour (neo::textFaint);
        g.drawText ("TARGETS  (TICK FOR EXPORT; MAIN: WHAT MASTER AIMS AT)", targetsTitle, juce::Justification::centredLeft, true);
        g.drawText ("EXPORT", exportTitle, juce::Justification::centredLeft);
        if (! changesTitle.isEmpty()) g.drawText (changesWords, changesTitle, juce::Justification::centredLeft);
        g.setFont (neo::font (11.0f)); g.setColour (neo::textDim);
        g.drawText (folder().getFullPathName(), folderLabel, juce::Justification::centredLeft, true);
        if (exportNote.isNotEmpty())
        {
            g.setColour (exportOk ? neo::good : neo::bad);
            g.drawFittedText (exportNote, noteArea, juce::Justification::topLeft, 3);
        }
        juce::ignoreUnused (r);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        headArea = r.removeFromTop (44);
        {
            auto h = headArea.reduced (10, 7);
            backBtn.setBounds (h.removeFromLeft (150));
            masterBtn.setBounds (h.removeFromRight (190)); h.removeFromRight (6);
            analyzeBtn.setBounds (h.removeFromRight (100)); h.removeFromRight (6);
            resetBtn.setBounds (h.removeFromRight (110));
        }
        // wide: the chain in its own column, full height; narrower: the chain over the targets
        const bool wide = getWidth() >= 1450;
        auto right = r.removeFromRight (wide ? juce::jmin (700, getWidth() * 2 / 5) : juce::jmin (400, juce::jmax (320, getWidth() / 3)));
        juce::Rectangle<int> chainCol;
        if (wide) { chainCol = right.removeFromLeft (right.getWidth() / 2); chainCol.reduce (6, 8); }
        right.reduce (10, 8);
        r.reduce (12, 10);
        // left: readouts, the loudness graph, the meters, tone and stereo
        auto row = r.removeFromTop (58);
        lcds.clear();
        const int n = 8, gap = 6;
        const int perRow = r.getWidth() / n < 100 ? 4 : 8;
        if (perRow == 4) row = row.withHeight (58 * 2 + 6), r.removeFromTop (64);
        for (int i = 0; i < n; ++i)
        {
            const int col = i % perRow, line = i / perRow;
            const int w = (row.getWidth() - gap * (perRow - 1)) / perRow;
            lcds.push_back ({ row.getX() + col * (w + gap), row.getY() + line * 64, w, 58 });
        }
        r.removeFromTop (10);
        graphArea = r.removeFromTop (juce::jmax (160, (int) (r.getHeight() * 0.46f)));
        r.removeFromTop (10);
        meterArea = r.removeFromLeft (230);
        r.removeFromLeft (10);
        stereoArea = r.removeFromRight (juce::jmin (220, r.getWidth() / 3));
        r.removeFromRight (10);
        spectrumArea = r;
        // right: the chain, the targets, the export
        auto exp = right.removeFromBottom (176);
        exportTitle = exp.removeFromTop (18);
        auto tg = exp.removeFromTop (28);
        const int tw = (tg.getWidth() - 12) / 3;
        stemsTgl.setBounds (tg.removeFromLeft (tw)); tg.removeFromLeft (6);
        mixTgl.setBounds (tg.removeFromLeft (tw)); tg.removeFromLeft (6);
        mastersTgl.setBounds (tg);
        exp.removeFromTop (6);
        auto fr = exp.removeFromTop (24);
        folderBtn.setBounds (fr.removeFromRight (80)); fr.removeFromRight (4);
        revealBtn.setBounds (fr.removeFromRight (56)); fr.removeFromRight (6);
        folderLabel = fr;
        exp.removeFromTop (6);
        exportBtn.setBounds (exp.removeFromTop (34));
        exp.removeFromTop (4);
        noteArea = exp;
        right.removeFromBottom (8);
        // wide: the changes over the targets, which keep their full list when there's room; narrower: CHAIN / CHANGES tabs
        chainTab.setVisible (! wide); changesTab.setVisible (! wide);
        changes.setVisible (wide || changesTab.getToggleState());
        chain.setVisible (wide || ! changesTab.getToggleState());
        changesTitle = {};
        auto tgArea = wide ? right.removeFromBottom (juce::jmin (juce::jmax (TargetsList::rowH, targets.getHeight()) + 20, right.getHeight() * 45 / 100)) : right.removeFromBottom (juce::jmin (TargetsList::rowH * 6 + 26, right.getHeight() / 2));
        targetsTitle = tgArea.removeFromTop (18).withTrimmedRight (90);
        addTargetBtn.setBounds (juce::Rectangle<int> (tgArea.getRight() - 86, targetsTitle.getY() - 2, 86, 20));
        targetsView.setBounds (tgArea);
        targets.setSize (juce::jmax (200, targetsView.getMaximumVisibleWidth()), targets.getHeight());
        right.removeFromBottom (8);
        if (wide)
        {
            chain.setBounds (chainCol);
            changesTitle = right.removeFromTop (18);
            changes.setBounds (right.expanded (ChangesPanel::padX, 0));   // its own margin, so the cards line up with the targets
        }
        else
        {
            auto tabs = right.removeFromTop (26);
            chainTab.setBounds (tabs.removeFromLeft (tabs.getWidth() * 2 / 5)); tabs.removeFromLeft (4);
            changesTab.setBounds (tabs);
            right.removeFromTop (4);
            chain.setBounds (right);
            changes.setBounds (right.expanded (ChangesPanel::padX, 0));
        }
    }
public:
    /** For the tests: the file the graphs are drawn from, and whether they're ready. */
    bool analysed() const { return song.ok && ! busy; }
private:

private:
    Session& session;
    AutoMix& autoMix;
    DawControl& control;
    ChainPanel chain;
    TargetsList targets;
    ChangesPanel changes;
    juce::TextButton chainTab { "CHAIN" }, changesTab { "CHANGES" };
    juce::Rectangle<int> changesTitle;
    juce::String changesWords { "CHANGES" }, reviewSeen;
    /** Which review is on show (its time and stage): empty when there's none. */
    juce::String reviewNow() const { auto rv = session.edit().state.getChildWithName ("CDREVIEW"); return rv.isValid() ? rv["when"].toString() + rv["stage"].toString() + rv["summary"].toString() : juce::String(); }
    juce::Viewport targetsView;
    juce::TextButton backBtn { "BACK TO THE MIX" }, masterBtn { "MASTER" }, resetBtn { "RESET METERS" }, analyzeBtn { "ANALYZE" },
                     addTargetBtn { "+ CUSTOM" }, folderBtn { "CHANGE..." }, exportBtn { "EXPORT" }, revealBtn { "SHOW" };
    juce::TextButton stemsTgl { "MIXED STEMS" }, mixTgl { "MIX" }, mastersTgl { "MASTERS" };
    juce::Rectangle<int> headArea, graphArea, meterArea, spectrumArea, stereoArea, targetsTitle, exportTitle, folderLabel, noteArea;
    std::vector<juce::Rectangle<int>> lcds;
    juce::File exportDir, analysedFile;
    juce::String exportNote;
    bool exportOk = true, busy = false, wasRunning = false;
    std::unique_ptr<juce::FileChooser> chooser;

    // live
    float mom = -100, st = -100, integ = -100, tpMax = -100, corr = 1, wid = 0, grLim = 0, chop = 0;
    float pkL = 0, pkR = 0, holdL = -100, holdR = -100;
    std::map<int, float> live;   // short-term loudness while playing, by half second
    // after MASTER (or ANALYZE)
    analysis::SongLoudness song;
    Measure refM;
    bool haveRef = false;

    struct Job : public juce::Thread
    {
        Job (MasteringPage& p, juce::File f, juce::File r, int snd) : juce::Thread ("Crucible analysis"), page (p), file (f), ref (r), sound (snd) {}
        void run() override
        {
            auto s = analysis::songLoudness (file);
            Measure rm; bool hr = false;
            if (sound > 0) { rm = soundProfiles()[(size_t) (sound - 1)].measure(); hr = true; }
            else if (ref.existsAsFile() && ! threadShouldExit()) { rm = analysis::measureFile (ref); hr = rm.ok; }
            if (threadShouldExit()) return;
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MasteringPage> (&page), s, rm, hr]
            {
                if (safe == nullptr) return;
                safe->song = s; safe->refM = rm; safe->haveRef = hr; safe->busy = false; safe->repaint();
            });
        }
        MasteringPage& page;
        juce::File file, ref;
        int sound = 0;
    };
    std::unique_ptr<Job> job;

    juce::File folder() const { return exportDir != juce::File() ? exportDir : autoMix.exportFolder(); }

    void updateLabels()
    {
        const auto st2 = autoMix.stage();
        masterBtn.setButtonText (st2 == "mastered" ? "START MASTER AGAIN" : "START MASTER");
        masterBtn.setEnabled (! autoMix.isRunning() && st2 != "stems");
        exportBtn.setEnabled (! autoMix.isRunning() && ! session.tracks().isEmpty());
        mastersTgl.setButtonText ("MASTERS (" + juce::String (Targets::ticked (session.edit().state).size()) + ")");
        mastersTgl.setTooltip ("A master for each ticked target: " + Targets::ticked (session.edit().state).joinIntoString (", "));
        repaint();
    }
    void loadAnalysis()
    {
        if (song.ok || busy) return;
        auto f = autoMix.masterFileNow();
        if (f.existsAsFile()) analyze (f);
    }
    void analyzeNow()
    {
        if (autoMix.isRunning()) return;
        auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("crucible_master_view.wav");
        busy = true; repaint();
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MasteringPage> (this), f]
        {
            if (safe == nullptr) return;
            if (safe->session.renderMix (f, 32)) safe->analyze (f);
            else safe->busy = false;
        });
    }
    void chooseFolder()
    {
        chooser = std::make_unique<juce::FileChooser> ("Where the exports go", folder());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f != juce::File()) { exportDir = f; repaint(); }
        });
    }
    void startExport()
    {
        auto args = obj ({ { "stems", stemsTgl.getToggleState() }, { "mix", mixTgl.getToggleState() },
                           { "masters", mastersTgl.getToggleState() }, { "folder", folder().getFullPathName() } });
        try
        {
            control.run ("export", args);
            exportNote = {};
            if (onExportStarted) onExportStarted();
        }
        catch (const std::exception& e) { exportNote = e.what(); exportOk = false; }
        updateLabels();
    }
    void addCustomTarget()
    {
        auto* w = new juce::AlertWindow ("Your own target", "A name, its loudness (LUFS), its highest true peak (dBFS), bit depth and sample rate.",
                                         juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", "", "Name");
        w->addTextEditor ("lufs", "-14", "Loudness (LUFS)");
        w->addTextEditor ("peak", "-1", "True peak (dBFS)");
        w->addComboBox ("bits", { "24-bit", "16-bit (dithered)", "32-bit float" }, "Bit depth");
        w->addComboBox ("rate", { "The session's", "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz" }, "Sample rate");
        w->addButton ("ADD", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("CANCEL", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int r)
        {
            std::unique_ptr<juce::AlertWindow> owned (w);
            if (r != 1) return;
            const auto name = w->getTextEditorContents ("name").trim();
            if (name.isEmpty()) return;
            const int b = w->getComboBoxComponent ("bits")->getSelectedItemIndex();
            const double rates[] { 0.0, 44100.0, 48000.0, 88200.0, 96000.0 };
            try
            {
                control.run ("targets", obj ({ { "action", "add" }, { "name", name },
                                               { "lufs", w->getTextEditorContents ("lufs").getDoubleValue() },
                                               { "true_peak_db", w->getTextEditorContents ("peak").getDoubleValue() },
                                               { "bits", b == 1 ? 16 : b == 2 ? 32 : 24 },
                                               { "sample_rate", rates[juce::jlimit (0, 4, w->getComboBoxComponent ("rate")->getSelectedItemIndex())] } }));
            }
            catch (const std::exception& e) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Target", e.what()); }
            targets.refresh();
            updateLabels();
        }), false);
    }

    void timerCallback() override
    {
        if (! isShowing()) return;
        auto* m = session.findMeterTap();
        if (m != nullptr)
        {
            mom = m->momentary(); st = m->shortTerm(); integ = m->integrated(); tpMax = m->maxTruePeakDb();
            corr = m->getCorrelation(); wid = m->getWidth();
            const float l = m->takePeak (0), rr = m->takePeak (1);
            pkL = juce::jmax (l, pkL * 0.85f); pkR = juce::jmax (rr, pkR * 0.85f);
            holdL = juce::jmax (holdL - 0.4f, juce::Decibels::gainToDecibels (l, -100.0f));
            holdR = juce::jmax (holdR - 0.4f, juce::Decibels::gainToDecibels (rr, -100.0f));
            if (session.transport().isPlaying() && st > -70)
                live[(int) std::floor (session.transport().getPosition().inSeconds() * 2.0)] = st;
        }
        grLim = 0; chop = 0;
        for (auto* fx : session.masterChain())
        {
            if (auto* lim = dynamic_cast<LimiterEffect*> (fx)) grLim = juce::jmax (grLim * 0.9f, lim->takeReductionDb());
            if (auto* c = dynamic_cast<ClipperEffect*> (fx)) chop = juce::jmax (chop, c->takeChopDb());
        }
        smoothGr = juce::jmax (grLim, smoothGr * 0.9f);
        smoothChop = juce::jmax (chop, smoothChop * 0.9f);
        // a master just made, or files just exported
        const bool running = autoMix.isRunning();
        if (wasRunning && ! running)
        {
            if (autoMix.kind() == "export")
            {
                exportOk = autoMix.lastError().isEmpty();
                exportNote = exportOk ? autoMix.report()[autoMix.report().size() - 1] : "Stopped: " + autoMix.lastError();
            }
            if (autoMix.masterFileNow().existsAsFile() && autoMix.masterFileNow() != analysedFile) analyze (autoMix.masterFileNow());
            chain.showMaster (session);
            updateLabels();
        }
        wasRunning = running;
        if (++tick % 5 == 0) chain.refresh();
        repaint (lcdsBounds()); repaint (meterArea); repaint (stereoArea); repaint (graphArea);
    }
    float smoothGr = 0, smoothChop = 0;
    int tick = 0;
    juce::Rectangle<int> lcdsBounds() const
    {
        juce::Rectangle<int> u;
        for (auto& l : lcds) u = u.isEmpty() ? l : u.getUnion (l);
        return u;
    }

    // ---- readouts
    static juce::String lufsText (float v) { return v <= -69.9f ? juce::String ("--") : juce::String (v, 1); }
    juce::String lcdLabel (int i) const
    {
        static const char* n[] { "INTEGRATED LUFS", "SHORT-TERM", "MOMENTARY", "TRUE PEAK", "LOUDNESS RANGE", "PEAK TO LOUD", "LIMITER", "CORRELATION" };
        return n[i];
    }
    juce::String lcdValue (int i) const
    {
        const bool haveLive = integ > -69.9f;
        switch (i)
        {
            case 0: return haveLive ? lufsText (integ) : song.ok ? lufsText ((float) song.m.lufs) : juce::String ("--");
            case 1: return lufsText (st);
            case 2: return lufsText (mom);
            case 3: return tpMax > -99 ? juce::String (tpMax, 1) : song.ok ? juce::String (song.m.truePeakDb, 1) : juce::String ("--");
            case 4: return song.ok ? juce::String (song.m.lra, 1) + " LU" : juce::String ("--");
            case 5: return haveLive && tpMax > -99 ? juce::String (tpMax - integ, 1) + " dB" : song.ok ? juce::String (song.m.plr, 1) + " dB" : juce::String ("--");
            case 6: return smoothGr > 0.05f ? "-" + juce::String (smoothGr, 1) + " dB" : juce::String ("0.0 dB");
            default: return juce::String (corr, 2);
        }
    }
    juce::Colour lcdColour (int i) const
    {
        const auto t = Targets::main (session.edit().state);
        const float in = integ > -69.9f ? integ : song.ok ? (float) song.m.lufs : -100.0f;
        if (i == 0 && in > -69.9f) return std::abs (in - t.lufs) <= 1.0f ? neo::good : neo::amber;
        if (i == 3) { const float p = tpMax > -99 ? tpMax : song.ok ? (float) song.m.truePeakDb : -100.0f; return p > t.peakDb + 0.05f ? neo::bad : neo::text; }
        if (i == 7) return corr < 0.0f ? neo::bad : corr < 0.3f ? neo::amber : neo::text;
        return neo::text;
    }

    // ---- loudness over time: the master's short-term loudness, the target, what's playing now
    void drawLoudnessGraph (juce::Graphics& g, juce::Rectangle<int> area)
    {
        neo::drawWell (g, area.toFloat(), 8.0f);
        auto r = area.reduced (44, 22).toFloat();
        r.removeFromBottom (0);
        g.setFont (neo::caps (9.0f)); g.setColour (neo::textFaint);
        g.drawText ("LOUDNESS OVER THE SONG (SHORT-TERM, 3 S)", area.reduced (12, 4).removeFromTop (14), juce::Justification::centredLeft);
        const float top = -4.0f, bottom = -36.0f;
        auto yOf = [&] (float lufs) { return r.getY() + r.getHeight() * (top - juce::jlimit (bottom, top, lufs)) / (top - bottom); };
        g.setFont (neo::font (9.5f));
        for (float l = -6.0f; l >= bottom; l -= 6.0f)
        {
            g.setColour (neo::edge.withAlpha (0.6f)); g.drawHorizontalLine ((int) yOf (l), r.getX(), r.getRight());
            g.setColour (neo::textFaint); g.drawText (juce::String ((int) l), juce::Rectangle<float> (area.getX() + 4.0f, yOf (l) - 6, 34, 12), juce::Justification::centredRight);
        }
        const auto t = Targets::main (session.edit().state);
        g.setColour (neo::good.withAlpha (0.8f));
        const float ty = yOf ((float) t.lufs);
        for (float x = r.getX(); x < r.getRight(); x += 8.0f) g.drawLine (x, ty, juce::jmin (x + 4.0f, r.getRight()), ty, 1.2f);
        g.setFont (neo::caps (8.0f));
        g.drawText (t.name.toUpperCase() + " " + juce::String (t.lufs, 0), juce::Rectangle<float> (r.getRight() - 160, ty - 13, 158, 11), juce::Justification::centredRight);
        const double len = juce::jmax (1.0, song.ok ? song.seconds : session.length().inSeconds());
        auto xOf = [&] (double sec) { return r.getX() + (float) (sec / len) * r.getWidth(); };
        if (song.ok && ! song.shortTerm.empty())
        {
            juce::Path p, fill;
            bool started = false;
            for (size_t k = 0; k < song.shortTerm.size(); ++k)
            {
                const float v = song.shortTerm[k];
                if (v < -70.0f) continue;
                const float x = xOf (1.5 + 0.5 * (double) k), y = yOf (v);
                if (! started) { p.startNewSubPath (x, y); fill.startNewSubPath (x, r.getBottom()); fill.lineTo (x, y); started = true; }
                else { p.lineTo (x, y); fill.lineTo (x, y); }
            }
            if (started)
            {
                fill.lineTo (fill.getCurrentPosition().x, r.getBottom()); fill.closeSubPath();
                g.setGradientFill (juce::ColourGradient (neo::red.withAlpha (0.35f), 0, r.getY(), neo::red.withAlpha (0.02f), 0, r.getBottom(), false));
                g.fillPath (fill);
                g.setColour (neo::teal); g.strokePath (p, juce::PathStrokeType (1.6f));
            }
            g.setColour (neo::amber.withAlpha (0.8f));
            const float iy = yOf ((float) song.m.lufs);
            g.drawHorizontalLine ((int) iy, r.getX(), r.getRight());
            g.setFont (neo::caps (8.0f));
            g.drawText ("INTEGRATED " + juce::String (song.m.lufs, 1), juce::Rectangle<float> (r.getX() + 4, iy + 2, 160, 11), juce::Justification::centredLeft);
            g.setColour (neo::textFaint);
            g.drawText (analysedFile.getFileName(), area.reduced (12, 4).removeFromTop (14), juce::Justification::centredRight, true);
        }
        else
        {
            g.setFont (neo::font (12.5f)); g.setColour (neo::textDim);
            g.drawFittedText (busy ? "Listening to the master..." : autoMix.stage() == "mastered"
                                  ? "Press ANALYZE to draw the master's loudness over the song (or play it: what plays is drawn as it goes)."
                                  : "Press MASTER: the master's loudness over the song is drawn here, against the target.",
                              r.toNearestInt().reduced (20, 0), juce::Justification::centred, 2);
        }
        // the stages: where each one took the master
        if (! autoMix.stageResults().empty())
        {
            const auto& sr = autoMix.stageResults();
            auto box = juce::Rectangle<float> (r.getRight() - 330, r.getY() + 14, 326, 16.0f * (float) sr.size() + 20).toNearestInt().toFloat();
            g.setColour (neo::bg.withAlpha (0.82f)); g.fillRoundedRectangle (box, 6.0f);
            g.setColour (neo::edge); g.drawRoundedRectangle (box, 6.0f, 1.0f);
            auto in = box.reduced (10, 4);
            g.setFont (neo::caps (8.0f)); g.setColour (neo::textFaint);
            g.drawText ("MASTERED IN " + juce::String ((int) sr.size()) + " STAGES", in.removeFromTop (14), juce::Justification::centredLeft);
            g.setFont (neo::font (10.5f));
            for (auto& st2 : sr)
            {
                auto line = in.removeFromTop (16);
                g.setColour (neo::red); g.drawText (juce::String (st2.stage), line.removeFromLeft (14), juce::Justification::centredLeft);
                g.setColour (neo::text);
                g.drawText (juce::String (st2.lufs, 1) + " LUFS   limiter " + juce::String (st2.limiting, 1) + " dB   clipper " + juce::String (st2.clip, 1) + " dB"
                            + (st2.controlled.isNotEmpty() ? "   held " + st2.controlled : juce::String()), line, juce::Justification::centredLeft, true);
                // and its level on the graph
                g.setColour (neo::red.withAlpha (0.35f));
                g.drawHorizontalLine ((int) yOf ((float) st2.lufs), r.getX(), r.getX() + 40);
            }
        }
        // what's played, live
        if (! live.empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.75f));
            for (auto& [half, v] : live) g.fillEllipse (xOf (half * 0.5) - 1.2f, yOf (v) - 1.2f, 2.4f, 2.4f);
        }
        const double pos = session.transport().getPosition().inSeconds();
        if (pos > 0 && pos < len)
        {
            g.setColour (neo::red); g.drawVerticalLine ((int) xOf (pos), r.getY(), r.getBottom());
        }
    }

    // ---- meters: true peak L/R, short-term against the target, limiter and Cutthroat
    void drawMeters (juce::Graphics& g, juce::Rectangle<int> area)
    {
        neo::drawWell (g, area.toFloat(), 8.0f);
        auto r = area.reduced (10, 8);
        g.setFont (neo::caps (9.0f)); g.setColour (neo::textFaint);
        g.drawText ("LEVELS", r.removeFromTop (14), juce::Justification::centredLeft);
        auto labels = r.removeFromBottom (14);
        const int n = 5, gap = 8, w = (r.getWidth() - gap * (n - 1)) / n;
        auto bar = [&] (int i, float v01, juce::Colour c, const juce::String& lab, float mark01 = -1.0f, bool down = false)
        {
            auto b = juce::Rectangle<int> (r.getX() + i * (w + gap), r.getY(), w, r.getHeight()).toFloat();
            g.setColour (juce::Colour (0xff1e1e22)); g.fillRoundedRectangle (b, 3.0f);
            v01 = juce::jlimit (0.0f, 1.0f, v01);
            auto f = down ? b.withHeight (b.getHeight() * v01) : b.withTrimmedTop (b.getHeight() * (1.0f - v01));
            g.setColour (c); g.fillRoundedRectangle (f, 3.0f);
            if (mark01 >= 0) { g.setColour (neo::good); g.fillRect (b.getX() - 2, b.getBottom() - b.getHeight() * mark01 - 1, b.getWidth() + 4, 2.0f); }
            g.setFont (neo::caps (7.5f)); g.setColour (neo::textFaint);
            g.drawText (lab, juce::Rectangle<int> ((int) b.getX() - 6, labels.getY(), (int) b.getWidth() + 12, 14), juce::Justification::centred);
        };
        auto dbPos = [] (float db) { return (db + 48.0f) / 48.0f; };
        auto peakCol = [&] (float db) { return db > -1.0f ? neo::bad : db > -6.0f ? neo::amber : neo::good; };
        const float dL = juce::Decibels::gainToDecibels (pkL, -100.0f), dR = juce::Decibels::gainToDecibels (pkR, -100.0f);
        bar (0, dbPos (dL), peakCol (dL), "PEAK L");
        bar (1, dbPos (dR), peakCol (dR), "PEAK R");
        const auto t = Targets::main (session.edit().state);
        auto lPos = [] (float l) { return (l + 40.0f) / 40.0f; };
        bar (2, lPos (st), std::abs (st - (float) t.lufs) <= 1.0f ? neo::good : neo::amber, "LUFS S", lPos ((float) t.lufs));
        bar (3, smoothGr / 12.0f, neo::red, "LIMITER", -1.0f, true);
        bar (4, smoothChop / 12.0f, neo::purple, "CLIPPER", -1.0f, true);
    }

    // ---- tone: the master's share of each band against the reference's
    void drawSpectrum (juce::Graphics& g, juce::Rectangle<int> area)
    {
        neo::drawWell (g, area.toFloat(), 8.0f);
        auto r = area.reduced (12, 8);
        g.setFont (neo::caps (9.0f)); g.setColour (neo::textFaint);
        g.drawText ("TONE AGAINST THE REFERENCE", r.removeFromTop (14), juce::Justification::centredLeft);
        if (! song.ok)
        {
            g.setFont (neo::font (11.5f)); g.setColour (neo::textDim);
            g.drawFittedText ("After MASTER (or ANALYZE): each band of the master against the reference song.", r, juce::Justification::centred, 3);
            return;
        }
        auto labels = r.removeFromBottom (14);
        g.setFont (neo::caps (8.0f));
        g.setColour (neo::red); g.drawText ("MASTER", labels.removeFromRight (60), juce::Justification::centredRight);
        if (haveRef) { g.setColour (neo::textDim); g.drawText ("REFERENCE", labels.removeFromRight (80), juce::Justification::centredRight); }
        const int n = Measure::numBands;
        const float cw = r.getWidth() / (float) n;
        float lo = 0, hi = -60;
        for (int k = 0; k < n; ++k) { lo = juce::jmin (lo, (float) song.m.share[k]); hi = juce::jmax (hi, (float) song.m.share[k]);
                                      if (haveRef) { lo = juce::jmin (lo, (float) refM.share[k]); hi = juce::jmax (hi, (float) refM.share[k]); } }
        lo -= 3.0f; hi += 1.0f;
        auto body = r.withTrimmedBottom (14);
        auto h = [&] (float v) { return body.getHeight() * (v - lo) / juce::jmax (1.0f, hi - lo); };
        for (int k = 0; k < n; ++k)
        {
            auto col = juce::Rectangle<float> (body.getX() + k * cw, (float) body.getY(), cw, (float) body.getHeight()).reduced (cw * 0.16f, 0);
            const float mh = h ((float) song.m.share[k]);
            if (haveRef)
            {
                const float rh = h ((float) refM.share[k]);
                g.setColour (neo::textFaint.withAlpha (0.45f));
                g.fillRoundedRectangle (col.withTrimmedRight (col.getWidth() * 0.5f).withTop (col.getBottom() - rh), 2.0f);
            }
            g.setColour (neo::red.withAlpha (0.85f));
            g.fillRoundedRectangle ((haveRef ? col.withTrimmedLeft (col.getWidth() * 0.5f) : col).withTop (col.getBottom() - mh), 2.0f);
            g.setColour (neo::textFaint); g.setFont (neo::caps (7.0f));
            g.drawText (juce::String (Measure::bandWords[k]).toUpperCase(), juce::Rectangle<float> (body.getX() + k * cw, (float) body.getBottom() + 1, cw, 12),
                        juce::Justification::centred, true);
            if (haveRef)
            {
                const double d = song.m.share[k] - refM.share[k];
                g.setColour (std::abs (d) > 2.0 ? neo::amber : neo::textDim);
                g.drawText ((d > 0 ? "+" : "") + juce::String (d, 1), col.withHeight (12).translated (0, 2), juce::Justification::centred);
            }
        }
    }

    // ---- stereo: correlation and width
    void drawStereo (juce::Graphics& g, juce::Rectangle<int> area)
    {
        neo::drawWell (g, area.toFloat(), 8.0f);
        auto r = area.reduced (12, 8);
        g.setFont (neo::caps (9.0f)); g.setColour (neo::textFaint);
        g.drawText ("STEREO", r.removeFromTop (14), juce::Justification::centredLeft);
        r.removeFromTop (8);
        auto line = [&] (const juce::String& lab, float v01, juce::Colour c, const juce::String& left, const juce::String& right, float centreMark)
        {
            g.setFont (neo::caps (8.0f)); g.setColour (neo::textDim);
            g.drawText (lab, r.removeFromTop (14), juce::Justification::centredLeft);
            auto b = r.removeFromTop (14).toFloat();
            g.setColour (juce::Colour (0xff1e1e22)); g.fillRoundedRectangle (b, 3.0f);
            if (centreMark >= 0) { g.setColour (neo::edgeHi); g.fillRect (b.getX() + b.getWidth() * centreMark, b.getY(), 1.0f, b.getHeight()); }
            const float x = b.getX() + b.getWidth() * juce::jlimit (0.0f, 1.0f, v01);
            g.setColour (c); g.fillRoundedRectangle (juce::Rectangle<float> (x - 3, b.getY() - 1, 6, b.getHeight() + 2), 2.0f);
            auto ends = r.removeFromTop (14);
            g.setFont (neo::caps (7.0f)); g.setColour (neo::textFaint);
            g.drawText (left, ends, juce::Justification::centredLeft); g.drawText (right, ends, juce::Justification::centredRight);
            r.removeFromTop (10);
        };
        line ("CORRELATION  " + juce::String (corr, 2), (corr + 1.0f) / 2.0f, corr < 0 ? neo::bad : corr < 0.3f ? neo::amber : neo::good, "-1 OUT OF PHASE", "+1 MONO", 0.5f);
        line ("WIDTH  " + juce::String (juce::roundToInt (wid * 100.0f)) + "%", wid / 1.2f, neo::red, "MONO", "WIDE", -1.0f);
        if (song.ok)
        {
            g.setFont (neo::font (11.0f)); g.setColour (neo::textDim);
            g.drawFittedText ("The master's side is " + juce::String (song.m.sideToMidDb, 1) + " dB under its centre"
                              + (haveRef ? " (the reference: " + juce::String (refM.sideToMidDb, 1) + " dB)." : juce::String (".")),
                              r, juce::Justification::topLeft, 3);
        }
    }
};
} // namespace cdd
