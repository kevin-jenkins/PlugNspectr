// The user's own settings in About (kevin-jenkins/biltroy-bench-backlog#73
// and #59): the colour-blind-safe palette, chosen there, drawn at once, and
// kept for every window after; and Save as default / Reset to factory. The
// palette's colours are held to the simulation in test_scope_theme.cpp, and
// the defaults' store and loading to test_user_defaults.cpp.

#include "doctest.h"
#include "post_ui.h"
#include "ScopeUserSettings.h"
#include "Frame/ScopeAbout.h"
using scope::ScopeAbout;

#include <cmath>
#include <vector>

namespace tk = biltroy::theme;
using scope::UserSettings;

namespace
{
// Each test starts from, and leaves, the standard palette (the run's own
// settings file: test_main_ui.cpp).
struct StandardAfter
{
    StandardAfter()  { UserSettings::setPaletteName ("standard"); }
    ~StandardAfter() { UserSettings::setPaletteName ("standard"); }
};

struct Window
{
    // On the heap: a processor is too big for two in one test's frame.
    std::unique_ptr<PlugNspectrPostProcessor> p = std::make_unique<PlugNspectrPostProcessor>();
    std::unique_ptr<PostUi>  ui;
    Window()
    {
        p->prepareToPlay (48000.0, 512);
        ui = openPostUi (*p);
        ui->selectTabForTest (PostTabs::TabOscilloscope);
        // Two cycles of a sine in Waveform: Pre and Post drawn in the palette.
        std::vector<float> pre (960), post (960);
        for (size_t i = 0; i < pre.size(); ++i)
        {
            pre[i]  = 0.5f * (float) std::sin (2.0 * 3.14159265358979 * 2.0 * (double) i / 960.0);
            post[i] = 0.8f * pre[i];
        }
        ui->content().oscilloscopeView().setSnapshotForTest (pre, post);
    }
    ScopeAbout& about() { return ui->aboutForTest(); }
    // Pixels within 6 of `c` in every channel, over the Waveform view.
    int count (std::uint32_t c)
    {
        auto& v = ui->content().oscilloscopeView();
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        const juce::Colour want (c);
        int n = 0;
        for (int y = 0; y < img.getHeight(); ++y)
            for (int x = 0; x < img.getWidth(); ++x)
            {
                const auto px = img.getPixelAt (x, y);
                n += std::abs (px.getRed() - want.getRed()) <= 6 && std::abs (px.getGreen() - want.getGreen()) <= 6
                     && std::abs (px.getBlue() - want.getBlue()) <= 6 ? 1 : 0;
            }
        return n;
    }
};
} // namespace

TEST_CASE ("Palette (#73): About offers standard and colour-blind-safe colours, the standard chosen first")
{
    StandardAfter guard;
    Window w;
    auto& a = w.about();
    REQUIRE (ScopeAbout::paletteChoices().size() == 2);
    for (const auto& c : ScopeAbout::paletteChoices())
        CHECK (UserSettings::find (c.name) != nullptr);   // each a palette the theme has
    CHECK (a.paletteButton (0).getButtonText() == "Standard colours");
    CHECK (a.paletteButton (1).getButtonText() == "Colour-blind safe");
    CHECK (a.paletteButton (0).getToggleState());
    CHECK_FALSE (a.paletteButton (1).getToggleState());
    CHECK (w.count (tk::palette::standard.post) > 100);
    CHECK (w.count (tk::palette::colourBlindSafe.post) == 0);
}

TEST_CASE ("Palette (#73): the segments are the tabs' own controls, joined, and sit between About's rows and links")
{
    StandardAfter guard;
    Window w;
    auto& a = w.about();
    w.ui->aboutButtonForTest().onClick();
    REQUIRE (a.isVisible());
    auto& s0 = a.paletteButton (0);
    auto& s1 = a.paletteButton (1);
    CHECK (&s0.getLookAndFeel() == &w.ui->controlsLookForTest());
    CHECK (&s1.getLookAndFeel() == &w.ui->controlsLookForTest());
    CHECK (s0.getRadioGroupId() == s1.getRadioGroupId());
    CHECK (s0.getRadioGroupId() != 0);
    CHECK (s0.getRight() == s1.getX());                       // joined
    CHECK (s0.getHeight() == tk::size::segmentHeight);
    const auto card = a.cardBounds();
    CHECK (card.contains (s0.getBounds().getUnion (s1.getBounds())));
    CHECK (std::abs ((s0.getX() + s1.getRight()) / 2 - card.getCentreX()) <= 1);   // centred
    // Under the OS row (the third of 24 px from card top + 180) and over the links.
    CHECK (s0.getY() >= card.getY() + 252);
    CHECK (s0.getBottom() <= a.linkButtonForTest (0).getY() - 12);
    // A screen reader hears what they choose, and the dialog says it has settings.
    CHECK (s0.getDescription() == "Curve colours");
    CHECK (s1.getDescription() == "Curve colours");
    const auto h = a.createAccessibilityHandler();
    REQUIRE (h != nullptr);
    CHECK (h->getDescription().contains ("curve colours"));
}

