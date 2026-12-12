// Castle Danger DAW. Built on Tracktion Engine (GPLv3) and JUCE.
#include "DawView.h"
#include "DawLink.h"

class DawApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Castle Danger DAW"; }
    const juce::String getApplicationVersion() override { return CD_DAW_VERSION; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String& args) override
    {
        engine = cdd::makeEngine ("Castle Danger DAW");
        session = std::make_unique<cdd::Session> (*engine);
        window = std::make_unique<Window> (*engine, *session);
        link = std::make_unique<cdd::DawLink> (*session);   // Overlord (Claude) runs the DAW through this
        if (auto* v = dynamic_cast<cdd::DawView*> (window->getContentComponent()))
        {
            v->aiNearby = [this] { return link != nullptr && link->overlordNearby(); };
            link->onCommand = [v] (const juce::String& c, bool ok) { if (c != "session") v->showActivity (c, ok); };
        }
        auto f = juce::File::getCurrentWorkingDirectory().getChildFile (args.unquoted().trim());
        if (args.isNotEmpty() && f.hasFileExtension (cdd::sessionExtension)) session->open (f);
    }
    void anotherInstanceStarted (const juce::String& args) override
    {
        juce::File f (args.unquoted().trim());
        if (f.hasFileExtension (cdd::sessionExtension)) session->open (f);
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
            : DocumentWindow ("Castle Danger DAW", neo::bg, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new cdd::DawView (e, s), false);
            setResizable (true, false);
            setResizeLimits (980, 520, 10000, 10000);
            centreWithSize (1400, 820);
            setVisible (true);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    std::unique_ptr<tracktion::Engine> engine;
    std::unique_ptr<cdd::Session> session;
    std::unique_ptr<Window> window;
    std::unique_ptr<cdd::DawLink> link;
};

START_JUCE_APPLICATION (DawApp)
