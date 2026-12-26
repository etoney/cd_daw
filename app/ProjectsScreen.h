#pragma once
// The Projects screen (what CDMC Crucible opens to) and the New Project steps: a name, then where to keep it.
#include "Session.h"
#include "NeonTheme.h"
#include "HeaderParts.h"

namespace cdd
{
//==============================================================================
/** New Project (or "save this as a project"): asks for a name, then where to keep the project folder. */
struct NewProjectFlow
{
    static void run (juce::Component* host, Session& session, bool fromThisSession,
                     std::unique_ptr<juce::FileChooser>& chooser, std::function<void (bool)> done)
    {
        juce::Component::SafePointer<juce::Component> safe (host);
        auto* w = new juce::AlertWindow (fromThisSession ? "Save as a project" : "New project",
                                         fromThisSession ? "Name the project. Its stems and references are copied into its folder."
                                                         : "Name the project. Next you'll choose where its folder goes.",
                                         juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", session.file() != juce::File() ? session.file().getFileNameWithoutExtension() : "Untitled");
        auto copy = std::make_shared<juce::ToggleButton> ("Copy the stems into the project folder");
        copy->setToggleState (true, juce::dontSendNotification);
        copy->setSize (360, 26);
        if (! fromThisSession) w->addCustomComponent (copy.get());
        w->addButton ("Next", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, copy, &session, &chooser, fromThisSession, done] (int res)
        {
            const auto name = w->getTextEditorContents ("name").trim();
            const bool copyAudio = copy->getToggleState();
            if (safe == nullptr || res != 1 || name.isEmpty()) { if (done) done (false); return; }
            auto start = ProjectList::defaultLocation();
            start.createDirectory();
            chooser = std::make_unique<juce::FileChooser> ("Where should the \"" + name + "\" folder go?", start);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [&session, name, copyAudio, fromThisSession, done] (const juce::FileChooser& fc)
            {
                auto where = fc.getResult();
                if (where == juce::File()) { if (done) done (false); return; }
                session.transport().stop (false, false);
                const bool ok = fromThisSession ? session.saveAsProject (where, name) : session.newProject (where, name, copyAudio);
                if (ok) ProjectList::setLastLocation (where);
                else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Project",
                                                             "The project folder couldn't be made in " + where.getFullPathName() + ".");
                if (done) done (ok);
            });
        }), true);
    }
};

//==============================================================================
class ProjectsScreen : public juce::Component, private juce::ListBoxModel
{
public:
    std::function<void()> onNew, onOpenOther, onBack;
    std::function<void (const juce::File&)> onOpen;

    ProjectsScreen()
    {
        for (auto* b : { &newBtn, &openBtn, &backBtn }) addAndMakeVisible (*b);
        newBtn.onClick = [this] { if (onNew) onNew(); };
        openBtn.onClick = [this] { if (onOpenOther) onOpenOther(); };
        backBtn.onClick = [this] { if (onBack) onBack(); };
        newBtn.setTooltip ("Make a project: a folder that holds its stems, references and exports");
        openBtn.setTooltip ("Open a project or session file from anywhere");
        backBtn.setTooltip ("Back to the open session");
        list.setModel (this);
        list.setRowHeight (58);
        list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        list.setOutlineThickness (0);
        addAndMakeVisible (list);
        // a newer build on the site: the same "Update available" link as the session's footer, bottom right here too
        // (Crucible opens to this screen, so this is where it's seen first)
        addChildComponent (updateLamp);
        updateLamp.onShown = [this] { resized(); repaint(); };
        refresh();
    }
    ~ProjectsScreen() override { list.setModel (nullptr); }
    UpdateLamp& getUpdateLamp() { return updateLamp; }
    juce::Rectangle<int> listBounds() const { return list.getBounds(); }
    std::unique_ptr<juce::FileChooser> chooser;

    void refresh()
    {
        entries = ProjectList::entries();
        list.updateContent();
        list.repaint();
        repaint();
    }
    void setCanGoBack (bool b) { backBtn.setVisible (b); resized(); }