TEST_CASE ("Palette (#73): every open window follows a change, About included")
{
    StandardAfter guard;
    Window one, two;
    one.about().paletteButton (1).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    for (auto* w : { &one, &two })
    {
        CHECK (w->about().paletteButton (1).getToggleState());
        CHECK_FALSE (w->about().paletteButton (0).getToggleState());
        CHECK (w->count (tk::palette::colourBlindSafe.post) > 100);
        CHECK (w->count (tk::palette::standard.post) == 0);
    }
    two.about().paletteButton (0).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    for (auto* w : { &one, &two })
    {
        CHECK (w->about().paletteButton (0).getToggleState());
        CHECK (w->count (tk::palette::standard.post) > 100);
    }
    CHECK (UserSettings::paletteName() == "standard");
}

TEST_CASE ("Palette (#73): clicking the choice About shows saves it, even if it was already on")
{
    StandardAfter guard;
    Window w;
    // Another host process saved the other palette since this window opened.
    {
        juce::PropertiesFile f (UserSettings::file(), {});
        f.setValue (UserSettings::kPaletteKey, "colourBlindSafe");
        REQUIRE (f.save());
    }
    REQUIRE (w.about().paletteButton (0).getToggleState());
    w.about().paletteButton (0).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (UserSettings::paletteName() == "standard");
}

TEST_CASE ("Palette (#73): About opens on the palette saved now, which another process may have changed")
{
    StandardAfter guard;
    Window w;
    {
        juce::PropertiesFile f (UserSettings::file(), {});
        f.setValue (UserSettings::kPaletteKey, "colourBlindSafe");
        REQUIRE (f.save());
    }
    w.ui->aboutButtonForTest().onClick();
    CHECK (w.about().paletteButton (1).getToggleState());
    CHECK (w.count (tk::palette::colourBlindSafe.post) > 100);
}

TEST_CASE ("Defaults (#59): Save as default waits for a project the host just loaded to show")
{
    StandardAfter guard;
    UserSettings::resetDefaults();
    Window w;
    juce::MemoryBlock project;
    w.p->getStateInformation (project);
    // The host loads, and Save is clicked before the window's next tick. The
    // click is made at once (onClick), not posted: a posted click can come
    // after the frame's timer, which shows the load first.
    w.p->setStateInformation (project.getData(), (int) project.getSize());
    w.about().saveDefaultsButton().onClick();
    CHECK_FALSE (UserSettings::hasDefaults());
    CHECK (w.about().noteForTest() == "Couldn't save the default settings");
    w.ui->tickForTest();   // shown
    w.about().saveDefaultsButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (UserSettings::hasDefaults());
    UserSettings::resetDefaults();
}

TEST_CASE ("Palette (#73): a palette that can't be saved changes this window only, and About says so")
{
    StandardAfter guard;
    Window one, two;
    juce::TemporaryFile blocker ("blocker");
    REQUIRE (blocker.getFile().replaceWithText ("x"));
    const auto before = UserSettings::file();
    UserSettings::setFileForTest (blocker.getFile().getChildFile ("Biltroy Scope.settings"));
    one.about().paletteButton (1).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    UserSettings::setFileForTest (before);
    CHECK (one.about().noteForTest() == "Couldn't save the colours: this window only");
    CHECK (one.count (tk::palette::colourBlindSafe.post) > 100);
    CHECK (two.count (tk::palette::standard.post) > 100);   // not told
    CHECK (two.about().paletteButton (0).getToggleState());
    CHECK (UserSettings::paletteName() == "standard");
}

