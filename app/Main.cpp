// CDMC Crucible. Built on Tracktion Engine (GPLv3) and JUCE (AGPLv3); see THIRD-PARTY-NOTICES.txt.
#include "DawView.h"
#include "DawLink.h"
#include "ClaudeConnect.h"

class DawApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return cdd::appName; }
    const juce::String getApplicationVersion() override { return CD_DAW_VERSION; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String& args) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel (&look);   // pop-ups are their own windows: without this they're plain grey
        engine = cdd::makeEngine (cdd::appName);
        session = std::make_unique<cdd::Session> (*engine);
        window = std::make_unique<Window> (*engine, *session);
        link = std::make_unique<cdd::DawLink> (*session);   // Overlord (Claude) runs the DAW through this
        auto& root = window->root();
        auto& v = root.getDaw();
        v.aiNearby = [this] { return link != nullptr && link->overlordNearby(); };
        link->getControl().onStage = [&v] (const juce::String& c, const juce::var& a) { return v.getAutoMix().command (c, a); };
        link->getControl().busyWith = [&v] { return v.getAutoMix().isRunning() ? v.getAutoMix().kind() : juce::String(); };
        link->onCommand = [&v] (const juce::String& c, bool ok) { if (c != "session") v.showActivity (c, ok); };
        const auto crashed = cdd::Recovery::pending();   // the last run didn't quit: its auto-save, if it's newer
        cdd::Recovery::markRunning();
        auto f = juce::File::getCurrentWorkingDirectory().getChildFile (args.unquoted().trim());
        const bool opened = args.isNotEmpty() && cdd::isSessionFile (f) && session->open (f);
        root.showProjects (! opened);   // it opens to the Projects screen
        if (crashed.any()) offerRecovery (crashed);
        // Claude for Windows keeps its own copy of its settings: if Crucible is connected in one copy but missing
        // from another, it's put back (see ClaudeConnect.h), and the person is told to restart Claude
        if (! cdd::claudeconnect::repair (cdd::claudeconnect::settingsFiles()).isEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Crucible reconnected to Claude",
                "The Claude app's settings were missing Crucible, so Crucible put itself back.\n\n"
                "Quit Claude completely (on Windows, from the system tray too) and open it again. Then Claude can work in Crucible.", "OK");
    }
    void anotherInstanceStarted (const juce::String& args) override
    {
        juce::File f (args.unquoted().trim());
        if (! cdd::isSessionFile (f) || window == nullptr || f == session->file()) return;
        auto& v = window->root().getDaw();
        if (v.getAutoMix().isRunning())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Crucible is working",
                                                    "Wait for it to finish (or press STOP), then open " + f.getFileNameWithoutExtension() + ".", "OK");
            return;
        }
        auto open = [this, f] { if (session->open (f) && window != nullptr) window->root().showProjects (false); };
        if (! session->edit().hasChangedSinceSaved() || session->tracks().isEmpty()) { open(); return; }
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Open " + f.getFileNameWithoutExtension() + "?",
                                            "This session has changes that aren't saved. Opening another one loses them.",
                                            "Open (lose the changes)", "Cancel", nullptr,
                                            juce::ModalCallbackFunction::create ([open] (int ok) { if (ok == 1) open(); }));
    }
    /** Crucible stopped without quitting last time: offer its auto-save back. */
    void offerRecovery (const cdd::Recovery::Pending& p)
    {
        const auto name = p.session != juce::File() ? p.session.getFileNameWithoutExtension() : juce::String ("an untitled session");
        juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::WarningIcon, "Crucible didn't close properly",
            "It stopped while you were working on " + name + ". An auto-save from " + p.when.formatted ("%H:%M") + " has changes that "
            "weren't saved.\n\nRestore it? Your saved file is kept as \"" + name + " before recovery\" in the Autosave folder.",
            "Restore", p.session.existsAsFile() ? "Open the last save" : "Not now", "Not now", nullptr,
            juce::ModalCallbackFunction::create ([this, p] (int r)
            {
                if (window == nullptr) return;
                if (r == 1 && session->restoreAutosave (p.autosave, p.session)) window->root().showProjects (false);
                else if (r == 2 && p.session.existsAsFile() && session->open (p.session)) window->root().showProjects (false);
            }));
    }
    void shutdown() override
    {
        cdd::Recovery::markClean();   // a clean quit: nothing to offer back next time
        link = nullptr;
        window = nullptr;
        session = nullptr;
        engine = nullptr;
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }
    /** Quitting with changes that aren't saved: ask first (and never while Crucible is working). */
    void systemRequestedQuit() override
    {
        if (window == nullptr || session == nullptr) { quit(); return; }
        auto& v = window->root().getDaw();
        if (v.getAutoMix().isRunning())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Crucible is working",
                                                    "Press STOP (or wait for it to finish), then quit.", "OK");
            return;
        }
        if (session->tracks().isEmpty() || (! session->edit().hasChangedSinceSaved() && session->file() != juce::File())) { quit(); return; }
        juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::QuestionIcon, "Save before quitting?",
            "This session has changes that aren't saved.", session->file() != juce::File() ? "Save" : "Save As...", "Don't Save", "Cancel", nullptr,
            juce::ModalCallbackFunction::create ([this] (int r)
            {
                if (r == 0) return;   // cancel
                if (r == 1)
                {
                    if (session->file() != juce::File()) { if (! session->save()) return; }
                    else { session->autosave(); window->root().getDaw().saveFromQuit(); return; }   // untitled: it becomes a project first
                }
                quit();
            }));
    }

private:
    struct Window : public juce::DocumentWindow
    {
        Window (tracktion::Engine& e, cdd::Session& s)
            : DocumentWindow (cdd::appName + juce::String (" (build ") + CD_DAW_BUILD + ")", neo::bg, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new cdd::CrucibleRoot<cdd::DawView> (e, s), false);
           #if JUCE_MAC
            juce::MenuBarModel::setMacMainMenu (&root().getDaw());   // the menus in the Mac's menu bar
           #else
            setMenuBar (&root().getDaw());                        // the menus along the top of the window
           #endif
            setResizable (true, false);
            setResizeLimits (980, 520, 10000, 10000);
            centreWithSize (1400, 820);
            setVisible (true);
        }
        ~Window() override
        {
           #if JUCE_MAC
            juce::MenuBarModel::setMacMainMenu (nullptr);
           #else
            setMenuBar (nullptr);
           #endif
        }
        cdd::CrucibleRoot<cdd::DawView>& root() { return *dynamic_cast<cdd::CrucibleRoot<cdd::DawView>*> (getContentComponent()); }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    neo::LookAndFeel look;
    std::unique_ptr<tracktion::Engine> engine;
    std::unique_ptr<cdd::Session> session;
    std::unique_ptr<Window> window;
    std::unique_ptr<cdd::DawLink> link;
};

START_JUCE_APPLICATION (DawApp)
