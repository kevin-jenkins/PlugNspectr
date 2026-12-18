// Biltroy Scope's editor (backlog #77): each role renders what it should, and
// the view follows the role as it changes.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeAbout.h"
#include "Frame/ScopeBrand.h"
#include "Frame/ScopeControls.h"
#include "Views/Plot.h"
#include "Views/ViewOptions.h"
#include "Theme/ScopeTheme.h"
#include "test_window.h"
#include "PnsNames.h"   // Post's names, Scope's build
#include "BiltroyThemeTokens.h"

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "waits.h"

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;

namespace
{
struct Rig
{
    scope::RoleShared shared;
    BiltroyScopeProcessor p;
    std::unique_ptr<BiltroyScopeEditor> e;

    Rig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p.attachRoleForTest (&shared);
        p.prepareToPlay (48000.0, 512);
    }
    BiltroyScopeEditor& open()
    {
        close();   // the old window goes first
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p.createEditorIfNeeded()));   // as a host opens it
        REQUIRE (e != nullptr);
        return *e;
    }
    // Closes the window as a host does: the processor hears of it first.
    void close()
    {
        if (e != nullptr) p.editorBeingDeleted (e.get());
        e.reset();
    }
    ~Rig() { close(); }
};

// Paints the whole editor, as a host would, and checks it isn't blank.
bool rendersSomething (juce::Component& c)
{
    const auto img = c.createComponentSnapshot (c.getLocalBounds());
    juce::Colour first = img.getPixelAt (0, 0);
    for (int y = 0; y < img.getHeight(); y += 7)
        for (int x = 0; x < img.getWidth(); x += 7)
            if (img.getPixelAt (x, y) != first) return true;
    return false;
}
} // namespace

TEST_CASE ("Scope UI: the Post role shows the window frame, with the role switch in its title bar")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Post);
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.frameForTest()->isVisible());
    CHECK (e.getWidth()  >= 960);
    CHECK (e.getHeight() >= 600);
    CHECK (e.frameForTest()->getBounds() == e.getLocalBounds());
    CHECK (e.roleBoxForTest().isVisible());
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
    CHECK (e.frameForTest()->layoutForTest().titleBar.contains (e.roleBoxForTest().getBounds()));
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the Pre role shows the small Pre panel")
{
    Rig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.getWidth()  == BiltroyScopeEditor::kPanelW);
    CHECK (e.getHeight() == BiltroyScopeEditor::kPanelH);
    // Not linked, whatever else runs on this machine (the link is machine-wide).
    e.setPreStatusForTest (false, false, 0.0f);
    CHECK (e.panelText().bar == "BEFORE THE PLUGIN");
    CHECK (e.panelText().title == "No Scope after your plugin yet");
    CHECK (e.showMainButtonForTest().isVisible());
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: a lone instance says what to do")
{
    Rig r;
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Unknown);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.panelText().title.startsWith ("Finding its place"));
    CHECK (e.panelText().status == "Only this Scope is running.");
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the view follows the role switch, both ways")
{
    Rig r;
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Unknown);

    e.roleBoxForTest().setSelectedId (3, juce::sendNotificationSync);   // Post
    CHECK (r.p.roleSetting() == Setting::Post);
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.frameForTest() != nullptr);

    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationSync);   // Pre
    CHECK (r.p.roleSetting() == Setting::Pre);
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.getWidth() == BiltroyScopeEditor::kPanelW);

    // A setting changed elsewhere (a project load) shows on the next refresh.
    r.p.setRoleSetting (Setting::Post);
    e.refreshForTest();
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
}

TEST_CASE ("Scope UI: choosing a role tells the host the project changed")
{
    struct Watch : juce::AudioProcessorListener
    {
        int changes = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            if (d.nonParameterStateChanged) ++changes;
        }
    } watch;
    Rig r;
    auto& e = r.open();
    r.p.addListener (&watch);
    // The role is saved with the project: a host that isn't told may close
    // it without asking, and the choice is lost (#141).
    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationSync);   // Pre
    CHECK (watch.changes == 1);
    e.roleBoxForTest().setSelectedId (1, juce::sendNotificationSync);   // Auto
    CHECK (watch.changes == 2);
    // A setting changed elsewhere (a project load) is not the user's edit.
    r.p.setRoleSetting (Setting::Post);
    e.refreshForTest();
    CHECK (watch.changes == 2);
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
    r.p.removeListener (&watch);
}

TEST_CASE ("Scope UI: a role picked from the menu survives a refresh before its change arrives")
{
    struct Watch : juce::AudioProcessorListener
    {
        int changes = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            if (d.nonParameterStateChanged) ++changes;
        }
    } watch;
    Rig r;
    auto& e = r.open();
    r.p.addListener (&watch);
    // The popup sets its pick with an asynchronous change, as a host's menu
    // does; the editor's timer can tick in between (#141).
    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationAsync);   // Pre
    e.refreshForTest();
    pnst::pumpMessages (50);
    CHECK (r.p.roleSetting() == Setting::Pre);
    CHECK (e.roleBoxForTest().getSelectedId() == 2);
    CHECK (watch.changes == 1);
    r.p.removeListener (&watch);
}

TEST_CASE ("Scope UI: leaving the Post role stops listening to the difference")
{
    // The frame's tabs turn listening off when they go away; leaving the Post
    // view must take it away, not just hide it.
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    r.p.postProcessor().setNullActive (true);
    r.p.postProcessor().setNullListen (true);
    r.p.setRoleSetting (Setting::Pre);
    e.refreshForTest();
    CHECK (e.frameForTest() == nullptr);
    CHECK_FALSE (r.p.postProcessor().isNullListening());
    CHECK_FALSE (r.p.postProcessor().isNullActive());
}

TEST_CASE ("Scope UI: Post's interface names Biltroy Scope, not PlugNspectr")
{
    CHECK (juce::String (PnsNames::kProduct) == "Biltroy Scope");
    CHECK (juce::String (PnsNames::kSearching).contains ("Scope"));
    CHECK_FALSE (juce::String (PnsNames::kNeedsBoth).contains ("PlugNspectr"));
}

TEST_CASE ("Scope UI: a partner but nothing to tell the order by says to press play")
{
    // Two instances, the host calling both with a stamp that never moves
    // (stopped, no host time): no votes, so the panel asks for play rather
    // than claiming the order can't be told.
    scope::RoleShared shared;
    std::memset ((void*) &shared, 0, sizeof (shared));
    BiltroyScopeProcessor a, b;
    a.attachRoleForTest (&shared); b.attachRoleForTest (&shared);
    a.prepareToPlay (48000.0, 512); b.prepareToPlay (48000.0, 512);
    juce::MidiBuffer midi;
    const auto now = juce::Time::getMillisecondCounter();
    for (int i = 0; i < 20; ++i)
        for (auto* p : { &a, &b })
        {
            p->setBlockClockForTest (now, 0);
            juce::AudioBuffer<float> buf (2, 512);
            buf.clear();
            p->processBlock (buf, midi);
        }
    std::unique_ptr<BiltroyScopeEditor> e (dynamic_cast<BiltroyScopeEditor*> (b.createEditor()));
    REQUIRE (e != nullptr);
    CHECK (e->panelText().detail.contains ("Press play"));
}

TEST_CASE ("Scope UI: Scope's own panel and frame wear the Biltroy theme (#92)")
{
    namespace tk = biltroy::theme;
    {
        Rig r;
        r.p.setRoleSetting (Setting::Pre);
        auto& e = r.open();
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        CHECK (img.getPixelAt (2, 2).getARGB() == tk::colour::surface::bar);   // the title bar
        CHECK (img.getPixelAt (2, tk::size::titleBar + 4).getARGB() == tk::colour::surface::window);
        // Inside the role switch, above its text: the control surface.
        const auto box = e.roleBoxForTest().getBounds();
        CHECK (img.getPixelAt (box.getCentreX(), box.getY() + 2).getARGB() == tk::colour::surface::control);
        // The title is drawn in the primary text colour: some pixel of it is exactly that.
        bool titleInk = false;
        for (int y = tk::size::titleBar + tk::size::panelPadding; y < tk::size::titleBar + tk::size::panelPadding + 34 && ! titleInk; ++y)
            for (int x = tk::size::panelPadding; x < e.getWidth() / 2 && ! titleInk; ++x)
                titleInk = img.getPixelAt (x, y).getARGB() == tk::colour::text::primary;
        CHECK (titleInk);
    }
    {
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        CHECK (img.getPixelAt (2, e.getHeight() - 3).getARGB() == tk::colour::surface::bar);
    }
}

//==============================================================================
// The window frame (kevin-jenkins/biltroy-bench-backlog#93)
namespace
{
int textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}

// Every control on show in the Post window, in the window's coordinates.
std::vector<juce::Component*> shownControls (BiltroyScopeEditor& e)
{
    std::vector<juce::Component*> out { &e.roleBoxForTest() };
    for (auto* c : e.frameForTest()->getChildren())
        if (c->isVisible()) out.push_back (c);
    return out;
}
} // namespace

TEST_CASE ("Scope UI: the frame fits at 960 x 600, 1280 x 800 and 2560 x 1600: nothing overlaps or clips (#93)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    for (auto [w, h] : { std::pair { 960, 600 }, std::pair { 1280, 800 }, std::pair { 2560, 1600 } })
    {
        CAPTURE (w); CAPTURE (h);
        e.setSize (w, h);
        CHECK (f.getBounds() == e.getLocalBounds());
        for (int tab = 0; tab < PostTabIds::TabCount; ++tab)
        {
            CAPTURE (tab);
            f.contentForTest().switchTab (tab);

            // Each tab lives in the plot area, and nothing of its own reaches out of it.
            CHECK (f.contentForTest().getBounds() == f.layoutForTest().plot);
            // ...and draws its own controls in the Scope look (#125).
            for (auto* v : f.contentForTest().getChildren())
            {
                CHECK (dynamic_cast<scope::ControlsLookAndFeel*> (&v->getLookAndFeel()) != nullptr);
                if (! v->isVisible()) continue;
                CHECK (f.contentForTest().getLocalBounds().contains (v->getBounds()));
                for (auto* c : v->getChildren())
                    if (c->isVisible())
                    {
                        CAPTURE (c->getName());
                        CHECK (v->getLocalBounds().contains (c->getBounds()));
                    }
            }

            const auto controls = shownControls (e);
            for (size_t i = 0; i < controls.size(); ++i)
            {
                CAPTURE (controls[i]->getName());
                CHECK (e.getLocalBounds().contains (controls[i]->getBounds()));
                for (size_t j = i + 1; j < controls.size(); ++j)
                    CHECK_FALSE (controls[i]->getBounds().intersects (controls[j]->getBounds()));
            }

            // Every tab's name fits its tab, selected (bold) or not.
            float minLabel = 1000.0f, maxLabel = 0.0f;
            for (int i = 0; i < PostTabIds::TabCount; ++i)
            {
                auto& ft = f.tabForTest (i);
                CAPTURE (ft.getName());
                CHECK (textWidth (ft.labelFont(), ft.getName()) <= ft.getWidth() - 2 * ft.labelPad());
                CHECK (ft.labelPad() >= 1);
                // ...at (all but) its design size from 1280 up: "Compression" is a
                // pixel or two wider than the 74 px design tab. Only a narrower
                // window shrinks it further, and never to the floor.
                // Every label's design size is the tab style's pixel height,
                // bold or not (fonts turn points into pixels by their own metrics).
                const auto design = scope::theme::font (tk::font::tab);
                if (w >= tk::size::windowW) CHECK (ft.labelFont().getHeight() >= 0.9f * design.getHeight());
                else                        CHECK (ft.labelFont().getHeight() >= scope::FrameTab::kMinLabelHeight + 1.0f);
                // Tabs are sized from their labels, so even the smallest window keeps
                // every label close to its design size, whatever the platform's metrics.
                CHECK (ft.labelFont().getHeight() >= 0.8f * design.getHeight());
                minLabel = juce::jmin (minLabel, ft.labelFont().getHeight());
                maxLabel = juce::jmax (maxLabel, ft.labelFont().getHeight());
            }
            // ...and they shrink alike: one scale for the whole dock.
            CHECK (maxLabel - minLabel <= 0.01f);

            // The question line is drawn unscaled: it must fit its row.
            const auto t = f.headlineText();
            CHECK (textWidth (scope::theme::font (tk::font::question), t.question) <= f.layoutForTest().question.getWidth());
            CHECK (rendersSomething (e));
        }
    }
}

TEST_CASE ("Scope UI: at the smallest window, with three knob columns, every tab label fits at 75 % or more (#93, #67)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    e.setSize (tk::size::windowMinW, tk::size::windowMinH);
    juce::Array<scope::FrameTab*> tabs;
    for (int i = 0; i < PostTabIds::TabCount; ++i) tabs.add (&f.tabForTest (i));
    const float s = scope::FrameTab::sharedLabelScale (tabs);
    CHECK (s >= 0.75f);
    for (auto* t : tabs)
    {
        CAPTURE (t->getName());
        CHECK (t->labelFitsAt (s));
        CHECK (t->getWidth() >= scope::FrameTab::kIconSize);   // the icon, whole
    }
}