TEST_CASE ("Palette (#73): choosing colour-blind safe redraws at once and is the user's default for the next window")
{
    StandardAfter guard;
    {
        Window w;
        auto& a = w.about();
        a.paletteButton (1).triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        CHECK (a.paletteButton (1).getToggleState());
        CHECK_FALSE (a.paletteButton (0).getToggleState());
        CHECK (w.count (tk::palette::colourBlindSafe.post) > 100);
        CHECK (w.count (tk::palette::standard.post) == 0);
        CHECK (UserSettings::paletteName() == "colourBlindSafe");
        // On disk, under the user's settings, not the project.
        juce::PropertiesFile f (UserSettings::file(), {});
        CHECK (f.getValue (UserSettings::kPaletteKey) == "colourBlindSafe");
    }
    {
        // A new window, any project: the user's choice.
        Window w;
        CHECK (w.about().paletteButton (1).getToggleState());
        CHECK (w.count (tk::palette::colourBlindSafe.post) > 100);
        // And back.
        w.about().paletteButton (0).triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        CHECK (w.count (tk::palette::standard.post) > 100);
        CHECK (UserSettings::paletteName() == "standard");
    }
}

TEST_CASE ("Palette (#73): a saved name this build doesn't know opens in the standard palette")
{
    StandardAfter guard;
    {
        juce::PropertiesFile f (UserSettings::file(), {});
        f.setValue (UserSettings::kPaletteKey, "someFuturePalette");
        f.saveIfNeeded();
    }
    CHECK (UserSettings::paletteName() == "standard");
    Window w;
    CHECK (w.about().paletteButton (0).getToggleState());
    CHECK (w.count (tk::palette::standard.post) > 100);
    UserSettings::setPaletteName ("nonsense");   // never written
    juce::PropertiesFile f (UserSettings::file(), {});
    CHECK (f.getValue (UserSettings::kPaletteKey) == "someFuturePalette");
}

TEST_CASE ("Defaults (#59): About saves this window's settings as the default, without its stored curves, and resets them")
{
    StandardAfter guard;
    UserSettings::resetDefaults();
    Window w;
    auto& a = w.about();
    w.ui->aboutButtonForTest().onClick();
    REQUIRE (a.isVisible());
    CHECK (a.saveDefaultsButton().getButtonText() == "Save as default");
    CHECK (a.resetDefaultsButton().getButtonText() == "Reset to factory");
    for (auto* b : { &a.saveDefaultsButton(), &a.resetDefaultsButton() })
    {
        CHECK (&b->getLookAndFeel() == &w.ui->controlsLookForTest());
        CHECK (a.cardBounds().contains (b->getBounds()));
        CHECK (b->getY() >= a.paletteButton (0).getBottom() + 8);              // under the palette
        CHECK (b->getBottom() <= a.linkButtonForTest (0).getY() - 12);        // over the links
    }
    CHECK (a.saveDefaultsButton().getRight() < a.resetDefaultsButton().getX());

    // Waveform, with a curve stored on Compression.
    w.ui->freezeTransferForTest();
    REQUIRE (w.ui->transferFrozenForTest());
    a.saveDefaultsButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (a.noteForTest() == "Saved: a new Scope opens like this one");
    const auto saved = UserSettings::defaults();
    REQUIRE (saved != nullptr);
    const auto ui = saved->getChildByName ("UI");
    REQUIRE (ui != nullptr);
    CHECK (ui->getStringAttribute ("tab") == "waveform");
    CHECK (ui->getIntAttribute ("width") == w.ui->getWidth());
    CHECK (saved->getChildByName ("References") == nullptr);
    // The project still has the curve: only the defaults go without it.
    juce::MemoryBlock project;
    w.p->getStateInformation (project);
    const auto pxml = juce::AudioProcessor::getXmlFromBinary (project.getData(), (int) project.getSize());
    REQUIRE (pxml != nullptr);
    CHECK (pxml->getChildByName ("References") != nullptr);

    a.resetDefaultsButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (a.noteForTest() == "A new Scope opens with the factory settings");
    CHECK_FALSE (UserSettings::hasDefaults());
}

TEST_CASE ("Defaults (#59): About says so when the default can't be saved")
{
    StandardAfter guard;
    Window w;
    auto& a = w.about();
    // A settings file inside a folder that is a file: it can't be written.
    juce::TemporaryFile blocker ("blocker");
    REQUIRE (blocker.getFile().replaceWithText ("x"));
    const auto before = UserSettings::file();
    UserSettings::setFileForTest (blocker.getFile().getChildFile ("Biltroy Scope.settings"));
    a.saveDefaultsButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (a.noteForTest() == "Couldn't save the default settings");
    a.resetDefaultsButton().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (a.noteForTest() == "Couldn't reset the default settings");
    UserSettings::setFileForTest (before);
}