    void paint (juce::Graphics& g) override
    {
        neo::fillBackground (g, getLocalBounds().toFloat());
        auto top = getLocalBounds().removeFromTop (64).toFloat();
        g.setColour (neo::bgTop); g.fillRect (top);
        g.setColour (neo::edge); g.drawHorizontalLine (63, 0, (float) getWidth());
        neo::drawMark (g, top.removeFromLeft (64).reduced (12));
        auto title = top.removeFromLeft (260);
        g.setColour (neo::text); g.setFont (neo::caps (15.0f));
        g.drawText ("CDMC CRUCIBLE", title.removeFromTop (38).toNearestInt(), juce::Justification::bottomLeft);
        g.setColour (neo::teal); g.setFont (neo::caps (10.5f));
        g.drawText ("PROJECTS", title.toNearestInt(), juce::Justification::topLeft);

        auto head = listArea().withHeight (26).translated (0, -30);
        g.setColour (neo::textFaint); g.setFont (neo::caps (9.5f));
        auto cols = columns (head);
        g.drawText ("PROJECT", cols[0], juce::Justification::centredLeft);
        g.drawText ("CHANGED", cols[1], juce::Justification::centredLeft);
        g.drawText ("TRACKS", cols[2], juce::Justification::centredLeft);
        g.drawText ("LAST EXPORT", cols[3], juce::Justification::centredLeft);

        if (entries.empty())
        {
            auto r = listArea().withHeight (120).translated (0, 40);
            g.setColour (neo::text); g.setFont (neo::caps (18.0f));
            g.drawText ("NO PROJECTS YET", r.removeFromTop (34), juce::Justification::centred);
            g.setColour (neo::textDim); g.setFont (neo::font (13.5f));
            g.drawText ("NEW PROJECT asks for a name and a place, and makes a folder for it.", r.removeFromTop (24), juce::Justification::centred);
            g.drawText ("Its stems are copied into Audio, references into References, and exports go to Bounces.", r.removeFromTop (22), juce::Justification::centred);
        }
    }
    void resized() override
    {
        auto top = getLocalBounds().removeFromTop (64).reduced (12, 14);
        backBtn.setBounds (top.removeFromRight (backBtn.isVisible() ? 140 : 0));
        if (backBtn.isVisible()) top.removeFromRight (8);
        openBtn.setBounds (top.removeFromRight (80));
        top.removeFromRight (8);
        newBtn.setBounds (top.removeFromRight (130));
        list.setBounds (listArea());
        if (updateLamp.isVisible())
            updateLamp.setBounds (getLocalBounds().removeFromBottom (footH).reduced (40, 0)
                                    .removeFromRight (UpdateLamp::width).withSizeKeepingCentre (UpdateLamp::width, 22));
    }

private:
    juce::TextButton newBtn { "NEW PROJECT" }, openBtn { "OPEN" }, backBtn { "BACK TO SESSION" };
    juce::ListBox list;
    UpdateLamp updateLamp;
    std::vector<ProjectList::Entry> entries;
    static constexpr int footH = 46;   // room under the list for the update link, when there is one

    juce::Rectangle<int> listArea() const
    {
        return getLocalBounds().withTrimmedTop (64 + 46).reduced (40, 0).withTrimmedBottom (updateLamp.isVisible() ? footH : 24);
    }
    static std::array<juce::Rectangle<int>, 4> columns (juce::Rectangle<int> r)
    {
        r = r.reduced (16, 0);
        const int w = r.getWidth();
        auto a = r.removeFromLeft (w * 40 / 100), b = r.removeFromLeft (w * 22 / 100), c = r.removeFromLeft (w * 10 / 100);
        return { a, b, c, r };
    }
    static juce::String when (juce::Time t)
    {
        auto now = juce::Time::getCurrentTime();
        if (t.toString (true, false) == now.toString (true, false)) return "Today " + t.formatted ("%H:%M");
        return t.formatted ("%b %d, %Y  %H:%M");
    }