TEST_CASE ("Scope UI: a dock too narrow for its labels shrinks every label by one scale (#93)")
{
    namespace tk = biltroy::theme;
    // Platform-independent: tabs far narrower than any window gives them, so
    // labels shrink on every platform, not only where fonts run wide.
    const char* names[] = { "Tone", "Dynamics", "Waveform", "Stereo", "Null",
                            "Harmonics", "EQ curve", "Compression", "Attack/Rel", "Distortion" };
    juce::OwnedArray<scope::FrameTab> owned;
    juce::Array<scope::FrameTab*> tabs;
    for (auto* n : names)
    {
        auto* t = owned.add (new scope::FrameTab (n, "M3 12h18"));
        t->setBounds (0, 0, 60, 30);
        tabs.add (t);
    }
    tabs[3]->setActive (true);
    const float s = scope::FrameTab::sharedLabelScale (tabs);
    CHECK (s < 1.0f);
    for (auto* t : tabs) t->setLabelScale (s);

    const float h = tabs[0]->labelFont().getHeight();
    CHECK (h < scope::theme::font (tk::font::tab).getHeight());
    for (auto* t : tabs)
    {
        CAPTURE (t->getName());
        CHECK (t->labelFont().getHeight() == doctest::Approx (h));
        CHECK (t->labelFitsAt (s));   // "Tone" fits easily, yet wears the shared size
    }
    // The longest label sets the scale: just a touch larger and it clips.
    CHECK_FALSE (tabs[7]->labelFitsAt (s * 1.05f));

    // A label's width is measured in the font it's drawn in, so the layout's
    // sums hold on every platform (on macOS the bold face's own size is not
    // the size labels are drawn at).
    for (auto* t : tabs)
    {
        t->setLabelScale (1.0f);
        t->setActive (true);
        CHECK (t->labelWidth() == textWidth (t->labelFont(), t->getName()));
        t->setActive (false);
    }
}

TEST_CASE ("Scope UI: painting leaves the title bar where the layout put it (#148)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    const auto bar = f.layoutForTest().titleBar;
    REQUIRE (bar.getHeight() == biltroy::theme::size::titleBar);
    for (int i = 0; i < 3; ++i)
        (void) f.createComponentSnapshot (f.getLocalBounds());
    CHECK (f.layoutForTest().titleBar == bar);
}

TEST_CASE ("Scope UI: the window size survives save and reopen (#93)")
{
    juce::MemoryBlock saved;
    {
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.setSize (960, 600);   // CI runners are 1024 x 768: a size every display restores exactly
        r.close();   // closing the window hands its size to the project
        r.p.getStateInformation (saved);
    }
    Rig r;
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.getWidth()  == 960);
    CHECK (e.getHeight() == 600);
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.frameForTest()->getBounds() == e.getLocalBounds());

    // A project or preset load while the window is open keeps the window's size.
    e.setSize (1000, 640);
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    e.frameForTest()->tickForTest();
    CHECK (e.getWidth()  == 1000);
    CHECK (e.getHeight() == 640);
}

TEST_CASE ("Scope UI: a Scope switched to Post at runtime opens at the project's window size (#93)")
{
    juce::MemoryBlock saved;
    {
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.setSize (960, 600);
        r.close();
        r.p.setRoleSetting (Setting::Auto);
        r.p.getStateInformation (saved);
    }
    Rig r;
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Unknown);
    e.roleBoxForTest().setSelectedId (3, juce::sendNotificationSync);   // Post
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.getWidth()  == 960);
    CHECK (e.getHeight() == 600);
}

TEST_CASE ("Scope UI: nothing is clickable over About: the role switch hides while it shows (#93)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.roleBoxForTest().isVisible());
    e.frameForTest()->showAboutForTest (true);
    pnst::pumpMessages (50);
    CHECK_FALSE (e.roleBoxForTest().isVisible());
    e.frameForTest()->showAboutForTest (false);
    CHECK (e.roleBoxForTest().isVisible());

    // Leaving Post with About open brings the switch back on the small panel.
    e.frameForTest()->showAboutForTest (true);
    pnst::pumpMessages (50);
    r.p.setRoleSetting (Setting::Pre);
    e.refreshForTest();
    CHECK (e.roleBoxForTest().isVisible());
}

TEST_CASE ("Scope UI: a test signal puts the amber frame round the window and the question line (#93)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreActive (true);   // a Pre is there to play it
    f.contentForTest().switchTab (PostTabIds::TabHarmonics);

    auto edge = [&e] { return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (1, e.getHeight() / 2).getARGB(); };
    CHECK (edge() != tk::colour::accent::warning);
    CHECK_FALSE (f.headlineText().warn);

    f.measureButtonForTest().triggerClick();
    pnst::pumpMessages (50);
    REQUIRE (f.contentForTest().isStimulusActive());
    CHECK (f.measureButtonForTest().getToggleState());
    CHECK (edge() == tk::colour::accent::warning);
    CHECK (f.headlineText().warn);
    CHECK (f.headlineText().question.contains ("Test signal playing"));
    CHECK (f.headlineText().question.contains ("your audio is replaced until you stop or leave this tab"));

    f.measureButtonForTest().triggerClick();
    pnst::pumpMessages (50);
    CHECK_FALSE (f.contentForTest().isStimulusActive());
    CHECK (edge() != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: the dock's tabs switch the tab, and the chosen one wears the top bar (#93)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    f.tabForTest (PostTabIds::TabStereo).triggerClick();
    pnst::pumpMessages (50);
    CHECK (f.contentForTest().activeTab() == PostTabIds::TabStereo);
    CHECK (f.headlineText().question.startsWith ("LISTEN"));
    for (int i = 0; i < PostTabIds::TabCount; ++i)
        CHECK (f.tabForTest (i).isActive() == (i == PostTabIds::TabStereo));

    const auto img = e.createComponentSnapshot (e.getLocalBounds());
    const auto tb  = f.tabForTest (PostTabIds::TabStereo).getBounds();
    CHECK (img.getPixelAt (tb.getX() + 3, tb.getY()).getARGB() == tk::colour::accent::brand);       // the bar
    CHECK (img.getPixelAt (tb.getX() + 3, tb.getBottom() - 2).getARGB() == tk::colour::selection::tab);   // the lift
    const auto other = f.tabForTest (PostTabIds::TabSpectrum).getBounds();
    CHECK (img.getPixelAt (other.getX() + 3, other.getY()).getARGB() == tk::colour::surface::bar);

    // A TEST tab says so, and shows its knobs and Measure.
    f.tabForTest (PostTabIds::TabHarmonics).triggerClick();
    pnst::pumpMessages (50);
    CHECK (f.headlineText().question.startsWith ("TEST"));
    CHECK (f.knobForTest (1).isVisible());   // TONE
    CHECK (f.knobForTest (2).isVisible());   // LEVEL, beside Measure
    CHECK (f.measureButtonForTest().isVisible());

    // A knob turn reaches the tabs' tone.
    f.knobForTest (1).setValue (2000.0, juce::sendNotificationSync);
    CHECK (f.contentForTest().toneFreq() == doctest::Approx (2000.0));
}

namespace
{
// What a knob pixel is: the nearest of the knob's three colours and the dock.
enum class KnobInk { Arc, Track, Body, Dock };
KnobInk knobInk (juce::Colour c)
{
    namespace tk = biltroy::theme;
    const std::pair<KnobInk, juce::uint32> inks[] = {
        { KnobInk::Arc,   tk::colour::control::knobArc },
        { KnobInk::Track, tk::colour::control::knobTrack },
        { KnobInk::Body,  tk::colour::control::knobBody },
        { KnobInk::Dock,  tk::colour::surface::bar } };
    auto dist = [c] (juce::Colour o)
    {
        const int dr = c.getRed() - o.getRed(), dg = c.getGreen() - o.getGreen(), db = c.getBlue() - o.getBlue();
        return dr * dr + dg * dg + db * db;
    };
    auto best = inks[0];
    for (auto& i : inks)
        if (dist (juce::Colour (i.second)) < dist (juce::Colour (best.second))) best = i;
    return best.first;
}
std::string inkName (KnobInk k)
{
    switch (k) { case KnobInk::Arc: return "arc"; case KnobInk::Track: return "track";
                 case KnobInk::Body: return "body"; case KnobInk::Dock: return "dock"; }
    return "?";
}
} // namespace

TEST_CASE ("Scope UI: a dock knob is a disc with a ring, and its arc and pointer follow the value")
{
    namespace tk = biltroy::theme;
    using L = scope::ControlsLookAndFeel;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    for (const int slot : { PostTabs::kMaxTestKnobs - 2, PostTabs::kMaxTestKnobs - 1 })
    {
        CHECK (f.knobForTest (slot).getRotaryParameters().startAngleRadians == doctest::Approx (L::kKnobStart));
        CHECK (f.knobForTest (slot).getRotaryParameters().endAngleRadians   == doctest::Approx (L::kKnobEnd));
    }

    // TONE has a skewed range, LEVEL a straight one.
    for (const int slot : { PostTabs::kMaxTestKnobs - 2, PostTabs::kMaxTestKnobs - 1 })
    for (const double at : { 0.0, 0.5, 1.0 })
    {
        CAPTURE (slot);
        CAPTURE (at);
        auto& knob = f.knobForTest (slot);
        REQUIRE (knob.isVisible());
        const auto box    = e.getLocalArea (&knob, knob.getLocalBounds()).toFloat();
        REQUIRE (box.getWidth() == doctest::Approx ((float) tk::size::knob));
        const auto c      = box.getCentre();
        const float ringR = L::knobRingRadius (box);           // the ring's centre line
        const float discR = L::knobDiscRadius (box);
        const float tipR  = ringR - tk::stroke::knob;          // the pointer's end, the centre of its round cap
        const float sweep = L::kKnobEnd - L::kKnobStart;
        knob.setValue (knob.proportionOfLengthToValue (at), juce::dontSendNotification);
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        auto inkAt = [&] (float radius, float angle)
        {
            const auto pt = c.getPointOnCircumference (radius, angle);
            return knobInk (img.getPixelAt ((int) std::floor (pt.x), (int) std::floor (pt.y)));
        };
        auto expectInk = [&] (const char* where, float radius, float angle, KnobInk want)
        {
            const auto got = inkAt (radius, angle);
            const auto msg = std::string (where) + ": " + inkName (got) + ", want " + inkName (want);
            INFO (msg);
            CHECK (got == want);
        };
        const float a = L::kKnobStart + (float) at * sweep;
        // The pointer runs along the value's angle; across the centre is the bare disc.
        expectInk ("pointer, half way out", discR * 0.6f, a, KnobInk::Arc);
        expectInk ("pointer, at its end", tipR, a, KnobInk::Arc);
        expectInk ("disc, opposite the pointer", discR * 0.6f, a + juce::MathConstants<float>::pi, KnobInk::Body);
        // The arc fills the ring up to the value; the track shows past it.
        if (at > 0.0)  expectInk ("ring below the value", ringR, L::kKnobStart + 0.5f * (a - L::kKnobStart), KnobInk::Arc);
        if (at < 1.0)  expectInk ("ring above the value", ringR, a + 0.5f * (L::kKnobEnd - a), KnobInk::Track);
        // The ring is open at the bottom.
        expectInk ("the gap", ringR, juce::MathConstants<float>::pi, KnobInk::Dock);
    }
}

// Writes the dock with two knobs at both window widths, to look at: set
// PNS_RENDER_DIR to a folder.
TEST_CASE ("Scope UI: render the dock's knobs at 960 and 1280 wide")
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("PNS_RENDER_DIR", {});
    if (dir.isEmpty()) return;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();   // TONE and LEVEL
    auto write = [&dir] (const juce::Image& img, const juce::String& name)
    {
        juce::File file = juce::File (dir).getChildFile (name);
        file.deleteFile();
        juce::FileOutputStream os (file);
        juce::PNGImageFormat().writeImageToStream (img, os);
    };
    for (auto size : { juce::Point<int> (960, 600), juce::Point<int> (1280, 800) })
    {
        e.setSize (size.x, size.y);
        const auto w = juce::String (size.x);
        write (e.createComponentSnapshot (e.getLocalBounds()), "dock-knobs-" + w + ".png");
        // The dock's right end, three times over, to see the knobs close up.
        const auto dock = e.getLocalArea (&f, f.layoutForTest().dock);
        write (e.createComponentSnapshot (dock.withLeft (dock.getRight() - 420), true, 3.0f), "dock-knobs-" + w + "-zoom.png");
    }
}

TEST_CASE ("Scope UI: each channel in the menu reaches Post's analysis and the test signals (#97)")
{
    using P = PlugNspectrPostProcessor;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& chip = f.channelChipForTest();
    CHECK (chip.text() == "Stereo");   // the default
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanLR);

    const auto& cs = scope::channelChoices();
    const char* labels[] = { "Stereo", "Left", "Right", "Side" };
    const int   modes[]  = { P::ChanLR, P::ChanL, P::ChanR, P::ChanSide };
    for (int i = 0; i < 4; ++i)
    {
        CAPTURE (i);
        CHECK (juce::String (cs[(size_t) i].label) == labels[i]);
        CHECK (cs[(size_t) i].mode == modes[i]);
        CHECK (juce::String (cs[(size_t) i].description).isNotEmpty());
    }

    // Each choice, picked from the menu, reaches Post and shows on the chip;
    // the menu then checks it, and only it.
    for (int i : { 3, 1, 2, 0 })
    {
        CAPTURE (i);
        chip.choose (i + 1);
        CHECK (r.p.postProcessor().getChannelMode() == modes[i]);
        CHECK (chip.text() == labels[i]);
        auto menu = chip.buildMenu();
        int n = 0;
        for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
        {
            auto& item = it.getItem();
            CHECK (item.itemID == n + 1);
            CHECK (item.text.startsWith (juce::String (labels[n]) + ": "));
            CHECK (item.isTicked == (n == i));
            CHECK (item.customComponent != nullptr);
            ++n;
        }
        CHECK (n == 4);
    }

    // A dismissed menu changes nothing.
    chip.choose (2);
    chip.choose (0);
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanL);
}

TEST_CASE ("Scope UI: the test signals follow the channel (#97)")
{
    using P = PlugNspectrPostProcessor;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    f.measureButtonForTest().onClick();
    f.channelChipForTest().choose (4);   // Side
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanSide);
    CHECK (r.p.postProcessor().lastCommandForTest().stimRouting == pns::StimSide);
    f.channelChipForTest().choose (2);   // Left
    CHECK (r.p.postProcessor().lastCommandForTest().stimRouting == pns::StimLeft);
}

