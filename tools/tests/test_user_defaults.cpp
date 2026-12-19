// The user's defaults: a new Scope opens with the settings the user saved, a
// project's own state still wins, and a missing or corrupt file means the
// factory settings. The UI side (Save as default / Reset to factory in About)
// is in test_palette_ui.cpp.

#include "doctest.h"
#include "Plugin/ScopeProcessor.h"
#include "Plugin/ScopeUserSettings.h"

#include <memory>

#if JUCE_WINDOWS
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#endif

using scope::UserSettings;

namespace
{
// Processors on the heap: a few are too big for one test's frame.

// Each test on a settings file of its own, gone after.
struct OwnFile
{
    juce::File before = UserSettings::file();
    juce::TemporaryFile temp { "settings" };
    OwnFile()  { UserSettings::setFileForTest (temp.getFile()); }
    ~OwnFile() { UserSettings::setFileForTest (before); }
    const juce::File& file() const { return temp.getFile(); }
};

juce::String tabOf (const PostProcessor& p) { return p.getUiState()["tab"].toString(); }

// A Post set up away from every factory value this test reads, with a
// stored curve on the EQ tab.
void setUp (PostProcessor& p)
{
    p.setChannelMode (2);
    p.setEqFftSize (PostProcessor::kEqFftDefault * 2);
    juce::ValueTree ui ("UI");
    ui.setProperty ("tab", "harmonics", nullptr);
    ui.setProperty ("toneHz", 440.0, nullptr);
    p.setUiState (ui);
    scope::refs::Curve c;
    c.series["mag"] = { 1.0f, 2.0f, 3.0f };
    REQUIRE (p.references().add (scope::refs::Tab::Eq, c));
}

juce::MemoryBlock stateOf (juce::AudioProcessor& p)
{
    juce::MemoryBlock mb;
    p.getStateInformation (mb);
    return mb;
}
} // namespace

TEST_CASE ("Defaults: with none saved, a new Scope opens with the factory settings")
{
    OwnFile f;
    CHECK_FALSE (UserSettings::hasDefaults());
    auto factory_ = std::make_unique<PostProcessor>(); auto& factory = *factory_;
    auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
    CHECK (s.postProcessor().getChannelMode() == factory.getChannelMode());
    CHECK (s.postProcessor().getEqFftSize() == factory.getEqFftSize());
    CHECK (tabOf (s.postProcessor()) == tabOf (factory));
}

TEST_CASE ("Defaults: saved, a new Scope opens with them, without the stored curves")
{
    OwnFile f;
    auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
    setUp (mine);
    REQUIRE (UserSettings::saveDefaults (stateOf (mine)));
    CHECK (f.file().existsAsFile());

    // The file keeps Post's state as a project does, less the curves.
    const auto saved = UserSettings::defaults();
    REQUIRE (saved != nullptr);
    CHECK (saved->hasTagName (PostProcessor::kStateTag));
    CHECK (saved->getChildByName ("References") == nullptr);
    CHECK (saved->getChildByName ("UI") != nullptr);

    auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
    auto& post = s.postProcessor();
    CHECK (post.getChannelMode() == 2);
    CHECK (post.getEqFftSize() == PostProcessor::kEqFftDefault * 2);
    CHECK (tabOf (post) == "harmonics");
    CHECK ((double) post.getUiState()["toneHz"] == doctest::Approx (440.0));
    CHECK (post.references().count (scope::refs::Tab::Eq) == 0);
    // And Scope's own setting, the role, is never a default.
    CHECK (s.roleSetting() == BiltroyScopeProcessor::RoleSetting::Auto);
}

TEST_CASE ("Defaults: Match saved on in them since it started off comes back on; from before, off")
{
    OwnFile f;
    auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
    mine.setLoudnessMatchOn (true);
    const auto state = stateOf (mine);

    REQUIRE (UserSettings::saveDefaults (state));
    CHECK (std::make_unique<BiltroyScopeProcessor>()->postProcessor().isLoudnessMatchOn());

    // Saved by an older build, where Match was on unless turned off.
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    REQUIRE (xml != nullptr);
    xml->setAttribute ("version", 2);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);
    REQUIRE (UserSettings::saveDefaults (old));
    CHECK_FALSE (std::make_unique<BiltroyScopeProcessor>()->postProcessor().isLoudnessMatchOn());
}