    int getNumRows() override { return (int) entries.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= (int) entries.size()) return;
        auto& e = entries[(size_t) row];
        auto r = juce::Rectangle<int> (0, 0, w, h).reduced (0, 4).toFloat();
        g.setColour ((selected ? neo::panel.brighter (0.15f) : neo::panel).withAlpha (0.92f));
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (selected ? neo::teal.withAlpha (0.7f) : neo::edge);
        g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
        auto cols = columns (r.toNearestInt());
        auto nameR = cols[0];
        g.setColour (e.missing ? neo::textFaint : neo::text); g.setFont (neo::caps (13.0f));
        g.drawText (e.name, nameR.removeFromTop (nameR.getHeight() / 2 + 4), juce::Justification::bottomLeft, true);
        g.setColour (neo::textFaint); g.setFont (neo::font (11.0f));
        g.drawText (e.missing ? "Not found: " + e.file.getFullPathName() : e.file.getParentDirectory().getFullPathName(), nameR, juce::Justification::topLeft, true);
        g.setColour (neo::textDim); g.setFont (neo::font (12.5f));
        if (! e.missing)
        {
            g.drawText (when (e.modified), cols[1], juce::Justification::centredLeft);
            g.drawText (juce::String (e.tracks), cols[2], juce::Justification::centredLeft);
            g.drawText (e.lastExport != juce::File() ? e.lastExport.getFileName() + "  (" + when (e.lastExport.getLastModificationTime()) + ")"
                                                     : juce::String ("None yet"), cols[3], juce::Justification::centredLeft, true);
        }
    }
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { open (row); }
    /** A project whose folder moved: point at its folder (or its .crucible file); the list follows and it opens. */
    void locate (const juce::File& was)
    {
        chooser = std::make_unique<juce::FileChooser> ("Where is \"" + was.getFileNameWithoutExtension() + "\" now? Pick its folder or its project file",
                                                       was.getParentDirectory().getParentDirectory().isDirectory() ? was.getParentDirectory().getParentDirectory()
                                                                                                                   : ProjectList::defaultLocation(),
                                                       "*.crucible;*.cdsession");
        juce::Component::SafePointer<ProjectsScreen> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectDirectories,
                              [safe, was] (const juce::FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File()) return;
            const auto now = ProjectList::projectIn (fc.getResult(), was.getFileNameWithoutExtension());
            if (now == juce::File())
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Locate",
                    "There's no Crucible project in " + fc.getResult().getFullPathName() + ". Pick the project's folder or its .crucible file.");
                return;
            }
            ProjectList::replace (was, now);
            safe->refresh();
            if (safe->onOpen) safe->onOpen (now);
        });
    }
    void listBoxItemClicked (int row, const juce::MouseEvent& ev) override
    {
        if (row < 0 || row >= (int) entries.size()) return;
        if (! ev.mods.isPopupMenu()) { if (ev.getNumberOfClicks() == 1) open (row); return; }
        auto f = entries[(size_t) row].file;
        juce::PopupMenu m;
        m.addItem (1, "Open", f.existsAsFile());
        m.addItem (4, "Locate...", ! f.existsAsFile());
        m.addItem (2, "Show the folder", f.getParentDirectory().isDirectory());
        m.addSeparator();
        m.addItem (3, "Remove from this list (the files stay)");
        m.showMenuAsync (juce::PopupMenu::Options(), [this, f] (int r)
        {
            if (r == 1 && onOpen) onOpen (f);
            if (r == 2) f.existsAsFile() ? f.revealToUser() : f.getParentDirectory().revealToUser();
            if (r == 3) { ProjectList::remove (f); refresh(); }
            if (r == 4) locate (f);
        });
    }
    void open (int row)
    {
        auto& e = entries[(size_t) row];
        if (e.missing)
        {
            const auto f = e.file;
            juce::Component::SafePointer<ProjectsScreen> safe (this);
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Project not found",
                f.getFullPathName() + " isn't there any more. If you moved or renamed its folder, find it and Crucible will open it from there "
                "(its stems come along). Or right-click it to take it off the list.", "LOCATE...", "CANCEL", this,
                juce::ModalCallbackFunction::create ([safe, f] (int r) { if (safe != nullptr && r == 1) safe->locate (f); }));
            return;
        }
        if (onOpen) onOpen (e.file);
    }
};

//==============================================================================
/** The window's content: the Projects screen at launch, the session once one is open. */
template <typename DawViewType>
class CrucibleRoot : public juce::Component, private juce::Timer
{
public:
    CrucibleRoot (te::Engine& e, Session& s) : session (s), daw (e, s)
    {
        addAndMakeVisible (daw);
        addChildComponent (projects);
        projects.setLookAndFeel (&daw.getLookAndFeel());   // the same buttons as the session
        daw.onShowProjects = [this] { showProjects (true); };
        projects.onNew = [this] { NewProjectFlow::run (this, session, false, chooser, [this] (bool ok) { if (ok) showProjects (false); }); };
        projects.onOpen = [this] (const juce::File& f) { openFile (f); };
        projects.onOpenOther = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Open a project", ProjectList::defaultLocation(), "*.crucible;*.cdsession");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc) { if (fc.getResult() != juce::File()) openFile (fc.getResult()); });
        };
        projects.onBack = [this] { showProjects (false); };
        startTimerHz (4);
    }
    ~CrucibleRoot() override { projects.setLookAndFeel (nullptr); }
    DawViewType& getDaw() { return daw; }
    ProjectsScreen& getProjects() { return projects; }

    void showProjects (bool show)
    {
        if (show) { projects.refresh(); projects.setCanGoBack (session.file() != juce::File() || ! session.tracks().isEmpty()); }
        shownFile = session.file(); shownTracks = session.tracks().size();
        projects.setVisible (show);
        daw.setVisible (! show);
        (show ? (juce::Component&) projects : (juce::Component&) daw).grabKeyboardFocus();
    }
    bool showingProjects() const { return projects.isVisible(); }
    void resized() override { daw.setBounds (getLocalBounds()); projects.setBounds (getLocalBounds()); }

private:
    Session& session;
    DawViewType daw;
    ProjectsScreen projects;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File shownFile;
    int shownTracks = 0;

    void openFile (const juce::File& f)
    {
        session.transport().stop (false, false);
        if (session.open (f)) showProjects (false);
        else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Open", f.getFileName() + " couldn't be opened.");
    }
    // Claude opened or made something while the Projects screen was up: show it
    void timerCallback() override
    {
        if (projects.isVisible() && (session.file() != shownFile || session.tracks().size() != shownTracks)) showProjects (false);
    }
};
} // namespace cdd