TEST_CASE ("Scope UI: where one channel makes no sense the chip reads Both channels and takes no input (#97)")
{
    using P = PlugNspectrPostProcessor;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& chip = f.channelChipForTest();
    chip.choose (2);   // Left

    f.tabForTest (PostTabIds::TabStereo).onClick();
    CHECK_FALSE (chip.applies());
    CHECK_FALSE (chip.isEnabled());
    CHECK (chip.text() == "Both channels");
    chip.clicked();   // takes no input: no menu
    CHECK_FALSE (chip.isMenuOpen());
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanL);   // the choice is kept, not reset

    // Back on a tab where it applies, the choice is still there.
    f.tabForTest (PostTabIds::TabSpectrum).onClick();
    CHECK (chip.applies());
    CHECK (chip.isEnabled());
    CHECK (chip.text() == "Left");

    // EQ curve: one curve, it applies; two curves, it doesn't, within a tick.
    f.tabForTest (PostTabIds::TabLinear).onClick();
    auto& lin = f.contentForTest().linearView();
    lin.setCurvesForTest (LinearView::CurvesOne);
    f.tickForTest();
    CHECK (chip.applies());
    lin.setCurvesForTest (LinearView::CurvesLR);
    f.tickForTest();
    CHECK_FALSE (chip.applies());
    CHECK (chip.text() == "Both channels");
}

TEST_CASE ("Scope UI: the channel chip is a menu button for keyboard and screen reader (#97)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& chip = e.frameForTest()->channelChipForTest();
    CHECK (chip.getWantsKeyboardFocus());
    CHECK_FALSE (chip.getMouseClickGrabsKeyboardFocus());
    // JUCE hands out handlers only to a window on screen; make the chip's own.
    auto handler = chip.createAccessibilityHandler();
    auto* h = handler.get();
    REQUIRE (h != nullptr);
    CHECK (h->getActions().contains (juce::AccessibilityActionType::showMenu));
    CHECK (h->getRole() == juce::AccessibilityRole::button);
    CHECK (h->getCurrentState().isExpandable());
    CHECK (h->getCurrentState().isCollapsed());
    CHECK (h->getTitle() == "Channel: Stereo");
    chip.choose (4);
    CHECK (h->getTitle() == "Channel: Side");
}

TEST_CASE ("Scope UI: the channel survives save and reopen, and reads Post's saved channel (#97)")
{
    using P = PlugNspectrPostProcessor;
    juce::MemoryBlock saved;
    {
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.frameForTest()->channelChipForTest().choose (3);   // Right
        r.close();
        r.p.getStateInformation (saved);
    }
    {
        Rig r;
        r.p.setStateInformation (saved.getData(), (int) saved.getSize());
        auto& e = r.open();
        CHECK (r.p.postProcessor().getChannelMode() == P::ChanR);
        CHECK (e.frameForTest()->channelChipForTest().text() == "Right");
    }
    // Post's own state with each channel: the attribute Post saves inside
    // Scope's state (a 1.x project can't open in Scope, which is a
    // different plugin, so this pins Post's parser, nothing more).
    for (int mode : { (int) P::ChanL, (int) P::ChanSide })
    {
        CAPTURE (mode);
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        juce::XmlElement x ("PlugNspectrPostState");
        x.setAttribute ("version", 1);
        x.setAttribute ("channelMode", mode);
        juce::MemoryBlock b;
        juce::AudioProcessor::copyXmlToBinary (x, b);
        r.p.postProcessor().setStateInformation (b.getData(), (int) b.getSize());
        auto& e = r.open();
        CHECK (r.p.postProcessor().getChannelMode() == mode);
        CHECK (e.frameForTest()->channelChipForTest().text() == scope::channelChoiceFor (mode).label);
    }
}

TEST_CASE ("Scope UI: the theme draws with the embedded Inter and Bebas Neue (#93)")
{
    namespace tk = biltroy::theme;
    for (const auto* s : { &tk::font::body, &tk::font::headline, &tk::font::tab })
    {
        const auto f = scope::theme::font (*s);
        REQUIRE (f.getTypefacePtr() != nullptr);
        CHECK (f.getTypefacePtr()->getName() == "Inter");
    }
    for (const auto* s : { &tk::font::productName, &tk::font::hero })
    {
        const auto f = scope::theme::font (*s);
        REQUIRE (f.getTypefacePtr() != nullptr);
        CHECK (f.getTypefacePtr()->getName() == "Bebas Neue");
    }
}

namespace
{
// Every visible, showing button anywhere under `root` whose text is `text`.
int countShownButtons (juce::Component& root, const juce::String& text)
{
    int n = 0;
    for (auto* c : root.getChildren())
    {
        if (! c->isVisible()) continue;
        if (auto* b = dynamic_cast<juce::Button*> (c))
            if (b->getButtonText() == text) ++n;
        n += countShownButtons (*c, text);
    }
    return n;
}
} // namespace

TEST_CASE ("Scope UI: each dock tab selects its tab and shows its group's actions (#94)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    for (int i = 0; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        CHECK (f.contentForTest().activeTab() == i);
        CHECK_FALSE (f.tabForTest (i).iconForTest().isEmpty());
        // TEST, and Waveform's test wave (#67): the test-signal panel, naming
        // the tab's signal. The other LISTEN tabs: none of it.
        const bool isTest = i >= PostTabIds::kFirstMeasTab || i == PostTabIds::TabOscilloscope;
        CHECK (PostTabs::hasTestSignal (i) == isTest);
        CHECK (f.measureButtonForTest().isVisible() == isTest);
        CHECK (f.measureButtonForTest().signal() == f.contentForTest().testPanel (i).signal);
        CHECK (f.measureButtonForTest().signal().isNotEmpty() == isTest);
        if (! isTest)
            for (int k = 0; k < PostTabs::kMaxTestKnobs; ++k)
                CHECK_FALSE (f.knobForTest (k).isVisible());
    }
}

TEST_CASE ("Scope UI: on every TEST tab the knobs and Measure sit in one place, and no other Measure shows (#94)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    f.tabForTest (PostTabIds::kFirstMeasTab).onClick();
    const auto measureAt = f.measureButtonForTest().getBounds();
    const auto slot0At   = f.knobForTest (1).getBounds();
    const auto slot1At   = f.knobForTest (2).getBounds();
    CHECK (measureAt.getRight() == f.layoutForTest().dock.getRight() - biltroy::theme::size::margin);   // far right
    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        CHECK (f.measureButtonForTest().isVisible());
        CHECK (f.measureButtonForTest().getBounds() == measureAt);
        CHECK (f.knobForTest (1).getBounds() == slot0At);
        CHECK (f.knobForTest (2).getBounds() == slot1At);
        // The views' own Measure buttons are hidden: the dock's is the only one.
        CHECK (countShownButtons (f.contentForTest(), "Measure") == 0);
        CHECK (countShownButtons (f, "Measure") == 1);

        // Measure starts this tab's signal and says so; again stops it.
        f.measureButtonForTest().onClick();
        CHECK (f.contentForTest().measureActive());
        CHECK (f.contentForTest().isStimulusActive());
        CHECK (f.measureButtonForTest().getToggleState());
        CHECK (f.measureButtonForTest().label() == "Measuring");
        f.measureButtonForTest().onClick();
        CHECK_FALSE (f.contentForTest().measureActive());
        CHECK (f.measureButtonForTest().label() == "Measure");
    }
    CHECK_FALSE (f.contentForTest().isStimulusActive());
}

TEST_CASE ("Scope UI: no test signal plays on a LISTEN tab (#94)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    f.measureButtonForTest().onClick();
    REQUIRE (f.contentForTest().isStimulusActive());
    f.tabForTest (PostTabIds::TabSpectrum).onClick();   // in 1.x the tone plays on here
    CHECK_FALSE (f.contentForTest().isStimulusActive());
}

TEST_CASE ("Scope UI: leaving a TEST tab stops its signal, and coming back doesn't restart it (#94)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
        for (int away : { (int) PostTabIds::TabSpectrum, i == PostTabIds::TabCount - 1 ? i - 1 : i + 1 })
        {
            CAPTURE (i);
            CAPTURE (away);
            f.tabForTest (i).onClick();
            f.measureButtonForTest().onClick();
            REQUIRE (f.contentForTest().measureActive());
            f.tabForTest (away).onClick();
            CHECK_FALSE (f.contentForTest().isStimulusActive());
            f.tabForTest (i).onClick();
            CHECK_FALSE (f.contentForTest().measureActive());
            CHECK_FALSE (f.contentForTest().isStimulusActive());
            CHECK_FALSE (f.measureButtonForTest().getToggleState());
        }
}