TEST_CASE ("Defaults: a project's own state wins over them")
{
    OwnFile f;
    auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
    setUp (mine);
    REQUIRE (UserSettings::saveDefaults (stateOf (mine)));

    // A project saved from a factory Scope, loaded as a host loads one: after
    // the processor is made.
    juce::MemoryBlock project;
    {
        OwnFile none;   // no defaults while it is made
        auto made_ = std::make_unique<BiltroyScopeProcessor>(); auto& made = *made_;
        juce::ValueTree ui ("UI");
        ui.setProperty ("tab", "null", nullptr);
        made.postProcessor().setUiState (ui);
        project = stateOf (made);
    }
    auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
    REQUIRE (s.postProcessor().getChannelMode() == 2);   // the defaults, until
    s.setStateInformation (project.getData(), (int) project.getSize());
    auto factory_ = std::make_unique<PostProcessor>(); auto& factory = *factory_;
    CHECK (s.postProcessor().getChannelMode() == factory.getChannelMode());
    CHECK (s.postProcessor().getEqFftSize() == factory.getEqFftSize());
    CHECK (tabOf (s.postProcessor()) == "null");
}

TEST_CASE ("Defaults: reset, a new Scope opens with the factory settings again")
{
    OwnFile f;
    auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
    setUp (mine);
    REQUIRE (UserSettings::saveDefaults (stateOf (mine)));
    UserSettings::setPaletteName ("colourBlindSafe");
    REQUIRE (UserSettings::resetDefaults());
    CHECK_FALSE (UserSettings::hasDefaults());
    CHECK (UserSettings::paletteName() == "colourBlindSafe");   // the palette is its own choice
    auto factory_ = std::make_unique<PostProcessor>(); auto& factory = *factory_;
    auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
    CHECK (s.postProcessor().getChannelMode() == factory.getChannelMode());
    CHECK (tabOf (s.postProcessor()) == tabOf (factory));
}

TEST_CASE ("Defaults: a corrupt or foreign file means the factory settings, and saving mends it")
{
    auto factory_ = std::make_unique<PostProcessor>(); auto& factory = *factory_;
    SUBCASE ("not XML")
    {
        OwnFile f;
        REQUIRE (f.file().replaceWithText ("\x01\x02 this is not a settings file <<<"));
        CHECK_FALSE (UserSettings::hasDefaults());
        CHECK (UserSettings::paletteName() == "standard");
        auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
        CHECK (s.postProcessor().getChannelMode() == factory.getChannelMode());

        auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
        setUp (mine);
        CHECK (UserSettings::saveDefaults (stateOf (mine)));
        auto after_ = std::make_unique<BiltroyScopeProcessor>(); auto& after = *after_;
        CHECK (after.postProcessor().getChannelMode() == 2);
    }
    SUBCASE ("defaults that aren't Post's state")
    {
        OwnFile f;
        juce::PropertiesFile pf (f.file(), {});
        juce::XmlElement other ("SomethingElse");
        other.setAttribute ("channelMode", 2);
        pf.setValue (UserSettings::kDefaultsKey, &other);
        REQUIRE (pf.save());
        CHECK_FALSE (UserSettings::hasDefaults());
        auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
        CHECK (s.postProcessor().getChannelMode() == factory.getChannelMode());
    }
    SUBCASE ("defaults text that isn't XML")
    {
        OwnFile f;
        juce::PropertiesFile pf (f.file(), {});
        pf.setValue (UserSettings::kDefaultsKey, "<PlugNspectrPostState version=\"1\" channelMode=");
        REQUIRE (pf.save());
        CHECK_FALSE (UserSettings::hasDefaults());
        auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
        CHECK (s.postProcessor().getChannelMode() == factory.getChannelMode());
    }
    SUBCASE ("Post's state from a newer build: what this one knows is used")
    {
        OwnFile f;
        auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
        setUp (mine);
        auto xml = juce::AudioProcessor::getXmlFromBinary (stateOf (mine).getData(), (int) stateOf (mine).getSize());
        REQUIRE (xml != nullptr);
        xml->setAttribute ("somethingNew", 7);
        juce::MemoryBlock mb;
        juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        REQUIRE (UserSettings::saveDefaults (mb));
        auto s_ = std::make_unique<BiltroyScopeProcessor>(); auto& s = *s_;
        CHECK (s.postProcessor().getChannelMode() == 2);
    }
}

