// CDMC Crucible. Built on Tracktion Engine (GPLv3) and JUCE.
#include "DawView.h"
#include "DawLink.h"

class DawApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return cdd::appName; }
    const juce::String getApplicationVersion() override { return CD_DAW_VERSION; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String& args) override
    {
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
        auto f = juce::File::getCurrentWorkingDirectory().getChildFile (args.unquoted().trim());
        const bool opened = args.isNotEmpty() && cdd::isSessionFile (f) && session->open (f);
        root.showProjects (! opened);   // it opens to the Projects screen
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
    void shutdown() override
    {
        link = nullptr;
        window = nullptr;
        session = nullptr;
        engine = nullptr;
    }
    void systemRequestedQuit() override { quit(); }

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

    std::unique_ptr<tracktion::Engine> engine;
    std::unique_ptr<cdd::Session> session;
    std::unique_ptr<Window> window;
    std::unique_ptr<cdd::DawLink> link;
};

START_JUCE_APPLICATION (DawApp)