TEST_CASE ("Scope UI: arrow keys move between dock tabs, Enter and Space select, focus shows (#94)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    pnst::TestWindow w (e);
    auto& first = f.tabForTest (0);
    first.grabKeyboardFocus();
    // A mouse click never leaves a tab or Measure holding the focus, so the
    // host keeps Space and the arrows, and no focus ring follows the mouse.
    for (int i = 0; i < PostTabIds::TabCount; ++i)
        CHECK_FALSE (f.tabForTest (i).getMouseClickGrabsKeyboardFocus());
    CHECK_FALSE (f.measureButtonForTest().getMouseClickGrabsKeyboardFocus());
    REQUIRE (first.hasKeyboardFocus (false));
    CHECK (first.getWantsKeyboardFocus());

    // Focus shows: the focused tab draws differently from the same tab unfocused.
    const auto focused = first.createComponentSnapshot (first.getLocalBounds());

    CHECK (first.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    CHECK (f.tabForTest (1).hasKeyboardFocus (false));
    CHECK (f.contentForTest().activeTab() == 0);   // moving focus doesn't select
    const auto unfocused = first.createComponentSnapshot (first.getLocalBounds());
    bool differs = false;
    for (int y = 0; y < focused.getHeight() && ! differs; ++y)
        for (int x = 0; x < focused.getWidth() && ! differs; ++x)
            differs = focused.getPixelAt (x, y) != unfocused.getPixelAt (x, y);
    CHECK (differs);

    CHECK (f.tabForTest (1).keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (f.contentForTest().activeTab() == 1);
    CHECK (f.tabForTest (1).keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    CHECK (f.tabForTest (2).keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (f.contentForTest().activeTab() == 2);
    CHECK (f.tabForTest (2).keyPressed (juce::KeyPress (juce::KeyPress::leftKey)));
    CHECK (f.tabForTest (1).hasKeyboardFocus (false));

    // The ends hold: no wrap past the first or last tab.
    auto& last = f.tabForTest (PostTabIds::TabCount - 1);
    last.grabKeyboardFocus();
    last.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
    CHECK (last.hasKeyboardFocus (false));
}

TEST_CASE ("Scope UI: the selected tab survives save and reopen (#94)")
{
    juce::MemoryBlock saved;
    {
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.frameForTest()->tabForTest (PostTabIds::TabEnvelope).onClick();
        r.close();
        r.p.getStateInformation (saved);
    }
    Rig r;
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    CHECK (f.contentForTest().activeTab() == PostTabIds::TabEnvelope);
    CHECK (f.tabForTest (PostTabIds::TabEnvelope).isActive());
    CHECK (f.measureButtonForTest().signal() == "Tone bursts");
}

TEST_CASE ("Scope UI: the dock shows the knobs each TEST tab describes, the last beside Measure (#94)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        auto panel = f.contentForTest().testPanel (i);
        CHECK (panel.signal.isNotEmpty());
        const int n = (int) panel.knobs.size();
        REQUIRE (n <= PostTabs::kMaxTestKnobs);
        for (int slot = 0; slot < PostTabs::kMaxTestKnobs; ++slot)
        {
            CAPTURE (slot);
            const int k = slot - (PostTabs::kMaxTestKnobs - n);
            auto& knob = f.knobForTest (slot);
            CHECK (knob.isVisible() == (k >= 0));
            if (k < 0) continue;
            auto& spec = panel.knobs[(size_t) k];
            CHECK (knob.getTitle() == spec.label);
            CHECK (knob.getValue() == doctest::Approx (spec.get()));
            CHECK (knob.getMinimum() == doctest::Approx (spec.range.start));
            CHECK (knob.getMaximum() == doctest::Approx (spec.range.end));
            // A turn of the dock's knob reaches the tab.
            const double to = spec.range.convertFrom0to1 (0.25);
            knob.setValue (to, juce::sendNotificationSync);
            CHECK (spec.get() == doctest::Approx (to).epsilon (0.01));
        }
    }
    CHECK (f.contentForTest().testPanel (PostTabIds::TabSpectrum).signal.isEmpty());
    CHECK (f.contentForTest().testPanel (PostTabIds::TabSpectrum).knobs.empty());
}

namespace
{
juce::uint32 edgeOf (juce::Component& e)
{
    return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (1, e.getHeight() / 2).getARGB();
}
} // namespace

TEST_CASE ("Scope UI: Null's Listen to difference shows the amber warning, and only while it's heard (#95)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& c = f.contentForTest();
    auto& post = r.p.postProcessor();

    f.tabForTest (PostTabIds::TabNull).onClick();
    c.setNullLagLockedForTest (true);
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK_FALSE (f.headlineText().warn);
    CHECK (edgeOf (e) != tk::colour::accent::warning);

    c.nullView().setListenForTest (true);
    f.tickForTest();
    REQUIRE (post.isNullListening());
    REQUIRE (post.isNullActive());
    CHECK (f.replacingAudio());
    CHECK (f.headlineText().warn);
    CHECK (f.headlineText().question.contains ("Listening to the difference"));
    CHECK (edgeOf (e) == tk::colour::accent::warning);

    // The host bypassing Scope: the difference isn't heard, so no warning.
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    b.clear();
    r.p.processBlockBypassed (b, midi);
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK (edgeOf (e) != tk::colour::accent::warning);
    r.p.processBlock (b, midi);
    f.tickForTest();
    CHECK (f.replacingAudio());

    // An offline bounce plays the track, not the difference.
    post.setNonRealtime (true);
    CHECK_FALSE (f.replacingAudio());
    post.setNonRealtime (false);

    // Gone within one frame of stopping.
    c.nullView().setListenForTest (false);
    f.tickForTest();
    CHECK_FALSE (post.isNullListening());
    CHECK_FALSE (f.replacingAudio());
    CHECK_FALSE (f.headlineText().warn);
    CHECK (edgeOf (e) != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: Null's Solo difference: its label and icon, amber while heard, off when the tab is left (#166)")
{
    namespace tk = biltroy::theme;
    using Icon = scope::SoloButton::Icon;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& c = f.contentForTest();
    auto& post = r.p.postProcessor();
    auto& solo = c.nullView().soloButtonForTest();
    auto fillOf = [&solo] { return solo.createComponentSnapshot (solo.getLocalBounds()).getPixelAt (solo.getWidth() / 2, 3).getARGB(); };

    f.tabForTest (PostTabIds::TabNull).onClick();
    c.setNullLagLockedForTest (true);
    f.tickForTest();
    CHECK ((solo.isVisible() && c.nullView().isVisible()));
    CHECK (solo.label() == "Solo difference");
    CHECK (solo.icon() == Icon::Headphones);
    CHECK (solo.getTooltip() == "Hear only what the plugin changes: Post minus Pre, matched in delay and level.");
    CHECK_FALSE (solo.isAmber());
    CHECK (fillOf() != tk::colour::accent::warning);
    CHECK (countShownButtons (e, "Listen to difference") == 0);

    c.nullView().setListenForTest (true);
    f.tickForTest();
    REQUIRE (post.isNullListening());
    CHECK (solo.label() == "Soloing difference");
    CHECK (solo.icon() == Icon::Stop);
    CHECK (solo.isAmber());
    CHECK (fillOf() == tk::colour::accent::warning);

    // Hovered while amber: the outline still shows it.
    {
        auto edgeWhen = [&solo] (bool over)
        {
            juce::Image img (juce::Image::ARGB, solo.getWidth(), solo.getHeight(), true);
            {
                juce::Graphics g (img);   // drawn once the context closes
                solo.paintButton (g, over, false);
            }
            return img.getPixelAt (solo.getWidth() / 2, 0).getARGB();   // the top edge: the ends are round
        };
        CHECK (edgeWhen (true) != edgeWhen (false));
    }

    // The host bypassing Scope: still on, but nothing is soloed, so neither
    // amber nor "Soloing".
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    b.clear();
    r.p.processBlockBypassed (b, midi);
    f.tickForTest();
    CHECK (solo.getToggleState());
    CHECK (solo.label() == "Solo difference");
    CHECK (solo.icon() == Icon::Headphones);
    CHECK_FALSE (solo.isAmber());
    CHECK (fillOf() != tk::colour::accent::warning);
    r.p.processBlock (b, midi);
    f.tickForTest();
    CHECK (solo.isAmber());
    CHECK (solo.label() == "Soloing difference");

    // An offline render plays the track, not the difference.
    post.setNonRealtime (true);
    f.tickForTest();
    CHECK (solo.label() == "Solo difference");
    CHECK_FALSE (solo.isAmber());
    post.setNonRealtime (false);
    f.tickForTest();
    CHECK (solo.isAmber());

    // Leaving the tab turns it off and puts the label back.
    f.tabForTest (PostTabIds::TabSpectrum).onClick();
    f.tickForTest();
    CHECK_FALSE (post.isNullListening());
    CHECK (solo.label() == "Solo difference");
    CHECK (solo.icon() == Icon::Headphones);
    CHECK_FALSE (solo.isAmber());
    f.tabForTest (PostTabIds::TabNull).onClick();
    f.tickForTest();
    CHECK (fillOf() != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: the tick finds the warning changed and repaints, whatever changed it (#95)")
{
    // A stop that goes round the views (the processor directly, Pre going
    // away) is caught by the frame's own tick: nothing else would repaint.
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& post = r.p.postProcessor();

    f.tabForTest (PostTabIds::TabNull).onClick();
    f.contentForTest().setNullLagLockedForTest (true);
    f.contentForTest().nullView().setListenForTest (true);
    f.tickForTest();
    REQUIRE (f.replacingAudio());
    const int before = f.frameChangesForTest();
    f.contentForTest().setNullLagLockedForTest (false);   // the lag is lost: no view callback reaches the frame
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK (f.frameChangesForTest() == before + 1);
    f.tickForTest();
    CHECK (f.frameChangesForTest() == before + 1);   // only on a change

    // A test signal whose Pre goes away stops being heard: the tick sees it.
    post.setTestPreActive (true);
    f.tabForTest (PostTabIds::TabLinear).onClick();
    f.measureButtonForTest().onClick();
    f.tickForTest();
    REQUIRE (f.replacingAudio());
    CHECK (f.measureButtonForTest().isAmber());
    const int mid = f.frameChangesForTest();
    post.setTestPreActive (false);
    post.setTestPreAbsent (true);   // not the machine's: a real Pre may be running
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK (f.frameChangesForTest() == mid + 1);
    // Measure still reads Measuring (it was asked for) but isn't amber.
    CHECK (f.measureButtonForTest().getToggleState());
    CHECK_FALSE (f.measureButtonForTest().isAmber());
}

TEST_CASE ("Scope UI: the amber warning follows what plays, whatever stops it (#95)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreActive (true);

    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        f.measureButtonForTest().onClick();
        f.tickForTest();
        CHECK (f.headlineText().warn);
        CHECK (f.measureButtonForTest().isAmber());
        CHECK (edgeOf (e) == tk::colour::accent::warning);
        // Stopped from outside the dock (the transport, a project load).
        f.contentForTest().disarmAllStimuli();
        f.tickForTest();
        CHECK_FALSE (f.headlineText().warn);
        CHECK_FALSE (f.measureButtonForTest().getToggleState());
        CHECK (edgeOf (e) != tk::colour::accent::warning);
    }
}

TEST_CASE ("Scope UI: a test signal with no Pre to play it isn't amber (#95)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreAbsent (true);   // no Pre, even if one runs on this machine
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    f.measureButtonForTest().onClick();
    f.tickForTest();
    REQUIRE (f.contentForTest().isStimulusActive());   // asked for
    CHECK_FALSE (f.replacingAudio());                  // not heard: no Pre
    CHECK_FALSE (f.headlineText().warn);
    CHECK_FALSE (f.measureButtonForTest().isAmber());
    CHECK (edgeOf (e) != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: the warning stays over About while the audio is replaced (#95)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreActive (true);
    f.tabForTest (PostTabIds::TabLinear).onClick();
    f.measureButtonForTest().onClick();
    f.tickForTest();
    f.showAboutForTest (true);
    pnst::pumpMessages (50);
    CHECK (edgeOf (e) == tk::colour::accent::warning);
    f.showAboutForTest (false);
}

TEST_CASE ("Scope UI: with nothing playing, no amber shows anywhere (#95)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    // Every tab, every pixel: nothing plays, so nothing Scope draws is amber.
    for (int i = 0; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        f.tickForTest();
        CHECK_FALSE (f.replacingAudio());
        CHECK_FALSE (f.headlineText().warn);
        const auto img = f.createComponentSnapshot (f.getLocalBounds());
        int amber = 0;
        for (int y = 0; y < img.getHeight(); ++y)
            for (int x = 0; x < img.getWidth(); ++x)
                if (img.getPixelAt (x, y).getARGB() == tk::colour::accent::warning) ++amber;
        CHECK (amber == 0);
    }
}

TEST_CASE ("Scope UI: a reopened window shows the warning exactly when audio is replaced (#95)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& post = r.p.postProcessor();
    post.setTestPreActive (true);
    {
        auto& e = r.open();
        auto& f = *e.frameForTest();
        f.tabForTest (PostTabIds::TabNull).onClick();
        f.contentForTest().setNullLagLockedForTest (true);
        f.contentForTest().nullView().setListenForTest (true);
        REQUIRE (post.isNullListening());
        f.tabForTest (PostTabIds::TabLinear).onClick();   // leaving Null stops listening, as the line says
        CHECK_FALSE (post.isNullListening());
        f.measureButtonForTest().onClick();
        f.tickForTest();
        REQUIRE (f.replacingAudio());

        // A host that hides the window without closing it: still warning when shown again.
        e.setVisible (false);
        e.setVisible (true);
        f.tickForTest();
        CHECK (f.replacingAudio());
        CHECK (edgeOf (e) == tk::colour::accent::warning);
    }
    // Closing the window stops every test signal and the difference (as 1.x
    // does: nothing may play with no window to stop it), so a reopened window
    // has nothing to warn about, and says so.
    r.close();
    CHECK_FALSE (post.isNullListening());
    auto& e = r.open();
    auto& f = *e.frameForTest();
    f.tickForTest();
    CHECK_FALSE (f.contentForTest().isStimulusActive());
    CHECK_FALSE (f.replacingAudio());
    CHECK_FALSE (f.headlineText().warn);
    CHECK (edgeOf (e) != tk::colour::accent::warning);
}

namespace
{
namespace brand = scope::brand;

// How far a pixel on the title bar's colour has moved toward `ink`, 0 to 1, by its red channel
// (cream and orange are both far redder than the bar).
float coverage (juce::Colour c, juce::uint32 ink)
{
    const float bar = juce::Colour (biltroy::theme::colour::surface::bar).getFloatRed();
    return juce::jlimit (0.0f, 1.0f, (c.getFloatRed() - bar) / (juce::Colour (ink).getFloatRed() - bar));
}

// Mark geometry, in the small cut's 20-unit frame (theme/brand/README.md).
constexpr float barPitch       = 2.8f;    // bar centre to bar centre
constexpr float upperCounterY  = 5.2f;    // rows through the B's two counters
constexpr float lowerCounterY  = 12.7f;
constexpr float smallFrameW    = 26.67f;  // the frame: 26.67 x 20, 4:3

// `m` drawn `height` px tall at 1x on the title bar's colour.
juce::Image drawnOnBar (const brand::Mark& m, int height)
{
    juce::Image img (juce::Image::ARGB, juce::roundToInt (std::ceil (m.widthFor ((float) height))), height, true);
    juce::Graphics g (img);
    g.fillAll (juce::Colour (biltroy::theme::colour::surface::bar));
    brand::drawMark (g, m, img.getBounds().toFloat(), juce::RectanglePlacement::xLeft);
    return img;
}

// The cleanest pixel of each gap between bars, along the waveform's middle row: the
// worst of those, as orange coverage. 0 is a gap of pure bar colour.
float worstGap (const brand::Mark& m, int height)
{
    const auto img = drawnOnBar (m, height);
    const float s = (float) height / m.viewBox.getHeight();
    const auto wave = m.wave.getBounds();
    const int y = juce::roundToInt ((wave.getCentreY() - m.viewBox.getY()) * s);
    float worst = 0.0f;
    for (int gap = 0; gap < 4; ++gap)
    {
        const float cx = (wave.getCentreX() + ((float) gap - 1.5f) * barPitch * m.viewBox.getHeight() / brand::smallMark().viewBox.getHeight() - m.viewBox.getX()) * s;
        float cleanest = 1.0f;
        for (int x = juce::roundToInt (cx) - 1; x <= juce::roundToInt (cx); ++x)
            cleanest = juce::jmin (cleanest, coverage (img.getPixelAt (x, y), biltroy::theme::colour::accent::brand));
        worst = juce::jmax (worst, cleanest);
    }
    return worst;
}

// How open a counter is along one row: the bar colour, in pixels, between the B's strokes on
// either side. Fractional, so an edge pixel counts for what it shows, not for a side of a cutoff.
float counterOpenness (const brand::Mark& m, int height, float rowInFrame)
{
    const auto img = drawnOnBar (m, height);
    const float s = (float) height / m.viewBox.getHeight();
    const int y = juce::roundToInt (rowInFrame * (float) height / brand::smallMark().viewBox.getHeight());
    const int right = juce::roundToInt ((m.letter.getBounds().getRight() - m.viewBox.getX()) * s);
    const auto cream = [&] (int x) { return coverage (img.getPixelAt (x, y), biltroy::theme::colour::text::primary); };
    int first = -1, last = -1;
    for (int x = 0; x <= right; ++x)
        if (cream (x) >= 0.5f) { first = first < 0 ? x : first; last = x; }
    float open = 0.0f;
    for (int x = first + 1; x < last; ++x)
        open += 1.0f - cream (x);
    return open;
}
} // namespace

TEST_CASE ("Scope UI: the monogram is drawn from its SVGs, in the theme's colours (#98, #100)")
{
    namespace tk = biltroy::theme;
    const auto& small = brand::smallMark();
    const auto& master = brand::masterMark();
    REQUIRE (small.isValid());
    REQUIRE (master.isValid());

    // Both cuts share one 4:3 frame with no margin: the small one 20 units tall.
    CHECK (small.viewBox == juce::Rectangle<float> (0.0f, 0.0f, smallFrameW, 20.0f));
    CHECK (master.viewBox == juce::Rectangle<float> (1.5f, 1.0f, 200.0f, 150.0f));
    CHECK (small.widthFor (20.0f) == doctest::Approx (master.widthFor (20.0f)).epsilon (0.001));
    for (const auto* m : { &small, &master })
    {
        CHECK (m->viewBox.contains (m->letter.getBounds()));
        CHECK (m->viewBox.contains (m->wave.getBounds()));
        CHECK (m->letter.getBounds().getRight() < m->wave.getBounds().getX());   // the B, then the waveform
    }

    // At any size it's paths, not a picture: twice as tall, twice as wide.
    CHECK (brand::mark().widthFor (40.0f) == doctest::Approx (2.0f * brand::mark().widthFor (20.0f)));

    // Large, the fills are exactly the theme's: letter cream, waveform orange.
    constexpr float scale = 8.0f;
    juce::Image img (juce::Image::ARGB, juce::roundToInt (smallFrameW * scale), juce::roundToInt (20.0f * scale), true);
    {
        juce::Graphics g (img);
        brand::drawMark (g, small, img.getBounds().toFloat(), juce::RectanglePlacement::stretchToFit);
    }
    const auto at = [&] (float x, float y) { return img.getPixelAt (juce::roundToInt (x * scale), juce::roundToInt (y * scale)); };
    const float tallestX = small.wave.getBounds().getCentreX();
    CHECK (at (3.8f, 9.9f).getARGB()      == tk::colour::text::primary);   // the B's stem
    CHECK (at (tallestX, 9.3f).getARGB()  == tk::colour::accent::brand);   // the tallest bar
    CHECK (at (tallestX, small.wave.getBounds().getY() - 0.8f).getAlpha() == 0);   // nothing above it
}

TEST_CASE ("Scope UI: the small cut is the master, scaled, but for its counters and bar width (#100)")
{
    const auto& small = brand::smallMark();
    const auto& master = brand::masterMark();
    REQUIRE (small.isValid());
    REQUIRE (master.isValid());
    const auto toSmall = juce::AffineTransform::translation (-master.viewBox.getX(), -master.viewBox.getY())
                            .scaled (small.viewBox.getHeight() / master.viewBox.getHeight());
    const auto approxEq = [] (juce::Rectangle<float> a, juce::Rectangle<float> b, float tol)
    {
        return std::abs (a.getX() - b.getX()) < tol && std::abs (a.getY() - b.getY()) < tol
            && std::abs (a.getRight() - b.getRight()) < tol && std::abs (a.getBottom() - b.getBottom()) < tol;
    };
    // The B's outline is the master's; the waveform spans the same heights, centred the same.
    CHECK (approxEq (small.letter.getBounds(), master.letter.getBounds().transformedBy (toSmall), 0.02f));
    const auto sw = small.wave.getBounds(), mw = master.wave.getBounds().transformedBy (toSmall);
    CHECK (sw.getY()       == doctest::Approx (mw.getY()).epsilon (0.002));
    CHECK (sw.getBottom()  == doctest::Approx (mw.getBottom()).epsilon (0.002));
    CHECK (sw.getCentreX() == doctest::Approx (mw.getCentreX()).epsilon (0.002));
    CHECK (sw.getWidth() < mw.getWidth());   // the bars are slimmer
}

TEST_CASE ("Scope UI: the small cut is drawn up to 32 physical px, the master above (#100)")
{
    CHECK (&brand::markFor (16.0f) == &brand::smallMark());
    CHECK (&brand::markFor (20.0f) == &brand::smallMark());   // the title bar at 1x
    CHECK (&brand::markFor (brand::smallMarkMaxPx) == &brand::smallMark());
    CHECK (&brand::markFor (40.0f) == &brand::masterMark());  // the title bar at 2x
    CHECK (&brand::markFor ((float) biltroy::theme::size::aboutMark) == &brand::masterMark());

    // drawMark asks the context for its scale: 20 px at 2x is the master's bar width.
    const auto drawnAt = [] (float scaleFactor)
    {
        juce::Image img (juce::Image::ARGB, 120, 60, true);
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (scaleFactor));
        brand::drawMark (g, { 0.0f, 0.0f, brand::mark().widthFor (20.0f), 20.0f }, juce::RectanglePlacement::xLeft);
        return img;
    };
    const auto img = drawnAt (2.0f);
    const auto& master = brand::masterMark();
    const float s = 40.0f / master.viewBox.getHeight();
    const auto wave = master.wave.getBounds();
    // The master's first bar is 11 units wide: 2.93 px here, the small cut's would be 2.6.
    const int y = juce::roundToInt ((wave.getCentreY() - master.viewBox.getY()) * s);
    const int x0 = juce::roundToInt ((wave.getX() - master.viewBox.getX()) * s) - 1;
    float ink = 0.0f;
    for (int x = x0; x < x0 + 5; ++x)
        ink += img.getPixelAt (x, y).getFloatAlpha();
    CHECK (ink == doctest::Approx (11.0f * s).epsilon (0.03));
}

TEST_CASE ("Scope UI: from 16 to 24 px the small cut keeps the bars apart and the counters open, more than the master (#100)")
{
    const auto& small = brand::smallMark();
    const auto& master = brand::masterMark();
    REQUIRE (small.isValid());
    REQUIRE (master.isValid());
    float smallGaps = 0.0f, masterGaps = 0.0f;
    float smallCounters = 0.0f, masterCounters = 0.0f;
    for (int h : { 16, 20, 24 })
    {
        CAPTURE (h);
        const float sg = worstGap (small, h), mg = worstGap (master, h);
        CAPTURE (sg);
        CAPTURE (mg);
        CHECK (sg <= mg);
        smallGaps += sg;
        masterGaps += mg;
        for (float row : { upperCounterY, lowerCounterY })
        {
            CAPTURE (row);
            const float sc = counterOpenness (small, h, row), mc = counterOpenness (master, h, row);
            CAPTURE (sc);
            CAPTURE (mc);
            CHECK (sc >= 1.5f);         // open: at least a pixel and a half of bar colour inside the bowl
            CHECK (sc >= mc - 0.01f);   // the counters are the master's, grown about their centres
            smallCounters += sc;
            masterCounters += mc;
        }
    }
    CHECK (smallGaps < masterGaps);
    CHECK (smallCounters > masterCounters);
    MESSAGE ("gaps small " << smallGaps << " master " << masterGaps << "; counters small " << smallCounters << " master " << masterCounters);
}

TEST_CASE ("Scope UI: the title bar shows the mark, 20 px tall, then Scope (#98)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    const auto logo = f.layoutForTest().logo;
    const auto img = f.createComponentSnapshot (f.getLocalBounds(), true, 1.0f);

    // Where the mark's waveform is brand orange and its letter cream, and
    // the mark's height is the token's.
    int top = img.getHeight(), bottom = -1, brandPx = 0, letterPx = 0;
    const int markW = juce::roundToInt (scope::brand::mark().widthFor ((float) tk::size::logoMark));
    for (int y = logo.getY(); y < logo.getBottom() - tk::size::hairline; ++y)
        for (int x = logo.getX(); x < logo.getX() + markW; ++x)
        {
            const auto px = img.getPixelAt (x, y).getARGB();
            const auto c = img.getPixelAt (x, y);
            // At 20 px the edges are blended with the bar, so count by hue.
            if (c.getRed() > c.getGreen() + 60 && c.getRed() > c.getBlue() + 60)              ++brandPx;
            if (c.getBrightness() > 0.7f && std::abs (c.getRed() - c.getBlue()) < 40)         ++letterPx;
            if (px != tk::colour::surface::bar) { top = juce::jmin (top, y); bottom = juce::jmax (bottom, y); }
        }
    CHECK (brandPx > 20);
    CHECK (letterPx > 20);
    CHECK (bottom - top + 1 >= tk::size::logoMark - 1);
    CHECK (bottom - top + 1 <= tk::size::logoMark + 1);

    // "Scope" starts after the mark and its gap: nothing but bar in the gap.
    for (int y = logo.getY() + 2; y < logo.getBottom() - 2; ++y)
        for (int x = logo.getX() + markW + 1; x < logo.getX() + markW + tk::size::logoGap - 1; ++x)
            CHECK (img.getPixelAt (x, y).getARGB() == tk::colour::surface::bar);
}

TEST_CASE ("Scope UI: About shows the build's version, format and OS, and its links (#98)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    CHECK_FALSE (about.isVisible());

    f.aboutButtonForTest().onClick();
    CHECK (about.isVisible());
#ifdef JucePlugin_VersionString
    CHECK (about.info().version == JucePlugin_VersionString);
#else
    CHECK (about.info().version == "dev");
#endif
    CHECK (about.info().format.isNotEmpty());
    CHECK (about.info().os.isNotEmpty());

    REQUIRE (about.linkCountForTest() == 3);
    CHECK (about.linkButtonForTest (0).getName() == "Manual");
    CHECK (about.linkButtonForTest (1).getName() == "biltroyaudio.com");
    CHECK (about.linkButtonForTest (2).getName() == "Support");
    // All three fit the card, side by side, each label inside its button.
    {
        const auto card = about.cardBounds();
        for (int i = 0; i < about.linkCountForTest(); ++i)
        {
            CAPTURE (i);
            const auto& b = about.linkButtonForTest (i);
            CHECK (card.reduced (scope::ScopeAbout::kLinkMargin, 0).contains (b.getBounds()));
            if (i > 0) CHECK (b.getX() >= about.linkButtonForTest (i - 1).getRight());
            CHECK (textWidth (scope::theme::font (biltroy::theme::font::control), b.getName())
                   <= b.getWidth() - 2 * scope::ScopeAbout::kLinkPad);
        }
    }
    for (int i = 0; i < 2; ++i)
        CHECK (scope::ScopeAbout::links()[(size_t) i].url.toString (false).startsWith ("https://"));
    CHECK (scope::ScopeAbout::links()[2].url.toString (false) == "mailto:support@biltroyaudio.com");
    CHECK (scope::ScopeAbout::links()[0].url.toString (false) == "https://www.biltroyaudio.com/scope/manual");
    CHECK (scope::ScopeAbout::links()[1].url.toString (false) == "https://www.biltroyaudio.com");

    // The copyright year is the build's, not a year typed into the source.
    const auto year = juce::String (__DATE__).getLastCharacters (4);
    CHECK (year.getIntValue() >= 2026);
    CHECK (scope::ScopeAbout::buildYear() == year);
    CHECK (scope::ScopeAbout::copyrightLine() == juce::String::fromUTF8 ("\xc2\xa9 ") + year + " Biltroy Audio");

    // The close button, Escape and a click outside the card each close it.
    about.closeButtonForTest().onClick();
    CHECK_FALSE (about.isVisible());

    f.aboutButtonForTest().onClick();
    CHECK (about.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK_FALSE (about.isVisible());

    f.aboutButtonForTest().onClick();
    const auto outside = about.cardBounds().getTopLeft() - juce::Point<int> (10, 10);
    about.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), outside.toFloat(),
                                       {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &about, &about, juce::Time::getCurrentTime(),
                                       outside.toFloat(), juce::Time::getCurrentTime(), 1, false));
    CHECK_FALSE (about.isVisible());

    // A click on the card leaves it open.
    f.aboutButtonForTest().onClick();
    const auto inside = about.cardBounds().getCentre();
    about.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), inside.toFloat(),
                                       {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &about, &about, juce::Time::getCurrentTime(),
                                       inside.toFloat(), juce::Time::getCurrentTime(), 1, false));
    CHECK (about.isVisible());
}

TEST_CASE ("Scope UI: while About shows, Tab moves only between its own controls (#98)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    f.aboutButtonForTest().onClick();
    REQUIRE (about.isVisible());

    CHECK (about.isKeyboardFocusContainer());
    auto traverser = about.closeButtonForTest().createKeyboardFocusTraverser();
    REQUIRE (traverser != nullptr);
    const auto all = traverser->getAllComponents (&about);
    CHECK (all.size() == 1 + (size_t) about.linkCountForTest() + 6);   // close, the links, the palette's two segments (#73), the defaults' two buttons (#59), the update check's two segments (#172)
    for (auto* c : all)
        CHECK (about.isParentOf (c));
    // Tab and Shift-Tab from inside About stay inside it: the walk from its
    // first control meets only its own, and stops at its last.
    auto* first = traverser->getDefaultComponent (&about);
    REQUIRE (first != nullptr);
    CHECK (traverser->getPreviousComponent (first) == nullptr);
    int seen = 1;
    for (auto* at = traverser->getNextComponent (first); at != nullptr; at = traverser->getNextComponent (at))
    {
        CHECK (about.isParentOf (at));
        REQUIRE (++seen <= 12);
    }
    CHECK (seen == 1 + about.linkCountForTest() + 6);
    CHECK (seen == 10);   // close, the two palette segments, Save as default, Reset to factory, Check for updates, Don't check, Manual, biltroyaudio.com, Support
}

TEST_CASE ("Scope UI: in a real window, About keeps the keyboard and hands it back on close (#98)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    pnst::TestWindow w (e);

    auto focused = [] { return juce::Component::getCurrentlyFocusedComponent(); };
    auto pressKey = [&e] (juce::KeyPress k) { REQUIRE (e.getPeer() != nullptr); return e.getPeer()->handleKeyPress (k); };

    f.aboutButtonForTest().grabKeyboardFocus();
    REQUIRE (f.aboutButtonForTest().hasKeyboardFocus (false));
    f.aboutButtonForTest().giveAwayKeyboardFocus();

    // Opened by mouse: the close button holds the keyboard, not the card.
    f.aboutButtonForTest().onClick();
    REQUIRE (about.isVisible());
    CHECK (about.closeButtonForTest().hasKeyboardFocus (false));
    CHECK_FALSE (about.getWantsKeyboardFocus());

    // Tab and Shift-Tab, through the window, never leave About.
    for (int i = 0; i < 9; ++i)
    {
        CAPTURE (i);
        pressKey (juce::KeyPress (juce::KeyPress::tabKey, i % 3 == 2 ? juce::ModifierKeys::shiftModifier : juce::ModifierKeys(), 0));
        REQUIRE (focused() != nullptr);
        CHECK (about.isParentOf (focused()));
    }

    // Escape, through the window, from whichever control holds the keyboard.
    CHECK (pressKey (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK_FALSE (about.isVisible());
    // Opened by mouse, so nothing in Scope keeps the keyboard afterwards.
    CHECK ((focused() == nullptr || ! (focused() == &f || f.isParentOf (focused()))));

    // Opened from the keyboard: closing hands it back to the About button.
    f.aboutButtonForTest().grabKeyboardFocus();
    REQUIRE (f.aboutButtonForTest().hasKeyboardFocus (false));
    f.aboutButtonForTest().onClick();
    CHECK (about.closeButtonForTest().hasKeyboardFocus (false));
    about.closeButtonForTest().onClick();
    CHECK_FALSE (about.isVisible());
    CHECK (f.aboutButtonForTest().hasKeyboardFocus (false));
}

TEST_CASE ("Scope UI: a screen reader hears About as a dialog, and only About (#98)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    f.aboutButtonForTest().onClick();
    REQUIRE (about.isVisible());

    auto h = about.createAccessibilityHandler();
    REQUIRE (h != nullptr);
    CHECK (h->getRole() == juce::AccessibilityRole::dialogWindow);
    CHECK (h->getTitle() == "About Biltroy Scope");
    const auto d = h->getDescription();
    CHECK (d.contains (about.info().version));
    CHECK (d.contains (about.info().format));
    CHECK (d.contains (scope::ScopeAbout::copyrightLine()));
    CHECK (d.contains ("support@biltroyaudio.com"));

    // Everything under the scrim is out of the screen reader's way, and back after.
    for (auto* c : f.getChildren())
        if (c != &about) { CAPTURE (c->getName()); CHECK_FALSE (c->isAccessible()); }
    about.close();
    for (auto* c : f.getChildren())
        if (c != &about) { CAPTURE (c->getName()); CHECK (c->isAccessible()); }
}

TEST_CASE ("Scope UI: Support with no mail client puts the address on the clipboard and says so (#98)")
{
    CHECK (juce::String (scope::ScopeAbout::kSupportUrl) == juce::String ("mailto:") + scope::ScopeAbout::kSupportAddress);
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& about = e.frameForTest()->aboutForTest();
    e.frameForTest()->aboutButtonForTest().onClick();
    juce::URL opened;
    about.launch = [&opened] (const juce::URL& u) { opened = u; return false; };   // no mail client
    juce::String copied;
    about.copyText = [&copied] (const juce::String& t) { copied = t; };   // not the machine's clipboard (#150)
    about.linkButtonForTest (2).onClick();
    CHECK (opened.toString (false) == scope::ScopeAbout::kSupportUrl);
    CHECK (copied == scope::ScopeAbout::kSupportAddress);
    CHECK (about.noteForTest().contains (scope::ScopeAbout::kSupportAddress));

    // A link that opens says nothing.
    about.launch = [] (const juce::URL&) { return true; };
    about.close();
    e.frameForTest()->aboutButtonForTest().onClick();
    about.linkButtonForTest (1).onClick();
    CHECK (about.noteForTest().isEmpty());
}

//==============================================================================
// The tabs' own controls (#125)

namespace
{
struct LafButtons
{
    scope::ControlsLookAndFeel laf;
    juce::Component row;   // a radio group needs its buttons in one parent
    juce::TextButton left { "Left" }, mid { "Mid" }, right { "Right" }, plain { "Plain" }, dashed { "Dashed" };
    LafButtons()
    {
        for (auto* b : { &left, &mid, &right }) row.addAndMakeVisible (b);
        for (auto* b : { &left, &mid, &right })
        {
            b->setClickingTogglesState (true);
            b->setRadioGroupId (7);
            b->setSize (80, biltroy::theme::size::segmentHeight);
        }
        left.setConnectedEdges  (juce::Button::ConnectedOnRight);
        mid.setConnectedEdges   (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
        right.setConnectedEdges (juce::Button::ConnectedOnLeft);
        plain.setSize  (80, biltroy::theme::size::controlHeight);
        dashed.setSize (80, biltroy::theme::size::controlHeight);
        dashed.getProperties().set (scope::ControlsLookAndFeel::kDashed, true);
        for (auto* b : { &left, &mid, &right, &plain, &dashed }) b->setLookAndFeel (&laf);
    }
    ~LafButtons()
    {
        for (auto* b : { &left, &mid, &right, &plain, &dashed }) b->setLookAndFeel (nullptr);
        row.removeAllChildren();
    }
};

juce::Image snap (juce::Component& c) { return c.createComponentSnapshot (c.getLocalBounds()); }
juce::uint32 centreOf (juce::Component& c) { return snap (c).getPixelAt (c.getWidth() / 2, 3).getARGB(); }
} // namespace

TEST_CASE ("Scope controls: a view's buttons say what they are with JUCE flags (#125)")
{
    using L = scope::ControlsLookAndFeel;
    LafButtons k;
    CHECK (L::kindOf (k.left)   == L::Kind::Segment);
    CHECK (L::kindOf (k.plain)  == L::Kind::Plain);
    CHECK (L::kindOf (k.dashed) == L::Kind::Dashed);
}

TEST_CASE ("Scope controls: joined segments share one hairline, lit from either side")
{
    namespace tk = biltroy::theme;
    LafButtons k;
    const int w = 80, h = tk::size::segmentHeight, y = h / 2;
    k.left .setBounds (0,     0, w, h);
    k.mid  .setBounds (w,     0, w, h);
    k.right.setBounds (2 * w, 0, w, h);
    k.row.setSize (3 * w, h);
    auto at = [&] (int x) { return k.row.createComponentSnapshot (k.row.getLocalBounds()).getPixelAt (x, y).getARGB(); };

    // One line per seam: the left segment leaves its right side to its neighbour.
    CHECK (at (w - 1)     == tk::colour::surface::control);
    CHECK (at (w)         == tk::colour::surface::hairline);
    CHECK (at (2 * w - 1) == tk::colour::surface::control);
    CHECK (at (2 * w)     == tk::colour::surface::hairline);
    // The outer sides keep theirs.
    CHECK (at (0)         == tk::colour::surface::hairline);
    CHECK (at (3 * w - 1) == tk::colour::surface::hairline);
    // The top and bottom edges run unbroken across the seams (to within the
    // antialiasing's rounding, 2 per channel).
    auto row = [&] (int yy) { const auto img = k.row.createComponentSnapshot (k.row.getLocalBounds());
                              const juce::Colour line (tk::colour::surface::hairline);
                              for (int x = 8; x < 3 * w - 8; ++x)
                              {
                                  const auto c = img.getPixelAt (x, yy);
                                  if (c.getAlpha() != 255 || std::abs (c.getRed() - line.getRed()) > 2
                                      || std::abs (c.getGreen() - line.getGreen()) > 2
                                      || std::abs (c.getBlue() - line.getBlue()) > 2) return x;
                              }
                              return -1; };
    CHECK (row (0)     == -1);
    CHECK (row (h - 1) == -1);

    // Hover on the middle segment lights both of its seams, the one it draws
    // and the one its right neighbour draws.
    k.mid.setState (juce::Button::buttonOver);
    CHECK (at (w)     == tk::colour::text::secondary);
    CHECK (at (2 * w) == tk::colour::text::secondary);
    CHECK (at (0)     == tk::colour::surface::hairline);   // the others stay quiet
    // Hover on the left one lights the seam it shares with the middle one.
    k.mid.setState (juce::Button::buttonNormal);
    k.left.setState (juce::Button::buttonOver);
    CHECK (at (w)     == tk::colour::text::secondary);
    CHECK (at (0)     == tk::colour::text::secondary);
    CHECK (at (2 * w) == tk::colour::surface::hairline);

    // Flagged as joined but laid out apart: each keeps its own side.
    k.left.setState (juce::Button::buttonNormal);
    k.mid.setBounds (w + 6, 0, w, h);
    CHECK (at (w - 1) == tk::colour::surface::hairline);
    CHECK (at (w + 6) == tk::colour::surface::hairline);
}

TEST_CASE ("Scope controls: the chosen segment fills with selection.segment, the others with the control colour (#125)")
{
    namespace tk = biltroy::theme;
    LafButtons k;
    k.mid.setToggleState (true, juce::dontSendNotification);
    CHECK (centreOf (k.mid)   == tk::colour::selection::segment);
    CHECK (centreOf (k.left)  == tk::colour::surface::control);
    CHECK (centreOf (k.right) == tk::colour::surface::control);
    // Radio: choosing another moves the fill.
    k.right.setToggleState (true, juce::sendNotificationSync);
    CHECK_FALSE (k.mid.getToggleState());
    CHECK (centreOf (k.right) == tk::colour::selection::segment);
    CHECK (centreOf (k.mid)   == tk::colour::surface::control);

    // Text: primary on the chosen one, secondary on the rest; both pass contrast.
    using L = scope::ControlsLookAndFeel;
    const auto on  = L::coloursFor (L::Kind::Segment, true,  false, false, false, true);
    const auto off = L::coloursFor (L::Kind::Segment, false, false, false, false, true);
    CHECK (on.text.getARGB()  == tk::colour::text::primary);
    CHECK (off.text.getARGB() == tk::colour::text::secondary);
}

TEST_CASE ("Scope controls: joined segments round only their outer corners (#125)")
{
    LafButtons k;
    auto alphaAt = [] (juce::Component& c, int x, int y) { return snap (c).getPixelAt (x, y).getAlpha(); };
    const int w = k.left.getWidth() - 1, h = k.left.getHeight() - 1;
    // The left segment: round on the left, square where it joins the middle.
    CHECK (alphaAt (k.left, 0, 0) < 128);
    CHECK (alphaAt (k.left, 0, h) < 128);
    CHECK (alphaAt (k.left, w, 0) > 200);
    CHECK (alphaAt (k.left, w, h) > 200);
    // The middle one: square on both sides.
    CHECK (alphaAt (k.mid, 0, 0) > 200);
    CHECK (alphaAt (k.mid, w, 0) > 200);
    // The right one: the mirror of the left.
    CHECK (alphaAt (k.right, 0, 0) > 200);
    CHECK (alphaAt (k.right, w, 0) < 128);
    // A plain button rounds all four.
    CHECK (alphaAt (k.plain, 0, 0) < 128);
    CHECK (alphaAt (k.plain, k.plain.getWidth() - 1, k.plain.getHeight() - 1) < 128);
}

TEST_CASE ("Scope controls: a dashed button has no fill and a broken outline (#125)")
{
    LafButtons k;
    const auto d = snap (k.dashed), p = snap (k.plain);
    CHECK (d.getPixelAt (d.getWidth() / 2, d.getHeight() / 2).getAlpha() == 0);   // no fill
    CHECK (p.getPixelAt (p.getWidth() / 2, p.getHeight() / 2).getAlpha() == 255);
    // Along the top edge, away from the corners: gaps in the dashed one, none in the plain one.
    auto gaps = [] (const juce::Image& img)
    {
        int n = 0;
        for (int x = 12; x < img.getWidth() - 12; ++x)
            if (img.getPixelAt (x, 0).getAlpha() < 40) ++n;
        return n;
    };
    CHECK (gaps (d) >= 6);
    CHECK (gaps (p) == 0);
}

TEST_CASE ("Scope controls: hover and focus brighten the outline; disabled fades (#125)")
{
    namespace tk = biltroy::theme;
    using L = scope::ControlsLookAndFeel;
    for (auto kind : { L::Kind::Plain, L::Kind::Segment, L::Kind::Dashed })
    {
        CAPTURE ((int) kind);
        const auto rest  = L::coloursFor (kind, false, false, false, false, true);
        const auto over  = L::coloursFor (kind, false, true,  false, false, true);
        const auto focus = L::coloursFor (kind, false, false, false, true,  true);
        const auto off   = L::coloursFor (kind, false, false, false, false, false);
        CHECK (over.edge.getARGB()  == tk::colour::text::secondary);
        CHECK (focus.edge.getARGB() == tk::colour::text::cursor);
        CHECK (rest.edge != over.edge);
        CHECK (off.text.getFloatAlpha() == doctest::Approx (L::kDisabledAlpha).epsilon (0.01));
        CHECK (off.edge.getFloatAlpha() == doctest::Approx (L::kDisabledAlpha).epsilon (0.01));
    }
    // A disabled segment draws faded, in pixels too.
    LafButtons k;
    k.left.setEnabled (false);
    CHECK (snap (k.left).getPixelAt (k.left.getWidth() / 2, 3).getAlpha() < 128);
}

TEST_CASE ("Scope controls: Scope's tabs draw with the Scope look, not 1.x's (#125)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& c = e.frameForTest()->contentForTest();
    CHECK (dynamic_cast<scope::ControlsLookAndFeel*> (&c.getLookAndFeel()) != nullptr);
    // Every view inside inherits it.
    for (auto* child : c.getChildren())
        CHECK (dynamic_cast<scope::ControlsLookAndFeel*> (&child->getLookAndFeel()) != nullptr);
}

namespace
{
// WCAG contrast between two opaque colours.
double contrast (juce::Colour a, juce::Colour b)
{
    auto lum = [] (juce::Colour c)
    {
        auto ch = [] (float v) { return v <= 0.03928f ? v / 12.92 : std::pow ((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * ch (c.getFloatRed()) + 0.7152 * ch (c.getFloatGreen()) + 0.0722 * ch (c.getFloatBlue());
    };
    const double x = lum (a), y = lum (b);
    return (juce::jmax (x, y) + 0.05) / (juce::jmin (x, y) + 0.05);
}

juce::TextButton* firstShownTextButton (juce::Component& c)
{
    for (auto* child : c.getChildren())
    {
        if (! child->isShowing()) continue;
        if (auto* b = dynamic_cast<juce::TextButton*> (child))
            if (b->getWidth() > 20 && b->isEnabled()) return b;
        if (auto* b = firstShownTextButton (*child)) return b;
    }
    return nullptr;
}
}

TEST_CASE ("Scope controls: a toggled plain button (an option, Listen) reads as on, not as hover (#125)")
{
    namespace tk = biltroy::theme;
    using L = scope::ControlsLookAndFeel;
    const auto off   = L::coloursFor (L::Kind::Plain, false, false, false, false, true);
    const auto on    = L::coloursFor (L::Kind::Plain, true,  false, false, false, true);
    const auto hover = L::coloursFor (L::Kind::Plain, false, true,  false, false, true);
    const auto onFoc = L::coloursFor (L::Kind::Plain, true,  false, false, true,  true);
    CHECK (on.edge.getARGB() == tk::colour::text::primary);
    CHECK (contrast (on.edge, off.edge) >= 3.0);     // the outline tells on from off, not only the fill
    CHECK (on.edge != hover.edge);
    CHECK (onFoc.edge.getARGB() == tk::colour::text::cursor);
    CHECK (contrast (on.text, on.fill) >= 4.5);
    CHECK (contrast (off.text, off.fill) >= 4.5);

    // 1.x's "armed" isn't amber in Scope: the frame says when audio is replaced (#95).
    LafButtons k;
    k.plain.setClickingTogglesState (true);
    k.plain.getProperties().set ("armed", true);
    k.plain.setToggleState (true, juce::dontSendNotification);
    const auto px = snap (k.plain).getPixelAt (4, k.plain.getHeight() / 2);   // inside the outline, clear of the text
    CHECK (px.getARGB() != tk::colour::accent::warning);
    CHECK (px.getARGB() == tk::colour::selection::segment);
}

TEST_CASE ("Scope controls: a view's options pill fits its text in the Scope font (#125)")
{
    scope::ControlsLookAndFeel laf;
    juce::Component parent;
    parent.setSize (900, 400);
    ViewOptions v;
    v.addRow ("Smoothing", "", { "Off", "Light", "Medium", "Heavy" }, 2, [] (int) {});
    v.addRow ("Average", "", { "Off", "On" }, 1, [] (int) {});
    parent.addAndMakeVisible (v);
    v.place (880, 10);
    parent.setLookAndFeel (&laf);   // as the frame sets it, after the view is built
    auto& pill = const_cast<juce::TextButton&> (v.pillForTest());
    juce::GlyphArrangement ga;
    ga.addLineOfText (laf.getTextButtonFont (pill, pill.getHeight()), pill.getButtonText(), 0.0f, 0.0f);
    const float textW = ga.getBoundingBox (0, -1, true).getWidth();
    CAPTURE (pill.getButtonText());
    CHECK (pill.getWidth() - 16 >= (int) std::ceil (textW));   // drawButtonText's 8 px each side
    parent.setLookAndFeel (nullptr);
    parent.removeAllChildren();
}

TEST_CASE ("Scope controls: a click leaves no focus ring; a key brings it back (#125)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    pnst::TestWindow w (e);

    // The Listen tab's view has its options pill: a plain button in the look.
    f.tabForTest (PostTabIds::TabSpectrum).onClick();
    auto* b = firstShownTextButton (f.contentForTest());
    REQUIRE (b != nullptr);
    CAPTURE (b->getButtonText());
    b->grabKeyboardFocus();
    REQUIRE (b->hasKeyboardFocus (false));
    b->giveAwayKeyboardFocus();

    auto* peer = &w.peer();
    const auto at = w.getLocalPoint (b, b->getLocalBounds().getCentre()).toFloat();
    auto mouse = [&] (juce::ModifierKeys m)
    {
        // A pen, a source of its own: the main mouse source follows the real
        // pointer on this desktop, which would take the click elsewhere. Not a
        // touch: JUCE makes touch sources only where the system has touch
        // (never on macOS), and drops a touch event elsewhere.
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::pen, at, m,
                                juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                juce::Time::currentTimeMillis(), {}, 0);
    };
    auto edge = [b] { return snap (*b).getPixelAt (b->getWidth() / 2, 0).getARGB(); };

    mouse (juce::ModifierKeys());   // over it first, as a real pointer arrives
    {
        // Released however this block ends: a pen left down would drag through
        // the rest of the run.
        const auto release = juce::ErasedScopeGuard ([&] { mouse (juce::ModifierKeys()); });
        mouse (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier));
        REQUIRE (b->hasKeyboardFocus (false));   // the click took focus, as JUCE does
    }
    CHECK_FALSE (b->getToggleState());   // its outline is the focus question alone
    CHECK_FALSE (f.controlsLookForTest().focusVisible());
    CHECK (edge() != tk::colour::text::cursor);

    // A key, as on its way to moving focus: the ring is back.
    b->grabKeyboardFocus();
    peer->handleKeyPress (juce::KeyPress (juce::KeyPress::rightKey));
    CHECK (f.controlsLookForTest().focusVisible());
    REQUIRE (b->hasKeyboardFocus (false));
    CHECK (edge() == tk::colour::text::cursor);
}

TEST_CASE ("Scope UI: a knob turned past what its tab keeps shows the kept value (#125)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).triggerClick();
    pnst::pumpMessages (50);
    auto& panel = f.testPanelForTest();
    REQUIRE (! panel.knobs.empty());
    // The knob beside Measure: a tab that holds it at most 1000.
    double kept = 500.0;
    auto& spec = panel.knobs.back();
    spec.range = juce::NormalisableRange<double> (20.0, 20000.0);
    spec.get = [&kept] { return kept; };
    spec.set = [&kept] (double v) { kept = juce::jmin (v, 1000.0); };
    auto& knob = f.knobForTest (PostTabs::kMaxTestKnobs - 1);
    knob.setNormalisableRange (spec.range);
    knob.setValue (5000.0, juce::sendNotificationSync);
    CHECK (kept == doctest::Approx (1000.0));
    CHECK (knob.getValue() == doctest::Approx (kept));
}

TEST_CASE ("Scope UI: the channel menu opens, starts on the current channel, and goes with the chip (#97)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& chip = e.frameForTest()->channelChipForTest();
    e.setVisible (true);
    e.addToDesktop (0);

    chip.choose (3);   // Right
    juce::PopupMenu::dismissAllActiveMenus();
    pnst::pumpMessages (50);
    // Visible desktop windows other than the editor: the menu, when it's up.
    auto visibleMenus = [&e]
    {
        int n = 0;
        auto& d = juce::Desktop::getInstance();
        for (int i = 0; i < d.getNumComponents(); ++i)
            if (auto* c = d.getComponent (i); c != nullptr && c != &e && c->isVisible())
                ++n;
        return n;
    };
    const int baseline = visibleMenus();
    CHECK (chip.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));   // the keyboard opens it
    CHECK (chip.isMenuOpen());
    // Pressing again while it's open opens no second menu.
    chip.clicked();
    CHECK (chip.isMenuOpen());
    auto h = chip.createAccessibilityHandler();
    CHECK (h->getCurrentState().isExpanded());
    h.reset();   // it refers to the chip, which goes before the end

    // Each item says what it does, for a screen reader.
    auto m = chip.buildMenu();
    for (juce::PopupMenu::MenuItemIterator it (m); it.next();)
        CHECK (it.getItem().text.contains (": "));

    // The menu is up (a window of its own); taking the window away closes
    // it, taking the chip's look off it first, so nothing draws with a look
    // that's gone.
    REQUIRE (visibleMenus() > baseline);
    e.removeFromDesktop();
    r.close();
    // At once, not on the menu's own timer: by then it has drawn with a
    // look that's gone.
    CHECK (visibleMenus() == baseline);
    pnst::pumpMessages (100);
    CHECK_FALSE (juce::PopupMenu::dismissAllActiveMenus());
}

TEST_CASE ("Scope UI: a menu left open while the tab stops using one channel chooses nothing (#97)")
{
    using P = PlugNspectrPostProcessor;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& chip = f.channelChipForTest();
    REQUIRE (chip.applies());
    const int before = r.p.postProcessor().getChannelMode();
    f.tabForTest (PostTabIds::TabStereo).onClick();
    f.tickForTest();
    REQUIRE_FALSE (chip.applies());
    chip.choose (2);   // the menu's answer arrives late
    CHECK (r.p.postProcessor().getChannelMode() == before);
    CHECK (chip.text() == "Both channels");
    (void) P::ChanL;
}

TEST_CASE ("Scope UI: choosing a channel tells the host the project changed (#97)")
{
    struct Watch : juce::AudioProcessorListener
    {
        int changes = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            if (d.nonParameterStateChanged) ++changes;
        }
    } watch;
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    r.p.addListener (&watch);
    e.frameForTest()->channelChipForTest().choose (2);
    CHECK (watch.changes == 1);
    r.p.removeListener (&watch);
}

TEST_CASE ("Scope UI: the Pre panel says whether it's linked, what it sends, and the input level (#99)")
{
    namespace tk = biltroy::theme;
    Rig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);
    auto edge = [&e] { return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (1, e.getHeight() / 2).getARGB(); };

    // Not linked.
    e.setPreStatusForTest (false, false, 0.0f);
    auto t = e.panelText();
    CHECK (t.bar == "BEFORE THE PLUGIN");
    CHECK_FALSE (t.linked);
    CHECK (t.title == "No Scope after your plugin yet");
    CHECK (t.sendingText == "Your audio");
    CHECK (t.levelValue == juce::String::fromUTF8 ("\xe2\x80\x94"));   // silence: a dash
    CHECK (edge() != tk::colour::accent::warning);

    // Linked, your audio at -18 dBFS RMS.
    e.setPreStatusForTest (true, false, juce::Decibels::decibelsToGain (-18.4f));
    t = e.panelText();
    CHECK (t.linked);
    CHECK (t.title == "Linked to the Scope after your plugin");
    CHECK (t.levelValue == juce::String::fromUTF8 ("\xe2\x88\x92" "18.4"));
    CHECK_FALSE (t.sending);
    CHECK (edge() != tk::colour::accent::warning);

    // The level falls slowly, so a reading can be read; it rises at once.
    e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().levelValue == juce::String::fromUTF8 ("\xe2\x88\x92" "19.9"));
    e.setPreStatusForTest (true, false, juce::Decibels::decibelsToGain (-6.0f));
    CHECK (e.panelText().levelValue == juce::String::fromUTF8 ("\xe2\x88\x92" "6.0"));

    // Sending a test signal: says so, and the amber frame shows, as in the main view.
    e.setPreStatusForTest (true, true, 0.1f);
    t = e.panelText();
    CHECK (t.sending);
    CHECK (t.sendingText == "Test signal");
    CHECK (edge() == tk::colour::accent::warning);

    e.setPreStatusForTest (true, false, 0.1f);
    CHECK (edge() != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: Pre reports a test signal and the level of the audio coming in (#99)")
{
    PlugNspectrPreProcessor pre;
    pre.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    auto fill = [&b] (float amp)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (ch, i, amp * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f));
    };

    // The level is read over 50 ms windows: play a few blocks.
    auto play = [&] (float amp) { for (int i = 0; i < 6; ++i) { fill (amp); pre.processBlock (b, midi); } };

    pns::PNS_CmdBlock c {};
    pre.setTestCommand (c);
    play (0.5f);
    CHECK_FALSE (pre.isSendingTestSignal());
    CHECK (pre.takeInputLevel() == doctest::Approx (0.5f / std::sqrt (2.0f)).epsilon (0.02));
    CHECK (pre.takeInputLevel() == 0.0f);   // taken: reset

    // The level read is the audio coming in, before a test signal replaces it.
    c.measureActive = 1;
    pre.setTestCommand (c);
    play (0.1f);
    pre.takeInputLevel();   // a window that straddled the change
    play (0.1f);
    CHECK (pre.isSendingTestSignal());
    CHECK (pre.takeInputLevel() == doctest::Approx (0.1f / std::sqrt (2.0f)).epsilon (0.02));

    c.measureActive = 0;
    c.testToneActive = 1;
    pre.setTestCommand (c);
    pre.processBlock (b, midi);
    CHECK (pre.isSendingTestSignal());

    c.testToneActive = 0;
    pre.setTestCommand (c);
    pre.processBlock (b, midi);
    CHECK_FALSE (pre.isSendingTestSignal());

    // The sweep, ramp and step play with measureActive at 0: each counts, and
    // each replaces the audio (the output is no longer the input).
    for (uint32_t mode : { (uint32_t) pns::StimSweep, (uint32_t) pns::StimLevelRamp, (uint32_t) pns::StimLevelStep })
    {
        CAPTURE (mode);
        pns::PNS_CmdBlock d {};
        d.dynMeasureMode = mode;
        pre.setTestCommand (d);
        fill (0.5f);
        juce::AudioBuffer<float> in (b);
        pre.processBlock (b, midi);
        CHECK (pre.isSendingTestSignal());
        bool changed = false;
        for (int i = 0; i < b.getNumSamples() && ! changed; ++i)
            changed = b.getSample (0, i) != in.getSample (0, i);
        CHECK (changed);
    }

    // The reserved stepped sweep plays nothing: not sending.
    pns::PNS_CmdBlock d {};
    d.dynMeasureMode = pns::StimThdSweep;
    pre.setTestCommand (d);
    fill (0.5f);
    juce::AudioBuffer<float> in (b);
    pre.processBlock (b, midi);
    CHECK_FALSE (pre.isSendingTestSignal());
    CHECK (b.getSample (0, 100) == in.getSample (0, 100));
}

TEST_CASE ("Scope UI: Show the main view brings the Scope after the plugin forward, or says how (#99)")
{
    Rig pre;
    pre.p.setRoleSetting (Setting::Pre);
    auto& e = pre.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);

    // No Scope after the plugin in this process: the panel says what to do.
    CHECK (pre.p.postPartner() == nullptr);
    e.showMainButtonForTest().onClick();
    CHECK (e.panelText().status.contains ("from your host"));

    // A Scope after the plugin, its window closed: still only the host can open it.
    Rig post;
    post.p.setRoleSetting (Setting::Post);
    CHECK (pre.p.postPartner() == &post.p);
    CHECK_FALSE (pre.p.showPostWindow());

    // Its window open: brought forward, and the panel says so (a host may
    // still keep it hidden, which nothing here can see).
    post.open();
    CHECK (pre.p.showPostWindow());
    e.showMainButtonForTest().onClick();
    CHECK (e.panelText().status.contains ("Brought"));
}

TEST_CASE ("Scope UI: the Show hint stays long enough to read, linked or not (#99)")
{
    Rig pre;
    pre.p.setRoleSetting (Setting::Pre);
    auto& e = pre.open();
    e.setPreStatusForTest (true, false, 0.0f);   // linked, Post's window not in this process
    e.showMainButtonForTest().onClick();
    const auto hint = e.panelText().status;
    CHECK (hint.contains ("from your host"));
    for (int i = 0; i < 15 * 5; ++i)   // five seconds of ticks
        e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().status == hint);
    for (int i = 0; i < 15 * 2; ++i)
        e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().status.isEmpty());
}

TEST_CASE ("Scope UI: Pre's level doesn't depend on the host's buffer size, and a runaway sample can't stick (#99)")
{
    auto levelAt = [] (int block)
    {
        PlugNspectrPreProcessor pre;
        pre.setRateAndBufferSizeDetails (48000.0, block);
        pre.prepareToPlay (48000.0, block);
        pns::PNS_CmdBlock c {};
        pre.setTestCommand (c);
        juce::AudioBuffer<float> b (2, block);
        juce::MidiBuffer midi;
        int t = 0;
        for (int n = 0; n < 48000 / 4; n += block)   // a quarter second of a full-scale 50 Hz sine
        {
            for (int i = 0; i < block; ++i, ++t)
                for (int ch = 0; ch < 2; ++ch)
                    b.setSample (ch, i, std::sin (2.0f * juce::MathConstants<float>::pi * 50.0f * (float) t / 48000.0f));
            pre.processBlock (b, midi);
        }
        return juce::Decibels::gainToDecibels (pre.takeInputLevel());
    };
    const float small = levelAt (32), large = levelAt (512);
    CHECK (small == doctest::Approx (-3.01f).epsilon (0.1));
    CHECK (std::abs (small - large) < 0.3f);

    PlugNspectrPreProcessor pre;
    pre.setRateAndBufferSizeDetails (48000.0, 512);
    pre.prepareToPlay (48000.0, 512);
    pns::PNS_CmdBlock c {};
    pre.setTestCommand (c);
    juce::AudioBuffer<float> b (2, 4096);
    juce::MidiBuffer midi;
    b.clear();
    b.setSample (0, 10, std::numeric_limits<float>::infinity());
    pre.processBlock (b, midi);
    const float l = pre.takeInputLevel();
    CHECK (std::isfinite (l));
    CHECK (l == PlugNspectrPreProcessor::kMaxInputLevel);
}

TEST_CASE ("Scope UI: a host bypassing the Pre Scope: your audio passes, nothing is sent, the level still reads (#99)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);
    auto& pre = r.p.preProcessor();
    pns::PNS_CmdBlock c {};
    c.measureActive = 1;
    pre.setTestCommand (c);
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    auto fill = [&b] { for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < 512; ++i) b.setSample (ch, i, 0.25f); };
    for (int i = 0; i < 6; ++i) { fill(); r.p.processBlock (b, midi); }
    REQUIRE (pre.isSendingTestSignal());
    pre.takeInputLevel();

    for (int i = 0; i < 6; ++i) { fill(); r.p.processBlockBypassed (b, midi); }
    CHECK_FALSE (pre.isSendingTestSignal());
    CHECK (b.getSample (0, 100) == 0.25f);   // passed through
    CHECK (pre.takeInputLevel() == doctest::Approx (0.25f).epsilon (0.01));

    // Stopped by the host: nothing is being sent.
    for (int i = 0; i < 6; ++i) { fill(); r.p.processBlock (b, midi); }
    REQUIRE (pre.isSendingTestSignal());
    r.p.releaseResources();
    CHECK_FALSE (pre.isSendingTestSignal());
}

TEST_CASE ("Scope UI: a reopened Pre window doesn't show a level from while it was closed (#99)")
{
    Rig r;
    r.p.setRoleSetting (Setting::Pre);
    r.p.preProcessor().setRateAndBufferSizeDetails (48000.0, 512);
    pns::PNS_CmdBlock c {};
    r.p.preProcessor().setTestCommand (c);
    juce::AudioBuffer<float> b (2, 4096);
    juce::MidiBuffer midi;
    for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < 4096; ++i) b.setSample (ch, i, 0.9f);
    r.p.preProcessor().processBlock (b, midi);   // loud, with no window open
    auto& e = r.open();
    e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().levelValue == juce::String::fromUTF8 ("\xe2\x80\x94"));
}