TEST_CASE ("Defaults: only Post's state is kept as defaults")
{
    OwnFile f;
    auto scopeItself_ = std::make_unique<BiltroyScopeProcessor>(); auto& scopeItself = *scopeItself_;
    CHECK_FALSE (UserSettings::saveDefaults (stateOf (scopeItself)));   // Scope's wrapper, not Post's
    CHECK_FALSE (UserSettings::saveDefaults (juce::MemoryBlock()));
    CHECK_FALSE (UserSettings::hasDefaults());
}

TEST_CASE ("Defaults: the file is the user's, in the documented place")
{
    const juce::File before = UserSettings::file();
    UserSettings::setFileForTest ({});
    const auto f = UserSettings::file();
    UserSettings::setFileForTest (before);
    CHECK (f.getFileName() == "Biltroy Scope.settings");
    CHECK (f.getParentDirectory().getFileName() == "Biltroy Audio");
#if JUCE_WINDOWS
    CHECK (f.getParentDirectory().getParentDirectory() == juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory));
#elif JUCE_MAC
    CHECK (f.getParentDirectory().getParentDirectory().getFileName() == "Application Support");
#elif JUCE_LINUX
    CHECK (f.getParentDirectory().getParentDirectory() == juce::File ("~/.config"));
#endif
}

#if JUCE_WINDOWS
TEST_CASE ("Defaults: a file another program holds open is never overwritten, so one setting can't wipe the other")
{
    OwnFile f;
    auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
    setUp (mine);
    REQUIRE (UserSettings::saveDefaults (stateOf (mine)));
    REQUIRE (UserSettings::setPaletteName ("colourBlindSafe"));

    // Held so it can't be read but can still be replaced, the case where a
    // save after a failed read would write a file without the other setting.
    const auto h = CreateFileW (f.file().getFullPathName().toWideCharPointer(), GENERIC_READ, FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE (h != INVALID_HANDLE_VALUE);
    CHECK_FALSE (UserSettings::setPaletteName ("standard"));
    CHECK_FALSE (UserSettings::resetDefaults());
    CHECK_FALSE (UserSettings::saveDefaults (stateOf (mine)));
    CloseHandle (h);

    // Both still there.
    CHECK (UserSettings::hasDefaults());
    CHECK (UserSettings::paletteName() == "colourBlindSafe");
    UserSettings::setPaletteName ("standard");
}
#endif

TEST_CASE ("Defaults: each setting keeps the other")
{
    OwnFile f;
    auto mine_ = std::make_unique<PostProcessor>(); auto& mine = *mine_;
    setUp (mine);
    REQUIRE (UserSettings::setPaletteName ("colourBlindSafe"));
    REQUIRE (UserSettings::saveDefaults (stateOf (mine)));
    CHECK (UserSettings::paletteName() == "colourBlindSafe");
    REQUIRE (UserSettings::setPaletteName ("standard"));
    CHECK (UserSettings::hasDefaults());
}

// Test runs side by side never share the settings lock with each other, or
// with a Scope in a host: the run's own file, set before anything else,
// gives it a lock of its own, whatever a test later does with the file.
TEST_CASE ("Settings: a test run's settings lock is its own, not the user's")
{
    CHECK (UserSettings::lockNameForTest().startsWith ("BiltroyScopeUserSettings-"));
    CHECK (UserSettings::lockNameForTest() != "BiltroyScopeUserSettings");
}

// The user's lock keeps its name: every installed Scope, of any version,
// takes this one to change the user's settings.
TEST_CASE ("Settings: with no test file, the lock is the one every installed Scope takes")
{
    CHECK (UserSettings::lockNameFor (juce::File()) == "BiltroyScopeUserSettings");
}
