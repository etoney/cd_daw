#pragma once
// The user guide's pictures, from a made-up song (docs/guide/make.py puts them in the guide):
//   DawTests --guide-make <folder of stems> <reference.wav> <work folder>    mixes and masters the song into a project
//   DawTests --guide-shoot <work folder> <pictures folder>                   opens it and takes the pictures (2x)
namespace guide
{
static void shot (juce::Component& c, const juce::File& png, juce::Rectangle<int> area = {})
{
    auto img = c.createComponentSnapshot (area.isEmpty() ? c.getLocalBounds() : area, true, 2.0f);
    png.deleteFile();
    juce::FileOutputStream os (png);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::printf ("wrote %s\n", png.getFullPathName().toRawUTF8());
}
static cdd::DawControl& stages (cdd::DawControl& ai, cdd::AutoMix& am)
{
    ai.onStage = [&am] (const juce::String& c, const juce::var& a) { return am.command (c, a); };
    return ai;
}
static int make (const juce::File& stemsDir, const juce::File& ref, const juce::File& work)
{
    auto e = cdd::makeEngine ("CrucibleGuide");
    cdd::Session s (*e);
    s.newProject (work, "Night Drive");
    juce::Array<juce::File> stems;
    for (auto& f : stemsDir.findChildFiles (juce::File::findFiles, false, "*.wav")) stems.add (f);
    stems.sort();
    s.addStems (stems);
    s.addReference (ref);
    cdd::DawControl ai (s); cdd::AutoMix am (s, ai); stages (ai, am);
    const std::tuple<const char*, double, double> secs[] { { "Intro", 0, 8 }, { "Verse 1", 8, 24 }, { "Chorus 1", 24, 40 }, { "Verse 2", 40, 56 }, { "Chorus 2", 56, 72 }, { "Bridge", 72, 80 }, { "Chorus 3", 80, 96 } };
    for (auto& [n, a, b] : secs) ai.run ("sections", cdd::obj ({ { "action", "add" }, { "name", n }, { "start", a }, { "end", b } }));
    ai.run ("song", cdd::obj ({ { "tempo", 120 }, { "key", "Am" } }));
    am.runNow ("mix");
    for (auto& l : am.report()) std::printf ("    | %s\n", l.toRawUTF8());
    const auto pd = work.getChildFile ("Night Drive");
    s.save(); s.file().copyFileTo (pd.getChildFile ("mixed.crucible"));
    auto st = am.runNow ("master");
    for (auto& l : am.report()) std::printf ("    | %s\n", l.toRawUTF8());
    juce::File (st["master_file"].toString()).copyFileTo (work.getChildFile ("master.wav"));
    s.save(); s.file().copyFileTo (pd.getChildFile ("mastered.crucible"));
    return 0;
}
/** Plays a file into the meters by hand (there's no sound card here), so they show what they'd show. */
static void feed (cdd::DawView& v, const juce::File& wav, double at, double seconds = 6.0)
{
    auto r = readWav (wav);
    auto& out = v.getOutput();
    out.prepareToPlay (r.sr, 512);
    auto* tap = v.getSession().meterTap();
    if (tap != nullptr) tap->initialise ({ te::TimePosition(), r.sr, 512 });
    juce::MidiBuffer none;
    int k = 0;
    for (int i = juce::jmax (0, (int) ((at - seconds) * r.sr)); i + 512 < juce::jmin (r.buf.getNumSamples(), (int) (at * r.sr)); i += 512)
    {
        juce::AudioBuffer<float> b (2, 512);
        for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, r.buf, juce::jmin (c, r.buf.getNumChannels() - 1), i, 512);
        if (tap != nullptr)
        {
            auto copy = b;
            te::PluginRenderContext rc (&copy, juce::AudioChannelSet::stereo(), 0, 512, nullptr, 0.0, {}, true, false, false, true);
            tap->applyToBuffer (rc);
        }
        out.processBlock (b, none);
        if (++k % 8 == 0) pump (20);
    }
}
static int shoot (const juce::File& work, const juce::File& out)
{
    out.createDirectory();
    auto e = cdd::makeEngine ("CrucibleGuide");
    auto thumbs = [&] { for (int i = 0; i < 400 && ! te::SmartThumbnail::areThumbnailsFullyLoaded (*e); ++i) pump (50); pump (400); };
    auto show = [] (cdd::DawView& v, int w, int h) { v.aiNearby = [] { return true; }; v.setSize (w, h); v.addToDesktop (0); v.setVisible (true); pump (300); };
    {   // an empty session
        cdd::Session s (*e);
        cdd::DawView v (*e, s); show (v, 1400, 820);
        shot (v, out.getChildFile ("empty.png"));
    }
    {   // before MIX: the SOUND lane with the best fit for the stems, SUGGEST's list, and the choices before MIX
        cdd::Session s (*e);
        juce::Array<juce::File> stems;
        for (auto& f : work.getChildFile ("Night Drive/Audio").findChildFiles (juce::File::findFiles, false, "*.wav")) stems.add (f);
        stems.sort();
        s.newProject (work.getChildFile ("Before"), "Night Drive"); s.addStems (stems);
        cdd::DawView v (*e, s); show (v, 1600, 1000);
        for (int i = 0; i < 2400 && s.bestFit() == 0; ++i) pump (50);
        thumbs();
        std::printf ("best fit: %d (%s)\n", s.bestFit(), s.bestFitWhy().toRawUTF8());
        shot (v, out.getChildFile ("before.png"));
        shot (v, out.getChildFile ("soundlane.png"), v.getLocalArea (&v.soundLane(), v.soundLane().getLocalBounds()));
        s.edit().state.setProperty ("cdSoundsShown", true, nullptr);
        juce::Array<juce::var> songs;
        songs.add (cdd::obj ({ { "artist", "Alter Bridge" }, { "title", "Open Your Eyes" }, { "album", "One Day Remains" }, { "year", "2004" }, { "why", "Full band all the way, layered guitars under a soaring lead vocal, close in tempo." } }));
        songs.add (cdd::obj ({ { "artist", "Shinedown" }, { "title", "Second Chance" }, { "album", "The Sound of Madness" }, { "year", "2008" }, { "why", "The vocal on top of a full band, a clean low end and wide guitars." } }));
        try { v.getControl().run ("suggest", cdd::obj ({ { "action", "post" }, { "genre", "Hard rock" }, { "vocals", "Forward" }, { "vocals_why", "The singer leads clearly in both." }, { "suggestions", songs } })); } catch (const std::exception& x) { std::printf ("suggest: %s\n", x.what()); }
        v.getSide().refreshChanges(); v.getSide().show (true); pump (300);
        shot (v, out.getChildFile ("suggestions.png"), v.getSide().getBounds());
        neo::LookAndFeel lf; juce::LookAndFeel::setDefaultLookAndFeel (&lf);
        {
            cdd::StageBar::BeforeMixPanel panel (2, s.sound(), {});
            juce::AlertWindow w ("Before MIX", {}, juce::MessageBoxIconType::NoIcon);
            w.addCustomComponent (&panel); w.addButton ("START MIX", 1); w.addButton ("CANCEL", 0); w.setVisible (true); pump (200);
            shot (w, out.getChildFile ("beforemix.png"));
        }
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        s.save();
    }
    {   // the mix: the overview, the header, the steps, sections, the chain, suggestions, a review
        cdd::Session s (*e);
        work.getChildFile ("Night Drive/mixed.crucible").copyFileTo (work.getChildFile ("Night Drive/Night Drive.crucible"));
        if (! s.open (work.getChildFile ("Night Drive/Night Drive.crucible"))) { std::printf ("no mixed session\n"); return 1; }
        cdd::DawView v (*e, s); show (v, 1600, 1000);
        auto& ai = v.getControl();
        auto find = [&] (const juce::String& n) { te::AudioTrack* r = nullptr; for (auto* t : s.tracks()) if (t->getName().contains (n)) r = t; return r; };
        for (auto* f : s.folders()) cdd::Session::setFolderCollapsed (*f, false);
        auto& view = v.getView();
        auto fit = [&] { view.pps = (v.getWidth() - 330.0 - cdd::SidePanel::width) / s.length().inSeconds(); if (view.changed) view.changed(); v.getArea().refresh(); pump (200); };
        ai.run ("review", cdd::obj ({ { "action", "clear" } }));
        fit(); thumbs();
        const auto mix = work.getChildFile ("mix.wav"); if (! mix.existsAsFile()) s.renderMix (mix, 24);
        auto* vox = find ("Lead Vox");
        for (auto* fx : cdd::Session::chain (*vox)) if (juce::String (fx->kind()) == "eq") cdd::EffectCard::openIds().insert (fx->itemID.toString());
        v.selectTrack (vox); v.getSide().show (false); v.getSide().getChain().refresh();
        s.transport().setPosition (te::TimePosition::fromSeconds (33.0));
        s.save();
        pump (300); feed (v, mix, 33.0);
        shot (v, out.getChildFile ("overview.png"));
        for (auto* f : s.folders()) if (f->getName().containsIgnoreCase ("drum")) cdd::Session::setFolderCollapsed (*f, true);   // the cover: the drums closed, so more of the band shows
        v.getArea().rebuild(); s.save(); pump (300); feed (v, mix, 33.0, 3.0);
        shot (v, out.getChildFile ("cover.png"));
        for (auto* f : s.folders()) cdd::Session::setFolderCollapsed (*f, false);
        v.getArea().rebuild();
        // the chain panel, a vocal and a guitar
        v.setSize (1600, 1200); pump (200);
        for (auto* fx : cdd::Session::chain (*vox)) if (juce::String (fx->kind()) == "leveler") cdd::EffectCard::openIds().insert (fx->itemID.toString());
        v.getSide().getChain().refresh(); feed (v, mix, 33.0, 3.0);
        shot (v, out.getChildFile ("chain_vocal.png"), v.getSide().getBounds());
        auto* gtr = find ("Lead Gtr");
        bool delay = false;
        for (auto* fx : cdd::Session::chain (*gtr))
        {
            const juce::String k (fx->kind()); delay = delay || k == "delay";
            if (k == "deadair" || k == "delay" || k == "compressor") cdd::EffectCard::openIds().insert (fx->itemID.toString());
        }
        v.selectTrack (gtr); v.getSide().getChain().refresh(); pump (400); feed (v, mix, 33.0, 3.0);
        shot (v, out.getChildFile ("chain_guitar.png"), v.getSide().getBounds());
        // a review at the top of CHANGES
        ai.run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_mix" }, { "summary", "The mix sits close to the reference and the vocal is on top. Two things to fix before the master." },
            { "findings", juce::Array<juce::var> { cdd::obj ({ { "kind", "issue" }, { "track", "Lead Vox" }, { "text", "The boost at 3 kHz is a little hard on the loud notes: eased by 1.5 dB." } }),
                                                   cdd::obj ({ { "kind", "suggestion" }, { "track", "Backing Vox 1" }, { "text", "Panned wider, so the chorus opens up." } }),
                                                   cdd::obj ({ { "kind", "good" }, { "text", "Kick and bass share the low end cleanly." } }) } },
            { "changes", juce::Array<juce::var> { cdd::obj ({ { "command", "set-track" }, { "track", find ("Backing Vox 1")->itemID.toString() }, { "pan", -0.6 }, { "reason", "Wider backing vocals open the chorus up." } }),
                                                  cdd::obj ({ { "command", "set-track" }, { "track", find ("Backing Vox 2")->itemID.toString() }, { "pan", 0.6 }, { "reason", "The other side of the pair." } }) } } }));
        v.getSide().refreshChanges(); pump (300);
        shot (v, out.getChildFile ("review.png"), v.getSide().getBounds());
        // sections: closer in, a marker picked
        v.setSize (1600, 1000); v.getSide().show (false);
        fit();
        auto ms = s.markers();
        for (auto m : ms) if (std::abs ((double) m["time"] - 24.0) < 1.0) view.selectedMarker = m["id"].toString();
        v.getArea().refresh(); v.repaint(); pump (300);
        shot (v, out.getChildFile ("markers.png"));
        // the working window
        auto& am = v.getAutoMix();
        am.start ("refine");
        for (int i = 0; i < 400 && am.progress() < 0.12; ++i) pump (50);
        pump (100);
        shot (v, out.getChildFile ("working.png"));
        am.stop(); while (am.inAStep() || am.isRunning()) pump (10);
    }
    {   // the mastering page
        cdd::Session s (*e);
        work.getChildFile ("Night Drive/mastered.crucible").copyFileTo (work.getChildFile ("Night Drive/Night Drive.crucible"));
        if (! s.open (work.getChildFile ("Night Drive/Night Drive.crucible"))) { std::printf ("no mastered session\n"); return 1; }
        cdd::DawView v (*e, s); show (v, 1600, 1000);
        s.transport().setPosition (te::TimePosition::fromSeconds (66.0));
        v.showMasterPage (true);
        v.getMasterPage().analyze (work.getChildFile ("master.wav"));
        for (int i = 0; i < 400 && ! v.getMasterPage().analysed(); ++i) pump (50);
        v.getControl().run ("review", cdd::obj ({ { "action", "post" }, { "stage", "after_master" }, { "summary", "The master is loud and clear, and close to the reference in every band." },
            { "findings", juce::Array<juce::var> { cdd::obj ({ { "kind", "good" }, { "text", "No limiter works hard, so the drums keep their punch." } }) } } }));
        v.getSide().refreshChanges(); s.save();
        pump (300); feed (v, work.getChildFile ("master.wav"), 66.0, 20.0);
        shot (v, out.getChildFile ("mastering.png"));
    }
    {   // the Projects screen
        cdd::ProjectList::listFile().deleteFile();
        cdd::Session s (*e);
        auto pw = work.getChildFile ("Projects");
        juce::Array<juce::File> all;
        for (auto& f : work.getChildFile ("Night Drive").getChildFile ("Audio").findChildFiles (juce::File::findFiles, false, "*.wav")) all.add (f);
        int n = 9;
        for (auto name : { "Paper Crowns", "Last Train Home", "Night Drive" })
        {
            auto some = all; while (some.size() > n) some.removeLast(); n += 2;
            s.newProject (pw, name); s.addStems (some); s.save();
            if (juce::String (name) != "Last Train Home") work.getChildFile ("master.wav").copyFileTo (s.bouncesFolder().getChildFile (juce::String (name) + " - Master.wav"));
        }
        cdd::CrucibleRoot<cdd::DawView> root (*e, s);
        root.setSize (1400, 460); root.addToDesktop (0); root.setVisible (true);
        root.showProjects (true); pump (300);
        shot (root, out.getChildFile ("projects.png"));
        cdd::ProjectList::listFile().deleteFile();
    }
    return 0;
}
} // namespace guide