TEST_CASE ("Scope UI: with two Scopes after a plugin in one process, Show picks the linked one (#99)")
{
    Rig pre, other, linked;
    pre.p.setRoleSetting (Setting::Pre);
    other.p.setRoleSetting (Setting::Post);
    linked.p.setRoleSetting (Setting::Post);
    other.p.postProcessor().setTestPreAbsent (true);
    linked.p.postProcessor().setTestPreActive (true);
    CHECK (pre.p.postPartner() == &linked.p);
}

TEST_CASE ("Scope plots: the cursor readout stays inside a narrow plot (#118)")
{
    using pns::plot::Plot;
    // Room on the right: beside the cursor.
    auto b = Plot::cursorBoxBounds (100.0f, 10.0f, 120.0f, 3, 600.0f, 40.0f);
    CHECK (b.getX() == doctest::Approx (110.0f));
    // No room on the right: flipped to the left of the cursor.
    b = Plot::cursorBoxBounds (500.0f, 10.0f, 120.0f, 3, 600.0f, 40.0f);
    CHECK (b.getRight() == doctest::Approx (490.0f));
    // No room either side (a plot narrower than the box and its gaps): it
    // starts at the plot's left edge, not past it.
    b = Plot::cursorBoxBounds (100.0f, 10.0f, 120.0f, 3, 180.0f, 40.0f);
    CHECK (b.getX() == doctest::Approx (40.0f));
    CHECK (b.getHeight() == doctest::Approx (8.0f + 3 * 13.0f));
}

// The plugin's processing cost in the toolbar (#72), through the real
// editor: the meter is fed as Post's audio thread would feed it.
namespace
{
const pns::cpu::ThreadKey kHostThread { 3, 30 }, kOtherThread { 3, 31 };

// n Post blocks after one Pre block each, in one host cycle each, the
// plugin taking `share` of the buffer (512 at 48 kHz on a microsecond
// clock); Pre on preThread.
void feedMeter (pns::cpu::Meter& m, uint32_t& count, int n, double share,
                pns::cpu::ThreadKey preThread = kHostThread)
{
    const double budget = 1.0e6 * 512.0 / 48000.0;
    for (int k = 0; k < n; ++k)
    {
        ++count;
        const int64_t end = 1000000 + (int64_t) count * 20000;
        const pns::cpu::Cycle cycle { (uint64_t) count * 1000, 0 };
        m.onPostBlock ({ count, { end, preThread }, cycle },
                       { { end + (int64_t) (share * budget), kHostThread }, cycle, 512, 48000.0, 1.0e6 });
    }
}

// One readout update (the frame updates it every sixth tick).
void tickTimes (scope::ScopeFrame& f, int n) { for (int i = 0; i < n; ++i) f.tickForTest(); }
void nextUpdate (scope::ScopeFrame& f) { tickTimes (f, 6); }

struct CpuRig
{
    Rig r;
    scope::ScopeFrame* f = nullptr;
    uint32_t count = 0;
    explicit CpuRig (bool preThere = true)
    {
        r.p.setRoleSetting (Setting::Post);
        if (preThere) r.p.postProcessor().setTestPreActive (true);
        else          r.p.postProcessor().setTestPreAbsent (true);
        r.open();
        f = r.e->frameForTest();
        REQUIRE (f != nullptr);
    }
    pns::cpu::Meter& meter() { return r.p.postProcessor().cpuMeter(); }
    scope::CpuReadout& cpu() { return f->cpuReadoutForTest(); }
    void feed (int n, double share, pns::cpu::ThreadKey pre = kHostThread) { feedMeter (meter(), count, n, share, pre); }
};
} // namespace

TEST_CASE ("Scope UI: the toolbar shows the plugin's typical, worst and peak share of the buffer, and Reset starts again (#72)")
{
    CpuRig c;
    auto& f = *c.f;
    auto& cpu = c.cpu();
    CHECK (cpu.isVisible());
    CHECK (f.layoutForTest().toolbar.contains (cpu.getBounds()));

    c.feed (1, 0.10);   // the first block only starts the count
    nextUpdate (f);
    CHECK (cpu.text().value == scope::cpuText::kWaiting);
    CHECK_FALSE (cpu.resetButton().isVisible());

    c.feed (99, 0.10);
    c.feed (1, 0.75);   // one spike: the peak, not typical or worst
    nextUpdate (f);
    CHECK (cpu.text().title.contains (scope::cpuText::kUnit));
    CHECK (cpu.text().value.startsWith ("10.0 typical"));
    CHECK (cpu.text().value.contains ("10.0 worst"));
    CHECK (cpu.text().value.endsWith ("75.0 peak"));
    CHECK (cpu.resetButton().isVisible());

    // On every tab: it is the frame's, not a tab's.
    for (int tab = 0; tab < PostTabIds::TabCount; ++tab)
    {
        CAPTURE (tab);
        f.contentForTest().switchTab (tab);
        c.feed (1, 0.10);
        nextUpdate (f);
        CHECK ((cpu.isVisible() && cpu.getParentComponent() == &f));
        CHECK (cpu.text().value.endsWith ("75.0 peak"));
    }

    cpu.resetButton().onClick();
    CHECK (cpu.text().value == scope::cpuText::kWaiting);   // nothing until the audio thread starts again
    CHECK_FALSE (cpu.resetButton().isVisible());
    c.feed (pns::cpu::Meter::kMinBlocks, 0.20);
    nextUpdate (f);
    CHECK (cpu.text().value.startsWith ("20.0 typical"));
    CHECK (cpu.text().value.endsWith ("20.0 peak"));        // the old peak is gone
    CHECK (rendersSomething (*c.r.e));
}

TEST_CASE ("Scope UI: a host that runs the chain in parallel hides the readout and Reset, and it comes back with numbers when it can measure (#72)")
{
    CpuRig c;
    auto& f = *c.f;
    c.feed (40, 0.10, kOtherThread);
    nextUpdate (f);
    CHECK_FALSE (c.cpu().text().shown);
    CHECK_FALSE (c.cpu().isVisible());
    CHECK_FALSE (c.cpu().resetButton().isVisible());
    // Nothing in its place takes a click: the spot is the frame's own.
    CHECK (f.getComponentAt (c.cpu().getBounds().getCentre()) == &f);
    CHECK (f.getComponentAt (c.cpu().resetButton().getBounds().getCentre() + c.cpu().getPosition()) == &f);

    // Back to back again: once the recent blocks say so, the numbers show.
    c.feed (pns::cpu::Meter::kHistory, 0.20);
    nextUpdate (f);
    CHECK (c.cpu().text().shown);
    CHECK (c.cpu().isVisible());
    CHECK (c.cpu().text().value.startsWith ("20.0 typical"));
    CHECK (c.cpu().resetButton().isVisible());
}

TEST_CASE ("Scope UI: each state the host can't be measured in shows nothing, and 100 % and over lose the decimal (#72)")
{
    using State = pns::cpu::Meter::State;
    pns::cpu::Meter::Reading r;
    for (auto state : { State::Parallel, State::Separate, State::OtherTracks, State::Unconfirmed })
    {
        CAPTURE ((int) state);
        r.state = state;
        r.typical = r.worst = r.peak = 0.5f;   // never shown
        const auto t = scope::CpuReadout::textFor (r, true, true);
        CHECK_FALSE (t.shown);
        CHECK_FALSE (t.resettable);
        CHECK (t.title.isEmpty());
        CHECK (t.value.isEmpty());
    }
    // Waiting, stopped audio and no Scope before still say so.
    r.state = State::Waiting;
    CHECK (scope::CpuReadout::textFor (r, true, true).shown);
    CHECK (scope::CpuReadout::textFor (r, true, true).value == scope::cpuText::kWaiting);
    r.state = State::Measuring;
    CHECK (scope::CpuReadout::textFor (r, true, true).shown);
    CHECK (scope::CpuReadout::textFor (r, true, false).shown);
    CHECK (scope::CpuReadout::textFor (r, false, true).shown);
    CHECK (scope::CpuReadout::textFor (r, true, false).value == scope::cpuText::kNoAudio);   // stopped
    CHECK (scope::CpuReadout::textFor (r, false, true).value == scope::cpuText::kNoPre);
    CHECK (scope::CpuReadout::percent (0.999f) == "99.9");
    CHECK (scope::CpuReadout::percent (1.0f) == "100");
    CHECK (scope::CpuReadout::percent ((float) pns::cpu::kMaxShare) == "400");
}

TEST_CASE ("Scope UI: when blocks stop arriving, the readout stops showing the last reading (#72)")
{
    CpuRig c;
    c.feed (40, 0.10);
    nextUpdate (*c.f);
    REQUIRE (c.cpu().text().value.startsWith ("10.0 typical"));
    for (int i = 0; i < scope::CpuReadout::kStaleUpdates; ++i) nextUpdate (*c.f);
    CHECK (c.cpu().text().value == scope::cpuText::kNoAudio);
    CHECK_FALSE (c.cpu().resetButton().isVisible());
    c.feed (1, 0.10);   // and back as soon as one arrives
    nextUpdate (*c.f);
    CHECK (c.cpu().text().value.startsWith ("10.0 typical"));
}

TEST_CASE ("Scope UI: every readout line fits beside Reset at 960 x 600, and the status note keeps its width (#72)")
{
    namespace tk = biltroy::theme;
    CpuRig c;
    c.r.e->setSize (tk::size::windowMinW, tk::size::windowMinH);
    auto& f = *c.f;
    const auto& L = f.layoutForTest();
    CHECK (L.toolbar.contains (c.cpu().getBounds()));
    CHECK_FALSE (c.cpu().getBounds().intersects (L.status));
    // As wide as before the readout came: half the toolbar, less a gap.
    CHECK (L.status.getWidth() == L.toolbar.getWidth() - L.toolbar.getWidth() / 2 - tk::size::gap);

    const int room = c.cpu().getWidth() - scope::CpuReadout::kResetW - tk::size::gapSmall;
    const auto legend = scope::theme::font (tk::font::legend);
    pns::cpu::Meter::Reading worst;
    worst.state = pns::cpu::Meter::State::Measuring;
    worst.typical = worst.worst = worst.peak = 0.999f;   // "99.9": the widest numbers
    juce::StringArray lines;
    for (auto state : { pns::cpu::Meter::State::Waiting, pns::cpu::Meter::State::Measuring })
    {
        auto r = worst;
        r.state = state;
        for (auto [pre, flowing] : { std::pair { true, true }, std::pair { true, false }, std::pair { false, true } })
        {
            const auto t = scope::CpuReadout::textFor (r, pre, flowing);
            lines.add (t.title);
            lines.add (t.value);
        }
    }
    for (const auto& s : lines)
    {
        CAPTURE (s);
        CHECK (textWidth (legend, s) <= room);
    }
}

TEST_CASE ("Scope UI: with no Scope before the plugin, the readout waits for one (#72)")
{
    CpuRig c (false);
    c.feed (40, 0.10);   // an old reading
    nextUpdate (*c.f);
    CHECK (c.cpu().text().value == scope::cpuText::kNoPre);
    CHECK_FALSE (c.cpu().resetButton().isVisible());
}
